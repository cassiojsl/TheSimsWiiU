// The OpenGL ES 2.0 subset of gfx/gl.h on the Wii U's GX2 (see gx2gl.h).
//
// How GL's ways are kept:
// - Rows: GL's framebuffers have their first row at the bottom, GX2's at the top. Every target
//   here (the default framebuffer included) is drawn upside down (the vertex shader's ts_flip),
//   so its memory holds GL's rows in GL's order: glReadPixels, glScissor, glViewport and a
//   framebuffer's texture sampled later all work as in GL. present() turns the picture up.
// - State is set on the GPU just before each draw, from what the GL calls asked for.
// - Vertex data (client-side arrays) is copied into a ring of GPU memory for each draw.
// - A texture changed while the GPU may still read it for an earlier draw waits for the GPU.
// - Colour targets are linear (not tiled), so the CPU can read them back.
#if defined(__WIIU__)

#include "gfx/gx2gl.h"

#include <coreinit/cache.h>
#include <cafeglsl/CafeGLSLCompiler.h>
#include <coreinit/memdefaultheap.h>
#include <gx2/clear.h>
#include <gx2/context.h>
#include <gx2/draw.h>
#include <gx2/enum.h>
#include <gx2/event.h>
#include <gx2/mem.h>
#include <gx2/registers.h>
#include <gx2/sampler.h>
#include <gx2/shaders.h>
#include <gx2/state.h>
#include <gx2/surface.h>
#include <gx2/texture.h>
#include <gx2/utils.h>
#include <whb/gfx.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <regex>
#include <string>
#include <vector>

namespace {

// --- CafeGLSL (https://github.com/Exzap/CafeGLSL): a GLSL compiler for GX2, linked in as
// a static library, so nothing has to be put on the SD card for it.
bool glsl_init()
{
    InitGLSLCompiler();
    return true;
}

void *gpu_alloc(size_t size, size_t align)
{
    return MEMAllocFromDefaultHeapEx(uint32_t((size + 63) & ~size_t(63)), int(std::max<size_t>(align, 64)));
}

void gpu_free(void *p)
{
    if (p)
        MEMFreeToDefaultHeap(p);
}

// --- Objects.

struct Texture {
    GX2Texture tex{};
    bool made = false;
    GLenum format = GL_RGBA;
    int bpp = 4;
    GLint min_filter = GL_NEAREST, mag_filter = GL_NEAREST, wrap_s = GL_REPEAT, wrap_t = GL_REPEAT;
    uint64_t used_in = 0;   // the last batch of draws that read it (see `batch`)
    GX2ColorBuffer color{};   // when a framebuffer draws into it
    bool color_made = false;
};

struct Renderbuffer {
    GX2DepthBuffer depth{};
    bool made = false;
};

struct Framebuffer {
    GLuint color = 0;   // texture
    GLuint depth = 0;   // renderbuffer
};

struct Shader {
    GLenum type = 0;
    std::string source;
};

struct Uniform {
    std::string name;
    bool sampler = false;
    float v[4] = { 0, 0, 0, 0 };
    int unit = 0;
};

struct Program {
    std::vector<GLuint> shaders;
    std::map<std::string, GLuint> attrib_bind;
    std::vector<Uniform> uniforms;
    GX2VertexShader *vs = nullptr;
    GX2PixelShader *ps = nullptr;
    bool linked = false;
    std::string log;
    // Per draw: where the vertex shader wants attributes 0-2, and the uniforms' registers.
    int attrib_location[3] = { -1, -1, -1 };
    std::vector<int> vs_offset, ps_offset, ps_sampler;
    int flip_offset = -1;
    GX2FetchShader fetch{};
    void *fetch_program = nullptr;
};

struct Attrib {
    bool enabled = false;
    GLint size = 4;
    GLenum type = GL_FLOAT;
    GLboolean normalized = GL_FALSE;
    GLsizei stride = 0;
    const uint8_t *pointer = nullptr;
};

std::vector<std::unique_ptr<Texture>> textures(1);
std::vector<std::unique_ptr<Renderbuffer>> renderbuffers(1);
std::vector<std::unique_ptr<Framebuffer>> framebuffers(1);
std::vector<std::unique_ptr<Shader>> shaders(1);
std::vector<std::unique_ptr<Program>> programs(1);
std::vector<std::vector<uint8_t>> buffers(1);

template <class T>
GLuint add(std::vector<std::unique_ptr<T>> &list)
{
    for (size_t i = 1; i < list.size(); i++)
        if (!list[i]) {
            list[i] = std::make_unique<T>();
            return GLuint(i);
        }
    list.push_back(std::make_unique<T>());
    return GLuint(list.size() - 1);
}

template <class T>
T *find(std::vector<std::unique_ptr<T>> &list, GLuint id)
{
    return id < list.size() ? list[id].get() : nullptr;
}

// --- State.

struct State {
    GLuint texture_unit[2] = { 0, 0 };
    int active_unit = 0;
    GLuint program = 0;
    GLuint framebuffer = 0;
    GLuint renderbuffer = 0;
    GLuint array_buffer = 0;
    Attrib attribs[3];
    bool blend = false, depth_test = false, scissor_test = false;
    GLenum depth_func = GL_LESS;
    bool depth_mask = true;
    bool color_mask[4] = { true, true, true, true };
    float clear_color[4] = { 0, 0, 0, 0 };
    float clear_depth = 1;
    int viewport[4] = { 0, 0, 0, 0 };
    int scissor[4] = { 0, 0, 0, 0 };
} st;

GX2ContextState *context = nullptr;
GLuint screen_texture = 0, screen_depth = 0, screen_framebuffer = 0;
int screen_w = 0, screen_h = 0;
uint64_t batch = 1;   // draws since the last wait for the GPU are this batch's

// The vertex ring: each draw's vertices copied in; reused from the start once the GPU is done.
constexpr size_t kRingSize = 16u << 20;
uint8_t *ring = nullptr;
size_t ring_at = 0;

GX2Sampler samplers[2][2];   // [clamp][linear]

// A program of our own for present() and the scissored clears.
GLuint present_program = 0, clear_program = 0;
GLint present_tex = -1, present_xform = -1, clear_color_u = -1;

// The system has the GPU back (HOME's Close): nothing more is sent to it, nor waited for. A wait or a draw
// then never ended, and the Wii U Menu stayed on its loading screen.
bool lost = false;

void wait_gpu()
{
    if (lost)
        return;
    GX2DrawDone();
    batch++;
    ring_at = 0;
}

GX2CompareFunction compare(GLenum f)
{
    switch (f) {
    case GL_NEVER: return GX2_COMPARE_FUNC_NEVER;
    case GL_LESS: return GX2_COMPARE_FUNC_LESS;
    case GL_EQUAL: return GX2_COMPARE_FUNC_EQUAL;
    case GL_LEQUAL: return GX2_COMPARE_FUNC_LEQUAL;
    case GL_GREATER: return GX2_COMPARE_FUNC_GREATER;
    case GL_NOTEQUAL: return GX2_COMPARE_FUNC_NOT_EQUAL;
    case GL_GEQUAL: return GX2_COMPARE_FUNC_GEQUAL;
    default: return GX2_COMPARE_FUNC_ALWAYS;
    }
}

// The target being drawn into: the bound framebuffer's colour texture and depth.
struct Target {
    Texture *color = nullptr;
    Renderbuffer *depth = nullptr;
    int width = 0, height = 0;
};

Target target()
{
    Target t;
    const GLuint fb = st.framebuffer ? st.framebuffer : screen_framebuffer;
    if (Framebuffer *f = find(framebuffers, fb)) {
        t.color = find(textures, f->color);
        t.depth = find(renderbuffers, f->depth);
        if (t.color && t.color->made) {
            t.width = int(t.color->tex.surface.width);
            t.height = int(t.color->tex.surface.height);
        }
    }
    return t;
}

void make_color_buffer(Texture &t)
{
    if (t.color_made)
        return;
    t.color = GX2ColorBuffer{};
    t.color.surface = t.tex.surface;   // the same memory
    t.color.viewNumSlices = 1;
    GX2InitColorBufferRegs(&t.color);
    t.color_made = true;
}

// Binds the target and the state the GL calls asked for, before a draw or a clear by drawing.
void apply_target_and_state(const Target &t)
{
    if (t.color) {
        make_color_buffer(*t.color);
        GX2SetColorBuffer(&t.color->color, GX2_RENDER_TARGET_0);
    }
    if (t.depth && t.depth->made)
        GX2SetDepthBuffer(&t.depth->depth);
    GX2SetViewport(float(st.viewport[0]), float(st.viewport[1]), float(st.viewport[2]), float(st.viewport[3]), 0.0f,
                   1.0f);
    if (st.scissor_test) {
        const int x0 = std::clamp(st.scissor[0], 0, t.width), y0 = std::clamp(st.scissor[1], 0, t.height);
        const int x1 = std::clamp(st.scissor[0] + st.scissor[2], 0, t.width);
        const int y1 = std::clamp(st.scissor[1] + st.scissor[3], 0, t.height);
        GX2SetScissor(uint32_t(x0), uint32_t(y0), uint32_t(std::max(0, x1 - x0)), uint32_t(std::max(0, y1 - y0)));
    } else {
        GX2SetScissor(0, 0, uint32_t(t.width), uint32_t(t.height));
    }
    GX2SetColorControl(GX2_LOGIC_OP_COPY, st.blend ? 0xFF : 0x00, FALSE, TRUE);
    GX2SetBlendControl(GX2_RENDER_TARGET_0, GX2_BLEND_MODE_SRC_ALPHA, GX2_BLEND_MODE_INV_SRC_ALPHA,
                       GX2_BLEND_COMBINE_MODE_ADD, TRUE, GX2_BLEND_MODE_SRC_ALPHA, GX2_BLEND_MODE_INV_SRC_ALPHA,
                       GX2_BLEND_COMBINE_MODE_ADD);
    const bool has_depth = t.depth && t.depth->made;
    GX2SetDepthOnlyControl(has_depth && st.depth_test, has_depth && st.depth_test && st.depth_mask,
                           compare(st.depth_func));
    const uint32_t mask = (st.color_mask[0] ? 1 : 0) | (st.color_mask[1] ? 2 : 0) | (st.color_mask[2] ? 4 : 0) |
                          (st.color_mask[3] ? 8 : 0);
    GX2SetTargetChannelMasks(GX2ChannelMask(mask), GX2ChannelMask(0), GX2ChannelMask(0),
                             GX2ChannelMask(0), GX2ChannelMask(0), GX2ChannelMask(0),
                             GX2ChannelMask(0), GX2ChannelMask(0));
    GX2SetCullOnlyControl(GX2_FRONT_FACE_CCW, FALSE, FALSE);
    GX2SetRasterizerClipControlEx(TRUE, TRUE, FALSE);   // GL's clip space: z from -1 to 1
    GX2SetShaderMode(GX2_SHADER_MODE_UNIFORM_REGISTER);
}

// After GX2's clears, which leave their own state: ours again.
void restore_context()
{
    GX2SetContextState(context);
}

// --- Shaders: the renderer's GLSL 1.10 rewritten as the GLSL CafeGLSL takes (4.50 with
// locations), and a flip of y added to the vertex shader (see the top).

std::string rewrite(const std::string &src, bool vertex, const std::map<std::string, GLuint> &attribs)
{
    std::string out = "#version 450\n";
    int varying = 0, sampler = 0;
    std::string body;
    size_t at = 0;
    while (at < src.size()) {
        size_t end = src.find('\n', at);
        if (end == std::string::npos)
            end = src.size();
        std::string line = src.substr(at, end - at);
        at = end + 1;
        if (line.rfind("#version", 0) == 0)
            continue;
        std::smatch m;
        static const std::regex attribute(R"(^\s*attribute\s+(\w+)\s+(\w+)\s*;)");
        static const std::regex varying_re(R"(^\s*varying\s+(\w+)\s+(\w+)\s*;)");
        static const std::regex sampler_re(R"(^\s*uniform\s+sampler2D\s+(\w+)\s*;)");
        if (std::regex_search(line, m, attribute)) {
            const auto it = attribs.find(m[2].str());
            const GLuint loc = it != attribs.end() ? it->second : 0;
            line = "layout(location = " + std::to_string(loc) + ") in " + m[1].str() + " " + m[2].str() + ";";
        } else if (std::regex_search(line, m, varying_re)) {
            line = "layout(location = " + std::to_string(varying++) + ") " + (vertex ? "out " : "in ") + m[1].str() +
                   " " + m[2].str() + ";";
        } else if (std::regex_search(line, m, sampler_re)) {
            line = "layout(binding = " + std::to_string(sampler++) + ") uniform sampler2D " + m[1].str() + ";";
        }
        body += line + "\n";
    }
    body = std::regex_replace(body, std::regex(R"(\btexture2D\s*\()"), "texture(");
    if (vertex) {
        out += "uniform vec4 ts_flip;\n";
        // gl_Position's y turned over at the end of main.
        const size_t last = body.rfind('}');
        if (last != std::string::npos)
            body.insert(last, "    gl_Position.y *= ts_flip.x;\n");
    } else {
        out += "layout(location = 0) out vec4 ts_frag_color;\n";
        body = std::regex_replace(body, std::regex(R"(\bgl_FragColor\b)"), "ts_frag_color");
    }
    return out + body;
}

void read_uniforms(Program &p, const std::string &src)
{
    static const std::regex uniform(R"(uniform\s+(vec4|sampler2D)\s+(\w+)\s*;)");
    for (std::sregex_iterator it(src.begin(), src.end(), uniform), end; it != end; ++it) {
        const std::string name = (*it)[2].str();
        if (std::none_of(p.uniforms.begin(), p.uniforms.end(), [&](const Uniform &u) { return u.name == name; })) {
            Uniform u;
            u.name = name;
            u.sampler = (*it)[1].str() == "sampler2D";
            p.uniforms.push_back(u);
        }
    }
}

int vs_uniform(const GX2VertexShader *s, const char *name)
{
    for (uint32_t i = 0; s && i < s->uniformVarCount; i++)
        if (std::strcmp(s->uniformVars[i].name, name) == 0)
            return int(s->uniformVars[i].offset);
    return -1;
}

int ps_uniform(const GX2PixelShader *s, const char *name)
{
    for (uint32_t i = 0; s && i < s->uniformVarCount; i++)
        if (std::strcmp(s->uniformVars[i].name, name) == 0)
            return int(s->uniformVars[i].offset);
    return -1;
}

int ps_sampler(const GX2PixelShader *s, const char *name)
{
    for (uint32_t i = 0; s && i < s->samplerVarCount; i++)
        if (std::strcmp(s->samplerVars[i].name, name) == 0)
            return int(s->samplerVars[i].location);
    return -1;
}

int vs_attrib(const GX2VertexShader *s, const char *name)
{
    for (uint32_t i = 0; s && i < s->attribVarCount; i++)
        if (std::strcmp(s->attribVars[i].name, name) == 0)
            return int(s->attribVars[i].location);
    return -1;
}

// The fetch shader for attributes 0-2 as the renderer lays them out (an interleaved
// position, uv, colour; or fewer), made once the program links.
void make_fetch(Program &p, const std::map<std::string, GLuint> &binds)
{
    GX2AttribStream streams[3];
    uint32_t n = 0;
    for (const auto &b : binds) {
        if (b.second > 2)
            continue;
        const int loc = vs_attrib(p.vs, b.first.c_str());
        p.attrib_location[b.second] = loc;
        if (loc < 0)
            continue;
        GX2AttribStream &s = streams[n++];
        s = GX2AttribStream{};
        s.location = uint32_t(loc);
        s.buffer = b.second;   // a buffer each (the pointers may be anywhere)
        s.offset = 0;
        s.type = GX2_ATTRIB_INDEX_PER_VERTEX;
        s.aluDivisor = 0;
        s.endianSwap = GX2_ENDIAN_SWAP_DEFAULT;
        // Set again per draw if the format differs (see draw): position 3 floats, uv 2, colour 4 bytes.
        if (b.second == 0) {
            s.format = GX2_ATTRIB_FORMAT_FLOAT_32_32_32;
            s.mask = GX2_COMP_MAP(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_1);
        } else if (b.second == 1) {
            s.format = GX2_ATTRIB_FORMAT_FLOAT_32_32;
            s.mask = GX2_COMP_MAP(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1);
        } else {
            s.format = GX2_ATTRIB_FORMAT_UNORM_8_8_8_8;
            // A uint32_t 0xAABBGGRR (GpuVertex::color): bytes A, B, G, R in the Espresso's memory.
            s.mask = GX2_COMP_MAP(GX2_SQ_SEL_W, GX2_SQ_SEL_Z, GX2_SQ_SEL_Y, GX2_SQ_SEL_X);
            s.endianSwap = GX2_ENDIAN_SWAP_NONE;
        }
    }
    const uint32_t size = GX2CalcFetchShaderSizeEx(n, GX2_FETCH_SHADER_TESSELLATION_NONE, GX2_TESSELLATION_MODE_DISCRETE);
    p.fetch_program = gpu_alloc(size, GX2_SHADER_PROGRAM_ALIGNMENT);
    GX2InitFetchShaderEx(&p.fetch, static_cast<uint8_t *>(p.fetch_program), n, streams,
                         GX2_FETCH_SHADER_TESSELLATION_NONE, GX2_TESSELLATION_MODE_DISCRETE);
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU_SHADER, p.fetch_program, size);
}

void free_program(Program &p)
{
    FreeShaders(p.vs, p.ps);
    gpu_free(p.fetch_program);
    p.vs = nullptr;
    p.ps = nullptr;
    p.fetch_program = nullptr;
}

GX2Sampler *sampler_for(const Texture &t)
{
    const bool clamp = t.wrap_s == GL_CLAMP_TO_EDGE;
    const bool linear = t.mag_filter == GL_LINEAR;
    return &samplers[clamp ? 1 : 0][linear ? 1 : 0];
}

// Sets the program's shaders, uniforms and textures.
bool apply_program(Program &p, bool flip)
{
    if (!p.linked || !p.vs || !p.ps)
        return false;
    GX2SetFetchShader(&p.fetch);
    GX2SetVertexShader(p.vs);
    GX2SetPixelShader(p.ps);
    if (p.flip_offset >= 0) {
        const float f[4] = { flip ? -1.0f : 1.0f, 0, 0, 0 };
        GX2SetVertexUniformReg(uint32_t(p.flip_offset), 4, f);
    }
    for (size_t i = 0; i < p.uniforms.size(); i++) {
        const Uniform &u = p.uniforms[i];
        if (u.sampler) {
            if (p.ps_sampler[i] < 0)
                continue;
            Texture *t = find(textures, st.texture_unit[std::clamp(u.unit, 0, 1)]);
            if (!t || !t->made)
                continue;
            GX2SetPixelTexture(&t->tex, uint32_t(p.ps_sampler[i]));
            GX2SetPixelSampler(sampler_for(*t), uint32_t(p.ps_sampler[i]));
            t->used_in = batch;
        } else {
            if (p.vs_offset[i] >= 0)
                GX2SetVertexUniformReg(uint32_t(p.vs_offset[i]), 4, u.v);
            if (p.ps_offset[i] >= 0)
                GX2SetPixelUniformReg(uint32_t(p.ps_offset[i]), 4, u.v);
        }
    }
    return true;
}

void *ring_take(size_t size)
{
    size = (size + 255) & ~size_t(255);
    if (size > kRingSize)
        return nullptr;
    if (ring_at + size > kRingSize)
        wait_gpu();
    void *p = ring + ring_at;
    ring_at += size;
    return p;
}

// Draws `count` vertices from the attribute arrays with the current program.
void draw_vertices(GLint first, GLsizei count)
{
    if (lost)
        return;
    Program *p = find(programs, st.program);
    if (!p || count <= 0)
        return;
    const Target t = target();
    if (!t.color)
        return;
    apply_target_and_state(t);
    if (!apply_program(*p, true))
        return;
    for (int i = 0; i < 3; i++) {
        const Attrib &a = st.attribs[i];
        if (!a.enabled || p->attrib_location[i] < 0)
            continue;
        const size_t elem = a.type == GL_FLOAT ? size_t(a.size) * 4 : size_t(a.size);
        const size_t stride = a.stride ? size_t(a.stride) : elem;
        const uint8_t *src = a.pointer;
        if (st.array_buffer)   // a buffer object's: the pointer is an offset into it
            src = buffers[st.array_buffer].data() + reinterpret_cast<uintptr_t>(a.pointer);
        const size_t bytes = stride * size_t(first + count);
        void *dst = ring_take(bytes);
        if (!dst)
            return;
        std::memcpy(dst, src, bytes);
        GX2Invalidate(GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER, dst, uint32_t(bytes));
        GX2SetAttribBuffer(uint32_t(i), uint32_t(bytes), uint32_t(stride), dst);
    }
    GX2DrawEx(GX2_PRIMITIVE_MODE_TRIANGLES, uint32_t(count), uint32_t(first), 1);
    if (t.color)
        t.color->used_in = batch;
}

// A colour target written by the GPU, readied to be read as a texture or by the CPU.
void flush_target(Texture &t)
{
    if (t.made)
        GX2Invalidate(GX2_INVALIDATE_MODE_COLOR_BUFFER, t.tex.surface.image, t.tex.surface.imageSize);
}

// The engine's RGBA pixels are uint32_t 0xAABBGGRR words (little-endian bytes R, G, B, A); on
// the big-endian Espresso they lie in memory as A, B, G, R. A texture holds R, G, B, A bytes,
// as the GPU writes them when drawing into it: the words are reversed on the way in and out.
void rgba_words_to_bytes(uint8_t *dst, const uint8_t *src, size_t n)
{
    for (size_t i = 0; i < n; i++, dst += 4, src += 4) {
        uint32_t v;
        std::memcpy(&v, src, 4);
        dst[0] = uint8_t(v);
        dst[1] = uint8_t(v >> 8);
        dst[2] = uint8_t(v >> 16);
        dst[3] = uint8_t(v >> 24);
    }
}

void bytes_to_rgba_words(uint8_t *dst, const uint8_t *src, size_t n)
{
    for (size_t i = 0; i < n; i++, dst += 4, src += 4) {
        const uint32_t v = uint32_t(src[0]) | uint32_t(src[1]) << 8 | uint32_t(src[2]) << 16 | uint32_t(src[3]) << 24;
        std::memcpy(dst, &v, 4);
    }
}

bool make_texture(Texture &t, int w, int h, GLenum format, bool render_target)
{
    if (t.made) {
        if (int(t.tex.surface.width) == w && int(t.tex.surface.height) == h && t.format == format)
            return true;
        if (t.used_in == batch)
            wait_gpu();
        gpu_free(t.tex.surface.image);
        t.made = false;
        t.color_made = false;
    }
    t.format = format;
    t.bpp = format == GL_LUMINANCE ? 1 : 4;
    GX2Texture &x = t.tex;
    x = GX2Texture{};
    x.surface.dim = GX2_SURFACE_DIM_TEXTURE_2D;
    x.surface.width = uint32_t(w);
    x.surface.height = uint32_t(h);
    x.surface.depth = 1;
    x.surface.mipLevels = 1;
    x.surface.format = format == GL_LUMINANCE ? GX2_SURFACE_FORMAT_UNORM_R8 : GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8;
    x.surface.aa = GX2_AA_MODE1X;
    x.surface.use = render_target || format == GL_RGBA ? GX2_SURFACE_USE_TEXTURE_COLOR_BUFFER_TV : GX2_SURFACE_USE_TEXTURE;
    x.surface.tileMode = GX2_TILE_MODE_LINEAR_ALIGNED;
    x.viewNumSlices = 1;
    x.compMap = format == GL_LUMINANCE ? GX2_COMP_MAP(GX2_SQ_SEL_R, GX2_SQ_SEL_R, GX2_SQ_SEL_R, GX2_SQ_SEL_1)
                                       : GX2_COMP_MAP(GX2_SQ_SEL_R, GX2_SQ_SEL_G, GX2_SQ_SEL_B, GX2_SQ_SEL_A);
    GX2CalcSurfaceSizeAndAlignment(&x.surface);
    GX2InitTextureRegs(&x);
    x.surface.image = gpu_alloc(x.surface.imageSize, x.surface.alignment);
    if (!x.surface.image)
        return false;
    std::memset(x.surface.image, 0, x.surface.imageSize);
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, x.surface.image, x.surface.imageSize);
    t.made = true;
    return true;
}

void upload(Texture &t, int x0, int y0, int w, int h, GLenum format, const void *pixels, int unpack_align)
{
    if (!t.made || !pixels || w <= 0 || h <= 0)
        return;
    if (t.used_in == batch)   // the GPU may still read the old texels for a draw before this
        wait_gpu();
    const int bpp = format == GL_LUMINANCE ? 1 : 4;
    const size_t src_pitch = (size_t(w) * bpp + size_t(unpack_align) - 1) / size_t(unpack_align) * size_t(unpack_align);
    const size_t dst_pitch = size_t(t.tex.surface.pitch) * size_t(t.bpp);
    uint8_t *base = static_cast<uint8_t *>(t.tex.surface.image);
    const uint8_t *src = static_cast<const uint8_t *>(pixels);
    for (int y = 0; y < h; y++) {
        const int ty = y0 + y;
        if (ty < 0 || ty >= int(t.tex.surface.height))
            continue;
        uint8_t *dst = base + size_t(ty) * dst_pitch + size_t(x0) * size_t(t.bpp);
        const uint8_t *row = src + size_t(y) * src_pitch;
        if (bpp == 4)
            rgba_words_to_bytes(dst, row, size_t(w));
        else
            std::memcpy(dst, row, size_t(w));
    }
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, base, t.tex.surface.imageSize);
}

int unpack_alignment = 4, pack_alignment = 4;

GLuint make_program(const char *vs, const char *fs, std::string &error)
{
    const GLuint v = glCreateShader(GL_VERTEX_SHADER), f = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(v, 1, &vs, nullptr);
    glShaderSource(f, 1, &fs, nullptr);
    const GLuint p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glBindAttribLocation(p, 0, "a_pos");
    glBindAttribLocation(p, 1, "a_uv");
    glBindAttribLocation(p, 2, "a_color");
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        error = programs[p]->log;
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

const char *kPresentVs = R"(
attribute vec3 a_pos;
attribute vec2 a_uv;
uniform vec4 u_xform;
varying vec2 v_uv;
void main() {
    v_uv = a_uv;
    gl_Position = vec4(a_pos.xy * u_xform.xy + u_xform.zw, 0.0, 1.0);
}
)";
const char *kPresentFs = R"(
uniform sampler2D u_tex;
varying vec2 v_uv;
void main() {
    gl_FragColor = vec4(texture2D(u_tex, v_uv).rgb, 1.0);
}
)";
const char *kClearVs = R"(
attribute vec3 a_pos;
void main() {
    gl_Position = vec4(a_pos, 1.0);
}
)";
const char *kClearFs = R"(
uniform vec4 u_color;
void main() {
    gl_FragColor = u_color;
}
)";

// A clear inside the scissor box, as GL's: the box drawn over with the clear values.
void clear_by_drawing(GLbitfield mask)
{
    Program *p = find(programs, clear_program);
    if (!p)
        return;
    const State saved = st;
    st.blend = false;
    st.depth_test = (mask & GL_DEPTH_BUFFER_BIT) != 0;
    st.depth_mask = st.depth_test;
    st.depth_func = GL_ALWAYS;
    if (!(mask & GL_COLOR_BUFFER_BIT))
        st.color_mask[0] = st.color_mask[1] = st.color_mask[2] = st.color_mask[3] = false;
    st.viewport[0] = st.viewport[1] = 0;
    const Target t = target();
    st.viewport[2] = t.width;
    st.viewport[3] = t.height;
    st.program = clear_program;
    std::copy(std::begin(saved.clear_color), std::end(saved.clear_color), p->uniforms[0].v);
    const float z = saved.clear_depth * 2.0f - 1.0f;
    static float quad[6][3];
    const float corners[6][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, -1 }, { 1, 1 }, { -1, 1 } };
    for (int i = 0; i < 6; i++) {
        quad[i][0] = corners[i][0];
        quad[i][1] = corners[i][1];
        quad[i][2] = z;
    }
    st.array_buffer = 0;
    st.attribs[0] = Attrib{ true, 3, GL_FLOAT, GL_FALSE, 12, reinterpret_cast<const uint8_t *>(quad) };
    st.attribs[1].enabled = st.attribs[2].enabled = false;
    draw_vertices(0, 6);
    st = saved;
}

} // namespace

// --- OpenGL 1.1.

void glBindTexture(GLenum, GLuint texture) { st.texture_unit[st.active_unit] = texture; }
void glBlendFunc(GLenum, GLenum) {}   // (the renderer only asks for SRC_ALPHA, ONE_MINUS_SRC_ALPHA)

void glClear(GLbitfield mask)
{
    if (lost)
        return;
    const Target t = target();
    if (!t.color)
        return;
    const bool whole = !st.scissor_test || (st.scissor[0] <= 0 && st.scissor[1] <= 0 &&
                                            st.scissor[0] + st.scissor[2] >= t.width &&
                                            st.scissor[1] + st.scissor[3] >= t.height);
    const bool all_channels = st.color_mask[0] && st.color_mask[1] && st.color_mask[2] && st.color_mask[3];
    if (!whole || ((mask & GL_COLOR_BUFFER_BIT) && !all_channels)) {
        clear_by_drawing(mask);
        return;
    }
    if (mask & GL_COLOR_BUFFER_BIT) {
        make_color_buffer(*t.color);
        GX2ClearColor(&t.color->color, st.clear_color[0], st.clear_color[1], st.clear_color[2], st.clear_color[3]);
        t.color->used_in = batch;
    }
    if ((mask & GL_DEPTH_BUFFER_BIT) && t.depth && t.depth->made && st.depth_mask)
        GX2ClearDepthStencilEx(&t.depth->depth, st.clear_depth, 0, GX2_CLEAR_FLAGS_DEPTH);
    restore_context();
}

void glClearColor(GLclampf r, GLclampf g, GLclampf b, GLclampf a)
{
    st.clear_color[0] = r;
    st.clear_color[1] = g;
    st.clear_color[2] = b;
    st.clear_color[3] = a;
}

void glClearDepth(GLclampd depth) { st.clear_depth = float(depth); }

void glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a)
{
    st.color_mask[0] = r;
    st.color_mask[1] = g;
    st.color_mask[2] = b;
    st.color_mask[3] = a;
}

void glDeleteTextures(GLsizei n, const GLuint *ids)
{
    for (GLsizei i = 0; i < n; i++)
        if (Texture *t = find(textures, ids[i])) {
            if (t->used_in == batch)
                wait_gpu();
            if (t->made)
                gpu_free(t->tex.surface.image);
            textures[ids[i]].reset();
        }
}

void glDepthFunc(GLenum func) { st.depth_func = func; }
void glDepthMask(GLboolean flag) { st.depth_mask = flag; }

static bool *cap(GLenum c)
{
    switch (c) {
    case GL_BLEND: return &st.blend;
    case GL_DEPTH_TEST: return &st.depth_test;
    case GL_SCISSOR_TEST: return &st.scissor_test;
    default: return nullptr;
    }
}

void glDisable(GLenum c)
{
    if (bool *b = cap(c))
        *b = false;
}

void glEnable(GLenum c)
{
    if (bool *b = cap(c))
        *b = true;
}

void glDrawArrays(GLenum, GLint first, GLsizei count) { draw_vertices(first, count); }

void glFinish()
{
    if (lost)
        return;
    GX2Flush();
    wait_gpu();
}

void glFlush()
{
    if (!lost)
        GX2Flush();
}

void glGenTextures(GLsizei n, GLuint *ids)
{
    for (GLsizei i = 0; i < n; i++)
        ids[i] = add(textures);
}

const GLubyte *glGetString(GLenum name)
{
    switch (name) {
    case GL_VERSION: return reinterpret_cast<const GLubyte *>("OpenGL ES 2.0 subset on GX2");
    case GL_RENDERER: return reinterpret_cast<const GLubyte *>("Wii U GX2 (gx2gl)");
    default: return reinterpret_cast<const GLubyte *>("");
    }
}

void glPixelStorei(GLenum pname, GLint param)
{
    if (pname == GL_UNPACK_ALIGNMENT)
        unpack_alignment = std::max(1, param);
    else if (pname == GL_PACK_ALIGNMENT)
        pack_alignment = std::max(1, param);
}

void glReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum, void *pixels)
{
    const Target t = target();
    if (!t.color || !t.color->made || !pixels || lost)
        return;
    flush_target(*t.color);
    GX2Flush();
    wait_gpu();
    const GX2Surface &s = t.color->tex.surface;
    DCInvalidateRange(s.image, s.imageSize);
    const int bpp = format == GL_LUMINANCE ? 1 : 4;
    const size_t out_pitch = (size_t(w) * bpp + size_t(pack_alignment) - 1) / size_t(pack_alignment) * size_t(pack_alignment);
    const uint8_t *base = static_cast<const uint8_t *>(s.image);
    uint8_t *out = static_cast<uint8_t *>(pixels);
    for (int row = 0; row < h; row++) {
        const int sy = y + row;
        if (sy < 0 || sy >= int(s.height))
            continue;
        for (int col = 0; col < w; col++) {
            const int sx = x + col;
            if (sx < 0 || sx >= int(s.width))
                continue;
            const uint8_t *px = base + (size_t(sy) * s.pitch + size_t(sx)) * 4;
            if (bpp == 4)
                bytes_to_rgba_words(out + size_t(row) * out_pitch + size_t(col) * 4, px, 1);
            else
                std::memcpy(out + size_t(row) * out_pitch + size_t(col) * bpp, px, size_t(bpp));
        }
    }
}

void glScissor(GLint x, GLint y, GLsizei w, GLsizei h)
{
    st.scissor[0] = x;
    st.scissor[1] = y;
    st.scissor[2] = w;
    st.scissor[3] = h;
}

void glTexImage2D(GLenum, GLint, GLint, GLsizei w, GLsizei h, GLint, GLenum format, GLenum, const void *pixels)
{
    Texture *t = find(textures, st.texture_unit[st.active_unit]);
    if (!t || !make_texture(*t, w, h, format, false))
        return;
    upload(*t, 0, 0, w, h, format, pixels, unpack_alignment);
}

void glTexParameteri(GLenum, GLenum pname, GLint param)
{
    Texture *t = find(textures, st.texture_unit[st.active_unit]);
    if (!t)
        return;
    switch (pname) {
    case GL_TEXTURE_MIN_FILTER: t->min_filter = param; break;
    case GL_TEXTURE_MAG_FILTER: t->mag_filter = param; break;
    case GL_TEXTURE_WRAP_S: t->wrap_s = param; break;
    case GL_TEXTURE_WRAP_T: t->wrap_t = param; break;
    default: break;
    }
}

void glTexSubImage2D(GLenum, GLint, GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum, const void *pixels)
{
    if (Texture *t = find(textures, st.texture_unit[st.active_unit]))
        upload(*t, x, y, w, h, format, pixels, unpack_alignment);
}

void glViewport(GLint x, GLint y, GLsizei w, GLsizei h)
{
    st.viewport[0] = x;
    st.viewport[1] = y;
    st.viewport[2] = w;
    st.viewport[3] = h;
}

// --- OpenGL 2.0 and the framebuffer objects.

void glActiveTexture(GLenum texture) { st.active_unit = std::clamp(int(texture - GL_TEXTURE0), 0, 1); }

GLuint glCreateShader(GLenum type)
{
    const GLuint id = add(shaders);
    shaders[id]->type = type;
    return id;
}

void glShaderSource(GLuint shader, GLsizei count, const GLchar *const *strings, const GLint *lengths)
{
    Shader *s = find(shaders, shader);
    if (!s)
        return;
    s->source.clear();
    for (GLsizei i = 0; i < count; i++)
        s->source += lengths && lengths[i] >= 0 ? std::string(strings[i], size_t(lengths[i])) : std::string(strings[i]);
}

void glCompileShader(GLuint) {}   // compiled when the program links (the attributes' places are known then)

void glGetShaderiv(GLuint, GLenum pname, GLint *params)
{
    if (params)
        *params = pname == GL_COMPILE_STATUS ? GL_TRUE : 0;
}

void glGetShaderInfoLog(GLuint, GLsizei size, GLsizei *length, GLchar *log)
{
    if (length)
        *length = 0;
    if (log && size > 0)
        log[0] = 0;
}

void glDeleteShader(GLuint shader)
{
    if (shader < shaders.size())
        shaders[shader].reset();
}

GLuint glCreateProgram() { return add(programs); }

void glAttachShader(GLuint program, GLuint shader)
{
    if (Program *p = find(programs, program))
        p->shaders.push_back(shader);
}

void glBindAttribLocation(GLuint program, GLuint index, const GLchar *name)
{
    if (Program *p = find(programs, program))
        p->attrib_bind[name] = index;
}

void glLinkProgram(GLuint program)
{
    Program *p = find(programs, program);
    if (!p)
        return;
    free_program(*p);
    p->linked = false;
    p->uniforms.clear();
    p->log.clear();
    std::string vs, fs;
    for (GLuint id : p->shaders)
        if (Shader *s = find(shaders, id))
            (s->type == GL_VERTEX_SHADER ? vs : fs) = s->source;
    read_uniforms(*p, vs);
    read_uniforms(*p, fs);
    const std::string vs2 = rewrite(vs, true, p->attrib_bind), fs2 = rewrite(fs, false, p->attrib_bind);
    char log[2048] = {};
    // Register mode: the renderer sets its loose uniforms with GX2Set*UniformReg.
    if (CompileShaderPair(vs2.c_str(), fs2.c_str(), GLSL_COMPILE_REGISTER, &p->vs, &p->ps, log, sizeof log,
                          GLSL_COMPILER_FLAG_NONE) == GLSL_SHADER_MODE_ERROR) {
        p->log = std::string("shader: ") + log;
        std::printf("gx2gl: %s\n--- vertex\n%s\n--- pixel\n%s\n", p->log.c_str(), vs2.c_str(), fs2.c_str());
        p->vs = nullptr;
        p->ps = nullptr;
        return;
    }
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU_SHADER, p->vs->program, p->vs->size);
    GX2Invalidate(GX2_INVALIDATE_MODE_CPU_SHADER, p->ps->program, p->ps->size);
    p->vs_offset.assign(p->uniforms.size(), -1);
    p->ps_offset.assign(p->uniforms.size(), -1);
    p->ps_sampler.assign(p->uniforms.size(), -1);
    for (size_t i = 0; i < p->uniforms.size(); i++) {
        const char *name = p->uniforms[i].name.c_str();
        if (p->uniforms[i].sampler) {
            p->ps_sampler[i] = ps_sampler(p->ps, name);
        } else {
            p->vs_offset[i] = vs_uniform(p->vs, name);
            p->ps_offset[i] = ps_uniform(p->ps, name);
        }
    }
    p->flip_offset = vs_uniform(p->vs, "ts_flip");
    make_fetch(*p, p->attrib_bind);
    p->linked = true;
}

void glGetProgramiv(GLuint program, GLenum pname, GLint *params)
{
    Program *p = find(programs, program);
    if (!params)
        return;
    if (pname == GL_LINK_STATUS)
        *params = p && p->linked ? GL_TRUE : GL_FALSE;
    else if (pname == GL_INFO_LOG_LENGTH)
        *params = p ? GLint(p->log.size() + 1) : 0;
    else
        *params = 0;
}

void glGetProgramInfoLog(GLuint program, GLsizei size, GLsizei *length, GLchar *log)
{
    Program *p = find(programs, program);
    const std::string text = p ? p->log : std::string();
    const size_t n = size > 0 ? std::min(text.size(), size_t(size) - 1) : 0;
    if (log && size > 0) {
        std::memcpy(log, text.data(), n);
        log[n] = 0;
    }
    if (length)
        *length = GLsizei(n);
}

void glDeleteProgram(GLuint program)
{
    if (Program *p = find(programs, program)) {
        wait_gpu();
        free_program(*p);
        programs[program].reset();
        if (st.program == program)
            st.program = 0;
    }
}

void glUseProgram(GLuint program) { st.program = program; }

GLint glGetUniformLocation(GLuint program, const GLchar *name)
{
    Program *p = find(programs, program);
    if (!p)
        return -1;
    for (size_t i = 0; i < p->uniforms.size(); i++)
        if (p->uniforms[i].name == name)
            return GLint(program << 8 | i);
    return -1;
}

static Uniform *uniform_at(GLint location)
{
    if (location < 0)
        return nullptr;
    Program *p = find(programs, GLuint(location) >> 8);
    const size_t i = size_t(location & 0xff);
    return p && i < p->uniforms.size() ? &p->uniforms[i] : nullptr;
}

void glUniform1i(GLint location, GLint v)
{
    if (Uniform *u = uniform_at(location))
        u->unit = v;
}

void glUniform4f(GLint location, GLfloat a, GLfloat b, GLfloat c, GLfloat d)
{
    if (Uniform *u = uniform_at(location)) {
        u->v[0] = a;
        u->v[1] = b;
        u->v[2] = c;
        u->v[3] = d;
    }
}

void glEnableVertexAttribArray(GLuint index)
{
    if (index < 3)
        st.attribs[index].enabled = true;
}

void glVertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride,
                           const void *pointer)
{
    if (index < 3)
        st.attribs[index] = Attrib{ st.attribs[index].enabled, size, type, normalized, stride,
                                    static_cast<const uint8_t *>(pointer) };
}

void glGenFramebuffers(GLsizei n, GLuint *ids)
{
    for (GLsizei i = 0; i < n; i++)
        ids[i] = add(framebuffers);
}

void glDeleteFramebuffers(GLsizei n, const GLuint *ids)
{
    for (GLsizei i = 0; i < n; i++)
        if (ids[i] && ids[i] < framebuffers.size()) {
            framebuffers[ids[i]].reset();
            if (st.framebuffer == ids[i])
                st.framebuffer = 0;
        }
}

void glBindFramebuffer(GLenum, GLuint framebuffer)
{
    if (st.framebuffer == framebuffer)
        return;
    // The target drawn so far is ready to be read as a texture.
    const Target before = target();
    if (before.color)
        flush_target(*before.color);
    st.framebuffer = framebuffer;
}

void glFramebufferTexture2D(GLenum, GLenum, GLenum, GLuint texture, GLint)
{
    if (Framebuffer *f = find(framebuffers, st.framebuffer)) {
        f->color = texture;
        if (Texture *t = find(textures, texture))
            t->color_made = false;
    }
}

GLenum glCheckFramebufferStatus(GLenum)
{
    Framebuffer *f = find(framebuffers, st.framebuffer);
    Texture *t = f ? find(textures, f->color) : nullptr;
    return t && t->made && t->format == GL_RGBA ? GL_FRAMEBUFFER_COMPLETE : GL_FRAMEBUFFER_UNSUPPORTED;
}

void glGenRenderbuffers(GLsizei n, GLuint *ids)
{
    for (GLsizei i = 0; i < n; i++)
        ids[i] = add(renderbuffers);
}

void glBindRenderbuffer(GLenum, GLuint renderbuffer) { st.renderbuffer = renderbuffer; }

void glRenderbufferStorage(GLenum, GLenum, GLsizei w, GLsizei h)
{
    Renderbuffer *r = find(renderbuffers, st.renderbuffer);
    if (!r)
        return;
    if (r->made) {
        wait_gpu();
        gpu_free(r->depth.surface.image);
        gpu_free(r->depth.hiZPtr);
    }
    GX2DepthBuffer &d = r->depth;
    d = GX2DepthBuffer{};
    d.surface.dim = GX2_SURFACE_DIM_TEXTURE_2D;
    d.surface.width = uint32_t(w);
    d.surface.height = uint32_t(h);
    d.surface.depth = 1;
    d.surface.mipLevels = 1;
    d.surface.format = GX2_SURFACE_FORMAT_FLOAT_R32;
    d.surface.aa = GX2_AA_MODE1X;
    d.surface.use = GX2_SURFACE_USE_TEXTURE | GX2_SURFACE_USE_DEPTH_BUFFER;
    d.surface.tileMode = GX2_TILE_MODE_DEFAULT;
    d.viewNumSlices = 1;
    d.depthClear = 1.0f;
    GX2CalcSurfaceSizeAndAlignment(&d.surface);
    GX2InitDepthBufferRegs(&d);
    d.surface.image = gpu_alloc(d.surface.imageSize, d.surface.alignment);
    r->made = d.surface.image != nullptr;
    if (r->made)
        GX2Invalidate(GX2_INVALIDATE_MODE_CPU, d.surface.image, d.surface.imageSize);
}

void glFramebufferRenderbuffer(GLenum, GLenum, GLenum, GLuint renderbuffer)
{
    if (Framebuffer *f = find(framebuffers, st.framebuffer))
        f->depth = renderbuffer;
}

void glDeleteRenderbuffers(GLsizei n, const GLuint *ids)
{
    for (GLsizei i = 0; i < n; i++)
        if (Renderbuffer *r = find(renderbuffers, ids[i])) {
            wait_gpu();
            if (r->made)
                gpu_free(r->depth.surface.image);
            renderbuffers[ids[i]].reset();
        }
}

void glGenBuffers(GLsizei n, GLuint *ids)
{
    for (GLsizei i = 0; i < n; i++) {
        buffers.emplace_back();
        ids[i] = GLuint(buffers.size() - 1);
    }
}

void glDeleteBuffers(GLsizei n, const GLuint *ids)
{
    for (GLsizei i = 0; i < n; i++)
        if (ids[i] < buffers.size())
            buffers[ids[i]].clear();
}

void glBindBuffer(GLenum, GLuint buffer) { st.array_buffer = buffer < buffers.size() ? buffer : 0; }

void glBufferData(GLenum, GLsizeiptr size, const void *data, GLenum)
{
    if (!st.array_buffer)
        return;
    std::vector<uint8_t> &b = buffers[st.array_buffer];
    b.assign(size_t(size), 0);
    if (data)
        std::memcpy(b.data(), data, size_t(size));
}

// --- Start, present.

namespace ts::gx2gl {

bool gfx_up = false;

bool init(int width, int height, const char **error)
{
    if (!(gfx_up = WHBGfxInit())) {
        *error = "the GPU couldn't be started (WHBGfxInit)";
        return false;
    }
    if (!glsl_init()) {
        *error = "the shader compiler didn't start";
        return false;
    }
    context = static_cast<GX2ContextState *>(gpu_alloc(sizeof(GX2ContextState), GX2_CONTEXT_STATE_ALIGNMENT));
    GX2SetupContextStateEx(context, TRUE);
    GX2SetContextState(context);
    ring = static_cast<uint8_t *>(gpu_alloc(kRingSize, GX2_VERTEX_BUFFER_ALIGNMENT));
    for (int clamp = 0; clamp < 2; clamp++)
        for (int linear = 0; linear < 2; linear++)
            GX2InitSampler(&samplers[clamp][linear], clamp ? GX2_TEX_CLAMP_MODE_CLAMP : GX2_TEX_CLAMP_MODE_WRAP,
                           linear ? GX2_TEX_XY_FILTER_MODE_LINEAR : GX2_TEX_XY_FILTER_MODE_POINT);
    // The default framebuffer.
    screen_w = width;
    screen_h = height;
    glGenTextures(1, &screen_texture);
    glBindTexture(GL_TEXTURE_2D, screen_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glGenRenderbuffers(1, &screen_depth);
    glBindRenderbuffer(GL_RENDERBUFFER, screen_depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, width, height);
    glGenFramebuffers(1, &screen_framebuffer);
    const GLuint bound = st.framebuffer;
    st.framebuffer = screen_framebuffer;
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, screen_texture, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, screen_depth);
    st.framebuffer = bound;
    glBindTexture(GL_TEXTURE_2D, 0);
    glViewport(0, 0, width, height);
    static std::string message;
    present_program = make_program(kPresentVs, kPresentFs, message);
    clear_program = present_program ? make_program(kClearVs, kClearFs, message) : 0;
    if (!present_program || !clear_program) {
        message = "the shaders didn't compile: " + message;
        *error = message.c_str();
        return false;
    }
    present_tex = glGetUniformLocation(present_program, "u_tex");
    present_xform = glGetUniformLocation(present_program, "u_xform");
    return true;
}

// Where the picture goes on a screen w x h: fitted, centred.
static void fit(float w, float h, float &x0, float &y0, float &fw, float &fh)
{
    const float s = std::min(w / float(screen_w), h / float(screen_h));
    fw = float(screen_w) * s;
    fh = float(screen_h) * s;
    x0 = (w - fw) * 0.5f;
    y0 = (h - fh) * 0.5f;
}

static void draw_screen(float w, float h)
{
    Program *p = find(programs, present_program);
    Texture *t = find(textures, screen_texture);
    if (!p || !t)
        return;
    float x0, y0, fw, fh;
    fit(w, h, x0, y0, fw, fh);
    GX2SetViewport(x0, y0, fw, fh, 0.0f, 1.0f);
    GX2SetScissor(0, 0, uint32_t(w), uint32_t(h));
    GX2SetColorControl(GX2_LOGIC_OP_COPY, 0x00, FALSE, TRUE);
    GX2SetDepthOnlyControl(FALSE, FALSE, GX2_COMPARE_FUNC_ALWAYS);
    GX2SetTargetChannelMasks(GX2_CHANNEL_MASK_RGBA, GX2ChannelMask(0), GX2ChannelMask(0),
                             GX2ChannelMask(0), GX2ChannelMask(0), GX2ChannelMask(0),
                             GX2ChannelMask(0), GX2ChannelMask(0));
    GX2SetCullOnlyControl(GX2_FRONT_FACE_CCW, FALSE, FALSE);
    GX2SetShaderMode(GX2_SHADER_MODE_UNIFORM_REGISTER);
    // A quad over the whole viewport; v = 1 at the top (the picture's memory is GL's, bottom row first).
    static const float quad[6][5] = { { -1, -1, 0, 0, 0 }, { 1, -1, 0, 1, 0 }, { 1, 1, 0, 1, 1 },
                                      { -1, -1, 0, 0, 0 }, { 1, 1, 0, 1, 1 }, { -1, 1, 0, 0, 1 } };
    const State saved = st;
    st.texture_unit[0] = screen_texture;
    p->uniforms[size_t(present_tex & 0xff)].unit = 0;
    Uniform &xf = p->uniforms[size_t(present_xform & 0xff)];
    xf.v[0] = xf.v[1] = 1;
    xf.v[2] = xf.v[3] = 0;
    apply_program(*p, false);
    for (int i = 0; i < 2; i++) {
        void *dst = ring_take(sizeof quad);
        std::memcpy(dst, quad, sizeof quad);
        GX2Invalidate(GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER, dst, sizeof quad);
        GX2SetAttribBuffer(uint32_t(i), sizeof quad, 20, static_cast<uint8_t *>(dst) + (i ? 12 : 0));
    }
    GX2DrawEx(GX2_PRIMITIVE_MODE_TRIANGLES, 6, 0, 1);
    st = saved;
}

void (*overlay)(bool tv) = nullptr;

void lose() { lost = true; }

void present()
{
    if (lost)
        return;
    if (Texture *t = find(textures, screen_texture))
        flush_target(*t);
    WHBGfxBeginRender();
    WHBGfxBeginRenderTV();
    WHBGfxClearColor(0, 0, 0, 1);
    draw_screen(float(WHBGfxGetTVColourBuffer()->surface.width), float(WHBGfxGetTVColourBuffer()->surface.height));
    if (overlay)
        overlay(true);
    WHBGfxFinishRenderTV();
    WHBGfxBeginRenderDRC();
    WHBGfxClearColor(0, 0, 0, 1);
    draw_screen(float(WHBGfxGetDRCColourBuffer()->surface.width), float(WHBGfxGetDRCColourBuffer()->surface.height));
    if (overlay)
        overlay(false);
    WHBGfxFinishRenderDRC();
    WHBGfxFinishRender();
    wait_gpu();   // the ring and the textures are free again
    restore_context();
}

void drc_to_view(float x, float y, float &vx, float &vy)
{
    float x0, y0, fw, fh;
    fit(854.0f, 480.0f, x0, y0, fw, fh);
    vx = (x - x0) / fw * float(screen_w);
    vy = (y - y0) / fh * float(screen_h);
}

void shutdown()
{
    if (!gfx_up)
        return;
    gfx_up = false;
    if (!lost)
        GX2DrawDone();
    WHBGfxShutdown();
}

} // namespace ts::gx2gl

#endif // __WIIU__
