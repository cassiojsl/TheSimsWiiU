#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "core/env.h"
#include "core/fast_clock.h"
#include "gfx/sprite_renderer.h"
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

#include <algorithm>
#include <unordered_map>
#include <cmath>

namespace ts {

namespace {

// 2048 is the largest size every target handles well; 4 pages = 64 MB.
constexpr int kPageSize = 2048, kMaxPages = 4, kPadding = 1;
// The frames shown so far (vertex_frame_done, at every swap): a place let go is taken again only kAtlasRest
// frames later. On the Vita a picture is written straight into its page's memory (write_page), which the GPU
// may still be drawing an earlier frame from.
unsigned g_atlas_frame = 1;
constexpr unsigned kAtlasRest = 8;
// TS_ATLAS_SHELF_OLD=1: the packing as it was (place_old).
// (Asked when the first page is made, not when the program starts: the Vita's env.txt is read in main.)
bool atlas_old()
{
    static const bool old = std::getenv("TS_ATLAS_SHELF_OLD") != nullptr;
    return old;
}
// (kDepthRange, the lot depth that maps to the whole depth buffer, is draw_list.h's: the poses use it too.)

// GLSL that compiles as desktop GLSL 1.10, as GLSL ES 1.00 and through vitaGL.
const char *kVertexShader = R"(
attribute vec3 a_pos;
attribute vec2 a_uv;
attribute vec4 a_color;
uniform vec4 u_xform;
varying vec2 v_uv;
varying vec4 v_color;
void main() {
    v_uv = a_uv;
    v_color = a_color;
    gl_Position = vec4(a_pos.xy * u_xform.xy + u_xform.zw, a_pos.z, 1.0);
}
)";
const char *kFragmentShader = R"(
uniform sampler2D u_tex;
varying vec2 v_uv;
varying vec4 v_color;
void main() {
    gl_FragColor = texture2D(u_tex, v_uv) * v_color;
}
)";

// The depth compositing's (composite_depth): a sprite's pixel depth is its quad's (a_pos.z,
// clip space: a wall's plane at each corner, a sprite's at z-buffer value 255) less its
// z-buffer's share (u_params.x scaled by 1 - z, when u_params.y is 1), pushed back by
// u_params.z; with u_params.w, the see-through pixels are dropped (only fairly opaque ones
// hide what's behind, as in the software renderer).
const char *kDepthVertexShader = R"(
attribute vec3 a_pos;
attribute vec2 a_uv;
attribute vec4 a_color;
uniform vec4 u_xform;
varying vec2 v_uv;
varying vec4 v_color;
varying float v_z;
void main() {
    v_uv = a_uv;
    v_color = a_color;
    v_z = a_pos.z;
    gl_Position = vec4(a_pos.xy * u_xform.xy + u_xform.zw, 0.0, 1.0);
}
)";
const char *kDepthFragmentShader = R"(
uniform sampler2D u_tex;
uniform sampler2D u_ztex;
uniform vec4 u_params;
varying vec2 v_uv;
varying vec4 v_color;
varying float v_z;
void main() {
    vec4 c = texture2D(u_tex, v_uv) * v_color;
    if (c.a < (u_params.w > 0.5 ? 0.5 : 0.004))   // clear pixels never count (opaque only: half clear neither)
        discard;
    float z = v_z - u_params.y * (1.0 - texture2D(u_ztex, v_uv).r) * u_params.x + u_params.z;
    gl_FragDepth = clamp(z * 0.5 + 0.5, 0.0, 1.0);
    gl_FragColor = c;
}
)";

GLuint compile(GLenum type, const char *body, std::string &error)
{
#if defined(__vita__)
    const char *header = "";   // vitaGL's GLSL translator takes plain GLSL 1.10
#else
    const char *header = "#version 110\n";
#endif
    const char *parts[] = { header, body };
    GLuint s = gl::CreateShader(type);
    gl::ShaderSource(s, 2, parts, nullptr);
    gl::CompileShader(s);
    GLint ok = 0;
    gl::GetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024] = {};
        gl::GetShaderInfoLog(s, sizeof log, nullptr, log);
        error = std::string("shader: ") + log;
        gl::DeleteShader(s);
        return 0;
    }
    return s;
}

} // namespace

SpriteRenderer::~SpriteRenderer()
{
    reset_atlas();
    if (program_)
        gl::DeleteProgram(program_);
    if (depth_program_)
        gl::DeleteProgram(depth_program_);
}

bool SpriteRenderer::init(std::string &error)
{
    check_ = TS_ENV("TS_CHECK_ATLAS") != nullptr;
    GLuint vs = compile(GL_VERTEX_SHADER, kVertexShader, error);
    GLuint fs = vs ? compile(GL_FRAGMENT_SHADER, kFragmentShader, error) : 0;
    if (!fs)
        return false;
    program_ = gl::CreateProgram();
    gl::AttachShader(program_, vs);
    gl::AttachShader(program_, fs);
    gl::BindAttribLocation(program_, 0, "a_pos");
    gl::BindAttribLocation(program_, 1, "a_uv");
    gl::BindAttribLocation(program_, 2, "a_color");
    gl::LinkProgram(program_);
    gl::DeleteShader(vs);
    gl::DeleteShader(fs);
    GLint ok = 0;
    gl::GetProgramiv(program_, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024] = {};
        gl::GetProgramInfoLog(program_, sizeof log, nullptr, log);
        error = std::string("link: ") + log;
        return false;
    }
    xform_ = gl::GetUniformLocation(program_, "u_xform");
    sampler_ = gl::GetUniformLocation(program_, "u_tex");
    // The depth compositing's: without it (no depth output from a shader) only painter's order.
    std::string depth_error;
    GLuint dvs = compile(GL_VERTEX_SHADER, kDepthVertexShader, depth_error);
    GLuint dfs = dvs ? compile(GL_FRAGMENT_SHADER, kDepthFragmentShader, depth_error) : 0;
    if (dvs && dfs) {
        depth_program_ = gl::CreateProgram();
        gl::AttachShader(depth_program_, dvs);
        gl::AttachShader(depth_program_, dfs);
        gl::BindAttribLocation(depth_program_, 0, "a_pos");
        gl::BindAttribLocation(depth_program_, 1, "a_uv");
        gl::BindAttribLocation(depth_program_, 2, "a_color");
        gl::LinkProgram(depth_program_);
        GLint linked = 0;
        gl::GetProgramiv(depth_program_, GL_LINK_STATUS, &linked);
        if (!linked) {
            gl::DeleteProgram(depth_program_);
            depth_program_ = 0;
        } else {
            depth_xform_ = gl::GetUniformLocation(depth_program_, "u_xform");
            depth_tex_ = gl::GetUniformLocation(depth_program_, "u_tex");
            depth_ztex_ = gl::GetUniformLocation(depth_program_, "u_ztex");
            depth_params_ = gl::GetUniformLocation(depth_program_, "u_params");
        }
    }
    if (dvs)
        gl::DeleteShader(dvs);
    if (dfs)
        gl::DeleteShader(dfs);
    return true;
}

void gl_check(const char *what)
{
    bool (*mine)() = g_gl_mine.load();
    if (!mine || mine())
        return;
    static std::atomic<int> said{ 0 };
    if (said++ < 40)
        std::printf("GL from the wrong thread: %s\n", what);
}

void SpriteRenderer::update(const Image &img)
{
    gl_check("update");
    const auto it = slots_.find(&img);
    if (it == slots_.end() || size_t(it->second.page) >= pages_.size() || !sane(img))   // (its pixels let go: nothing to upload)
        return;
    glBindTexture(GL_TEXTURE_2D, pages_[size_t(it->second.page)].texture);
    glTexSubImage2D(GL_TEXTURE_2D, 0, it->second.x, it->second.y, img.width, img.height, GL_RGBA, GL_UNSIGNED_BYTE,
                    img.rgba.data());
    upload_depth(img, it->second);
}

// A sprite's z-buffer into its page's depth texture (rows padded to four bytes, the default
// unpack alignment); without one, the tile's middle (204), as the software renderer has it.
void SpriteRenderer::write_page(GLuint texture, const Slot &slot, int w, int h, const void *pixels, int bytes_per_pixel,
                                GLenum format)
{
    glBindTexture(GL_TEXTURE_2D, texture);
#if defined(__vita__)
    // Straight into the texture's own memory. glTexSubImage2D on a page the GPU may still be
    // drawing from makes vitaGL copy the whole page first (2048 x 2048: 16 MB, the depth 4 MB):
    // 100-250 ms a sprite in the 2026-10-26 logs, the stutter after every camera move. The
    // place written is the page's free space, which nothing drawn reads. vitaGL keeps these
    // (uncompressed) textures linear, rows a multiple of 8 pixels: the page's own width here.
    if (uint8_t *base = static_cast<uint8_t *>(vglGetTexDataPointer(GL_TEXTURE_2D))) {
        const size_t stride = size_t(kPageSize) * size_t(bytes_per_pixel), row = size_t(w) * size_t(bytes_per_pixel);
        const uint8_t *src = static_cast<const uint8_t *>(pixels);
        for (int y = 0; y < h; y++)
            std::memcpy(base + size_t(slot.y + y) * stride + size_t(slot.x) * size_t(bytes_per_pixel), src + size_t(y) * row, row);
        return;
    }
#endif
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, slot.x, slot.y, w, h, format, GL_UNSIGNED_BYTE, pixels);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
}

void SpriteRenderer::upload_depth(const Image &img, const Slot &slot)
{
    if (!depth_program_ || size_t(slot.page) >= pages_.size() || !pages_[size_t(slot.page)].depth)
        return;
    // Rows tightly packed, alignment 1: vitaGL has no GL_UNPACK_ALIGNMENT (only a row length) and
    // reads every upload as packed rows. Rows padded to 4 bytes (as GL's default alignment wants)
    // came out sheared there on every sprite whose width isn't a multiple of 4: its depth slanted
    // across it, so slices of it were hidden or shown wrongly by the depth composite - the sprite
    // breakup seen only on the Vita, held by the atlas till its next reset.
    std::vector<uint8_t> rows(size_t(img.width) * size_t(img.height), 204);
    if (img.depth.size() == rows.size())
        rows = img.depth;
    write_page(pages_[size_t(slot.page)].depth, slot, img.width, img.height, rows.data(), 1, GL_LUMINANCE);
}

void SpriteRenderer::reset_atlas()
{
    gl_check("reset_atlas");
    atlas_resets_++;
#if defined(__vita__)
    // The Vita's GPU draws a frame after the code has moved on; pages deleted (and their memory
    // given to the next ones, cleared and refilled) under a frame still being drawn would draw
    // that frame with pieces of its sprites missing, which the kept lot picture then holds (the
    // breakup seen only on the Vita). Wait for it first: resets are rare.
    if (!pages_.empty())
        glFinish();
#endif
    for (Page &p : pages_) {
        glDeleteTextures(1, &p.texture);
        if (p.depth)
            glDeleteTextures(1, &p.depth);
    }
    pages_.clear();
    slots_.clear();
    placed_px_ = live_px_ = palette_px_ = 0;
    for (int c = 0; c < kRowClasses; c++) {
        free_[c].clear();
        open_[c] = {};
    }
    reused_ = 0;
    sums_.clear();
    for (auto &r : repeat_)
        glDeleteTextures(1, &r.second.texture);
    repeat_.clear();
}

void SpriteRenderer::forget(const std::vector<const Image *> &images)
{
    gl_check("forget");
    forgets_ += unsigned(images.size());   // (the interface's kept list goes by it: a kept draw may point at one of these)
    for (const Image *i : images) {
        if (auto s = slots_.find(i); s != slots_.end()) {
            live_px_ -= std::min(live_px_, size_t(s->second.pixels));
            if (s->second.from_palette)
                palette_px_ -= std::min(palette_px_, size_t(s->second.pixels));
            if (s->second.rows >= 0 && s->second.rows < kRowClasses)   // its place: taken again after a rest (place())
                free_[s->second.rows].push_back({ s->second.page, s->second.x, s->second.y, s->second.w, g_atlas_frame });
            slots_.erase(s);
        }
        if (auto it = repeat_.find(i); it != repeat_.end()) {
            glDeleteTextures(1, &it->second.texture);
            repeat_.erase(it);
        }
        sums_.erase(i);
    }
}

namespace {

uint64_t fingerprint(const Image &img)
{
    uint64_t h = 1469598103934665603ull ^ (uint64_t(img.width) << 32 | uint32_t(img.height));
    const size_t n = img.rgba.size();
    for (size_t k = 0; k < 64 && n; k++) {
        h ^= img.rgba[k * n / 64];
        h *= 1099511628211ull;
    }
    return h;
}

} // namespace

void SpriteRenderer::remember(const Image &img)
{
    if (check_)
        sums_[&img] = fingerprint(img);
}

void SpriteRenderer::check(const Image &img)
{
    if (!check_)
        return;
    auto it = sums_.find(&img);
    if (it == sums_.end() || it->second == fingerprint(img))
        return;
    if (++mismatches_ <= 20)
        std::printf("atlas check: %dx%d image at %p is not the picture uploaded there (%d so far)\n", img.width,
                    img.height, static_cast<const void *>(&img), mismatches_);
    it->second = fingerprint(img);
}

// A texture of its own that wraps. OpenGL ES 2 only wraps power-of-two
// sizes; the game's roof textures are 32x32.
GLuint SpriteRenderer::repeating(const Image &img)
{
    if (!img.has_pixels())   // (let go by a trim: nothing to upload; drawn once it's back)
        return 0;
    auto it = repeat_.find(&img);
    if (it != repeat_.end()) {
        check(img);
        return it->second.texture;
    }
    remember(img);
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    // Other sizes (people's skins) only use coordinates 0-1, so clamping does.
    auto pow2 = [](int v) { return v > 0 && (v & (v - 1)) == 0; };
    const GLint wrap = pow2(img.width) && pow2(img.height) ? GL_REPEAT : GL_CLAMP_TO_EDGE;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, img.width, img.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, img.rgba.data());
    repeat_[&img] = { t, img.width, img.height };
    return t;
}

void SpriteRenderer::new_page()
{
    Page p;
    glGenTextures(1, &p.texture);
    glBindTexture(GL_TEXTURE_2D, p.texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    // Made empty, then cleared a strip at a time: a whole page's picture at once would need
    // 16 MB in one block of the console's heap, which a long session's heap no longer has.
    constexpr int kStrip = 64;
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kPageSize, kPageSize, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    {
        std::vector<uint32_t> clear(size_t(kPageSize) * kStrip, 0);
        for (int y = 0; y < kPageSize; y += kStrip)
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, y, kPageSize, kStrip, GL_RGBA, GL_UNSIGNED_BYTE, clear.data());
    }
    if (pages_.empty()) {   // the white texels for flat fills, at (0, 0)
        const std::vector<uint32_t> white(16, 0xffffffffu);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, white.data());
        p.shelf_x = 4 + kPadding;
        p.shelf_h = 4;
        if (!atlas_old())   // (place(): shelves below them)
            p.shelf_y = 4 + kPadding;
    }
    if (depth_program_) {   // a quarter of the colour page's size
        glGenTextures(1, &p.depth);
        glBindTexture(GL_TEXTURE_2D, p.depth);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, kPageSize, kPageSize, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, nullptr);
        const std::vector<uint8_t> back(size_t(kPageSize) * kStrip, 204);   // (2048 wide: rows a multiple of 4 bytes)
        for (int y = 0; y < kPageSize; y += kStrip)
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, y, kPageSize, kStrip, GL_LUMINANCE, GL_UNSIGNED_BYTE, back.data());
    }
    pages_.push_back(p);
}

bool SpriteRenderer::sane(const Image &img)
{
    if (img.width <= 0 || img.height <= 0 || img.width > kPageSize || img.height > kPageSize)
        return false;
    const size_t pixels = size_t(img.width) * size_t(img.height);
    return img.rgba.size() == pixels && (img.depth.empty() || img.depth.size() == pixels);
}

// The packing to 2026-11-18: rows filled left to right in the order the pictures came, each as tall as its
// tallest picture, a place never used twice. Measured in play on the test Vita: four pages (64 MB, and 16 of
// depth) holding 26-30 MB of pictures placed, 7.5-9.3 MB of them still pointed at; started over 7 times in
// 11 minutes (a whole redraw each).
bool SpriteRenderer::place_old(const Image &img, Slot &slot)
{
    if (pages_.empty())
        new_page();
    for (;;) {
        Page &p = pages_.back();
        if (p.shelf_x + img.width > kPageSize) {
            p.shelf_y += p.shelf_h + kPadding;
            p.shelf_x = 0;
            p.shelf_h = 0;
        }
        if (p.shelf_y + img.height <= kPageSize) {
            slot = { int(pages_.size()) - 1, p.shelf_x, p.shelf_y, img.width * img.height, img.from_palette, img.width, -1 };
            p.shelf_x += img.width + kPadding;
            p.shelf_h = std::max(p.shelf_h, img.height);
            filled(img, slot);
            return true;
        }
        static const int most = TS_ENV("TS_ATLAS_PAGES") ? std::atoi(TS_ENV("TS_ATLAS_PAGES")) : kMaxPages;   // debug
        if (int(pages_.size()) >= most)
            return false;
        new_page();
    }
}

// A picture's pixels (and its depth) into its place, counted.
void SpriteRenderer::filled(const Image &img, const Slot &slot)
{
    placed_px_ += size_t(slot.pixels);
    live_px_ += size_t(slot.pixels);
    if (slot.from_palette)
        palette_px_ += size_t(slot.pixels);
    const auto t0 = ts::FastClock::now();
    write_page(pages_[size_t(slot.page)].texture, slot, img.width, img.height, img.rgba.data(), 4, GL_RGBA);
    upload_depth(img, slot);
    uploads_++;
    upload_ms_ += std::chrono::duration<double, std::milli>(ts::FastClock::now() - t0).count();
}

// The height classes: 16, 24, 32, 48, 64, 96, 128, 192, 256 (two an octave: a shelf's pictures are within a
// third of its height), then every 64 rows to 2048. Two an octave all the way (to 2026-11-18, the first try)
// gave the neighbourhood's map three pages for 15 MB of pictures where the old packing had two: its tall
// pictures each opened a shelf up to half as tall again.
static int row_class(int h)
{
    if (h > 256)
        return std::min(9 + (h - 257) / 64, 36);
    int c = 0;
    for (int rows = 16; rows < h && c < 8; c++)
        rows = (c & 1) ? rows / 3 * 4 : rows / 2 * 3;
    return c;
}
static int class_rows(int c)
{
    if (c > 8)
        return std::min(256 + 64 * (c - 8), kPageSize);
    int rows = 16;
    for (int i = 0; i < c; i++)
        rows = (i & 1) ? rows / 3 * 4 : rows / 2 * 3;
    return rows;
}

// Shelves by height class: a picture goes on the shelf of its class (a shelf's pictures are near its height, so
// little of it is left over), into a place a picture let go left there if one is wide enough (the narrowest that
// is), else at the shelf's end; a full shelf's end is kept as a place, and a new shelf is opened on the first
// page with the rows for it. With no room left: a freed place of a taller class, then a new page, then nothing
// (the caller starts the atlas over).
bool SpriteRenderer::place(const Image &img, Slot &slot)
{
    if (!sane(img))
        return false;
    if (atlas_old())
        return place_old(img, slot);
    if (pages_.empty())
        new_page();
    const int cls = row_class(img.height), rows = class_rows(cls);
    const auto take_free = [&](int c) {
        std::vector<FreePlace> &list = free_[c];
        size_t best = list.size();
        for (size_t i = 0; i < list.size(); i++)
            if (list[i].w >= img.width && (list[i].freed == 0 || g_atlas_frame - list[i].freed >= kAtlasRest) &&
                (best == list.size() || list[i].w < list[best].w))
                best = i;
        if (best == list.size())
            return false;
        FreePlace f = list[best];
        list[best] = list.back();
        list.pop_back();
        int w = f.w;
        if (f.w - img.width - kPadding >= 8) {   // the rest stays a place (never drawn from as such: the same wait as `f`)
            list.push_back({ f.page, f.x + img.width + kPadding, f.y, f.w - img.width - kPadding, f.freed });
            w = img.width;
        }
        slot = { f.page, f.x, f.y, img.width * img.height, img.from_palette, w, c };
        reused_ += f.freed != 0;
        filled(img, slot);
        return true;
    };
    if (take_free(cls))
        return true;
    for (;;) {
        Shelf &shelf = open_[cls];
        if (shelf.page >= 0 && shelf.x + img.width <= kPageSize) {
            slot = { shelf.page, shelf.x, shelf.y, img.width * img.height, img.from_palette, img.width, cls };
            shelf.x += img.width + kPadding;
            filled(img, slot);
            return true;
        }
        // Before a new shelf: the end of an open one that is a little taller (to half as tall again). Each
        // class with a shelf of its own, the neighbourhood's map (15 MB of pictures, many of them tall and of
        // different heights) took three pages where the old packing had two (the test Vita, 2026-11-18).
        {
            bool shared = false;
            for (int c = cls + 1; c < kRowClasses && !shared && class_rows(c) <= rows + std::max(rows / 2, 64); c++)
                if (open_[c].page >= 0 && open_[c].x + img.width <= kPageSize) {
                    slot = { open_[c].page, open_[c].x, open_[c].y, img.width * img.height, img.from_palette, img.width, c };
                    open_[c].x += img.width + kPadding;
                    shared = true;
                }
            if (shared) {
                filled(img, slot);
                return true;
            }
        }
        if (shelf.page >= 0 && kPageSize - shelf.x >= 8)   // its end: a place for a narrower picture
            free_[cls].push_back({ shelf.page, shelf.x, shelf.y, kPageSize - shelf.x, 0 });
        shelf.page = -1;
        for (size_t i = 0; i < pages_.size() && shelf.page < 0; i++)
            if (pages_[i].shelf_y + rows <= kPageSize) {
                shelf = { int(i), 0, pages_[i].shelf_y };
                pages_[i].shelf_y += rows + kPadding;
            }
        if (shelf.page >= 0)
            continue;
        for (int c = cls + 1; c < kRowClasses; c++)   // no rows left on any page: a taller class's freed place
            if (take_free(c))
                return true;
        static const int most = TS_ENV("TS_ATLAS_PAGES") ? std::atoi(TS_ENV("TS_ATLAS_PAGES")) : kMaxPages;   // debug
        if (int(pages_.size()) >= most)
            return false;
        new_page();
    }
}

// TS_PREPARE_LAST_OFF=1 (the remote's "preplast 0"): every sprite's picture looked up, as before.
static bool g_prepare_last = TS_ENV("TS_PREPARE_LAST_OFF") == nullptr;
bool &SpriteRenderer::prepare_last() { return g_prepare_last; }

void SpriteRenderer::prepare(const DrawList *const *lists, size_t count, size_t first)
{
    gl_check("prepare");
    for (int attempt = 0; attempt < 2; attempt++) {
        bool full = false;
        for (size_t li = 0; li < count && !full; li++) {
        const DrawList &list = *lists[li];
        // The last sprite's picture found in the atlas (in this pass over the list: an atlas started over begins a
        // new pass): draws in a row mostly share one (a font's glyphs), and each was looked up again.
        const Image *known = nullptr;
        const bool skip_known = g_prepare_last && !check_;
        const size_t from = attempt == 0 && li == 0 ? std::min(first, list.cmds.size()) : 0;   // (after a reset: all)
        for (auto it = list.cmds.begin() + std::ptrdiff_t(from); it != list.cmds.end(); ++it) {
            const DrawCmd &c = *it;
            if (c.kind == DrawKind::Triangle)
                repeating(*c.image);
            if (c.kind == DrawKind::Mesh) {
                const Image *last = nullptr;
                for (const MeshTri &m : c.mesh->tris)
                    if (m.texture != last) {
                        repeating(*m.texture);
                        last = m.texture;
                    }
                continue;
            }
            if (c.kind != DrawKind::Sprite)
                continue;
            if (skip_known && c.image == known)
                continue;
            if (slots_.count(c.image)) {
                check(*c.image);
                known = c.image;
                continue;
            }
            // A picture whose size can't be right (nothing, past a page, or pixels that don't match
            // it): a draw pointing at a picture let go of, its memory since reused. Left out and
            // said in the log (the first few). The 2026-11-02 Vita crash: one asked for 752 MB of
            // depth rows (the "nearly full" trims every few seconds), and its garbage rows went
            // over the page's neighbours in write_page; the sprites went black, then malloc died.
            if (!sane(*c.image)) {
                if (insane_++ < 8)
                    std::printf("atlas: a picture with an impossible size skipped: %p %d x %d, %lu pixels, %lu depth\n",
                                static_cast<const void *>(c.image), c.image->width, c.image->height,
                                (unsigned long)c.image->rgba.size(), (unsigned long)c.image->depth.size());
                continue;
            }
            Slot s;
            if (!place(*c.image, s)) {
                full = true;
                break;
            }
            s.iw = c.image->width;
            s.ih = c.image->height;
            slots_[c.image] = s;
            remember(*c.image);
            known = c.image;
        }
        }
        if (!full)
            break;
        reset_atlas();   // full of sprites from earlier lists: start over with only these lists'
    }
    stats_.pages = int(pages_.size());
    stats_.atlas_images = int(slots_.size());
    if (TS_ENV("TS_ATLAS_VERIFY"))
        verify_atlas();
}

// Debug: every place of the new packing (a picture's, with its shelf's rows; a free one's) against every other
// on its page, once every two seconds: none may overlap or pass the page's edge. The log says how many were
// looked at and each overlap found (the first few).
void SpriteRenderer::verify_atlas()
{
    static unsigned last = 0, reports = 0, bad = 0;
    if (g_atlas_frame - last < 120)
        return;
    last = g_atlas_frame;
    struct Rect {
        int page, x, y, w, h;
        bool held;
    };
    std::vector<Rect> rects;
    for (const auto &s : slots_)
        if (s.second.rows >= 0)
            rects.push_back({ s.second.page, s.second.x, s.second.y, s.second.w, class_rows(s.second.rows), true });
    const size_t held = rects.size();
    for (int c = 0; c < kRowClasses; c++)
        for (const FreePlace &f : free_[c])
            rects.push_back({ f.page, f.x, f.y, f.w, class_rows(c), false });
    std::sort(rects.begin(), rects.end(), [](const Rect &a, const Rect &b) {
        return a.page != b.page ? a.page < b.page : a.y != b.y ? a.y < b.y : a.x < b.x;
    });
    unsigned found = 0;
    for (size_t i = 0; i < rects.size(); i++) {
        const Rect &a = rects[i];
        if (a.x < 0 || a.y < 0 || a.w <= 0 || a.x + a.w > kPageSize || a.y + a.h > kPageSize || size_t(a.page) >= pages_.size())
            if (found++ < 4)
                std::printf("atlas verify: a place outside its page: page %d (%d, %d) %d x %d\n", a.page, a.x, a.y, a.w, a.h);
        for (size_t j = i + 1; j < rects.size() && rects[j].page == a.page && rects[j].y < a.y + a.h; j++) {
            const Rect &b = rects[j];
            if (b.x < a.x + a.w && a.x < b.x + b.w && found++ < 4)
                std::printf("atlas verify: OVERLAP page %d: (%d, %d) %d x %d %s and (%d, %d) %d x %d %s\n", a.page, a.x, a.y, a.w, a.h,
                            a.held ? "held" : "free", b.x, b.y, b.w, b.h, b.held ? "held" : "free");
        }
    }
    bad += found;
    if (found || reports++ % 5 == 0)
        std::printf("atlas verify: %lu held, %lu free on %d pages: %u overlaps now, %u so far\n", (unsigned long)held,
                    (unsigned long)(rects.size() - held), int(pages_.size()), found, bad);
}

// The vertex data sent this frame and the most in a frame since last asked (the Vita's GPU library copies every
// client array into a pool of its own, 32 MB of the console's memory by default: how much of it we use), and
// the draws that were over the library's limit (below).
std::atomic<size_t> g_vertex_bytes_frame{ 0 }, g_vertex_bytes_peak{ 0 };
std::atomic<unsigned> g_draws_split{ 0 };

void vertex_frame_done()
{
    g_atlas_frame++;   // (place(): the freed places' rest)
    const size_t frame = g_vertex_bytes_frame.exchange(0);
    if (frame > g_vertex_bytes_peak.load())
        g_vertex_bytes_peak = frame;
}

// One draw of a client array, in pieces of at most 49152 vertices: vitaGL's glDrawArrays draws through an index
// list of its own that long (0xC000), and a longer draw reads past it (the 2026-11-18 research: garbage
// triangles). A piece ends on a whole triangle, so the picture is the same.
static void draw_triangles(const char *base, size_t n, size_t stride)
{
    constexpr size_t kMost = 49152;
    g_vertex_bytes_frame += n * stride;
    if (n > kMost && g_draws_split++ == 0)
        std::printf("draw: %lu vertices in one draw: sent in pieces of %lu\n", (unsigned long)n, (unsigned long)kMost);
    for (size_t from = 0; from < n; from += kMost) {
        const char *at = base + from * stride;
        gl::VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, GLsizei(stride), at);
        gl::VertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, GLsizei(stride), at + 12);
        gl::VertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, GLsizei(stride), at + 20);
        glDrawArrays(GL_TRIANGLES, 0, GLsizei(std::min(kMost, n - from)));
    }
}

void SpriteRenderer::flush(GLuint texture)
{
    if (verts_.empty())
        return;
    glBindTexture(GL_TEXTURE_2D, texture);
    draw_triangles(reinterpret_cast<const char *>(verts_.data()), verts_.size(), sizeof(Vertex));
    verts_.clear();
    stats_.batches++;
}

void SpriteRenderer::flush_range(const GpuVertex *v, size_t n, GLuint texture)
{
    if (n == 0)
        return;
    glBindTexture(GL_TEXTURE_2D, texture);
    draw_triangles(reinterpret_cast<const char *>(v), n, sizeof(Vertex));
    stats_.batches++;
}

void SpriteRenderer::blit(GLuint texture, int tex_w, int tex_h, int view_w, int view_h, int x, int y, bool blend)
{
    gl_check("blit");
    glViewport(0, 0, view_w, view_h);
    if (blend) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    } else {
        glDisable(GL_BLEND);
    }
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    gl::UseProgram(program_);
    gl::ActiveTexture(GL_TEXTURE0);
    gl::Uniform1i(sampler_, 0);
    const float sx = 2.0f / view_w, sy = -2.0f / view_h;
    gl::Uniform4f(xform_, sx, sy, -1, 1);
    gl::EnableVertexAttribArray(0);
    gl::EnableVertexAttribArray(1);
    gl::EnableVertexAttribArray(2);
    const float x0 = float(x), y0 = float(y), x1 = float(x + tex_w), y1 = float(y + tex_h);
    const uint32_t white = 0xffffffffu;
    // A framebuffer's first row is its bottom: the top of the picture is v = 1.
    const Vertex a{ x0, y0, 0, 0, 1, white }, b{ x1, y0, 0, 1, 1, white }, c{ x1, y1, 0, 1, 0, white },
        d{ x0, y1, 0, 0, 0, white };
    verts_.insert(verts_.end(), { a, b, c, a, c, d });
    flush(texture);
}

void SpriteRenderer::draw(const DrawList &list, int view_w, int view_h, float cam_x, float cam_y, float scale)
{
    gl_check("draw");
    stats_.sprites = stats_.culled = stats_.batches = 0;
    if (pages_.empty())
        new_page();
    glViewport(0, 0, view_w, view_h);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    // A Sim's parts are depth-tested among themselves (DepthMode::Own), so hair
    // stays behind a face whatever order the triangles come in. Nothing else
    // writes depth: the rest keeps the list's (painter's) order.
    bool depth_on = false;
    if (std::any_of(list.cmds.begin(), list.cmds.end(), [](const DrawCmd &c) { return c.depth == DepthMode::Own; })) {
        glDepthMask(GL_TRUE);
        glClear(GL_DEPTH_BUFFER_BIT);
        glDepthFunc(GL_LESS);
    }
    gl::UseProgram(program_);
    gl::ActiveTexture(GL_TEXTURE0);
    gl::Uniform1i(sampler_, 0);
    // List pixels to clip space: x' = (x - cam) * scale / view * 2 - 1, y flipped.
    const float sx = 2 * scale / view_w, sy = -2 * scale / view_h;
    gl::Uniform4f(xform_, sx, sy, -cam_x * sx - 1, -cam_y * sy + 1);
    gl::EnableVertexAttribArray(0);
    gl::EnableVertexAttribArray(1);
    gl::EnableVertexAttribArray(2);

    const float inv = 1.0f / kPageSize;
    const float left = cam_x, top = cam_y, right = cam_x + view_w / scale, bottom = cam_y + view_h / scale;
    GLuint bound = pages_[0].texture;
    auto use = [&](GLuint texture, bool depth = false) {
        if (texture != bound || depth != depth_on) {
            flush(bound);
            bound = texture;
        }
        if (depth != depth_on) {
            depth_on = depth;
            if (depth)
                glEnable(GL_DEPTH_TEST);
            else
                glDisable(GL_DEPTH_TEST);
        }
    };
    auto quad = [&](const Vertex &a, const Vertex &b, const Vertex &c, const Vertex &d) {
        verts_.insert(verts_.end(), { a, b, c, a, c, d });
    };
    // Draws in a row mostly share a picture (a font's glyphs, a Sim's triangles on one
    // texture): the last look-up kept saves searching again.
    const Image *last_sprite = nullptr, *last_repeat = nullptr;
    const Slot *sprite_slot = nullptr;
    GLuint repeat_texture = 0;
    int repeat_w = 1, repeat_h = 1;   // (the picture's size as kept with its texture)
    verts_.reserve(list.cmds.size() * 6);
    for (const DrawCmd &c : list.cmds) {
        if (c.kind == DrawKind::Mesh) {   // a Sim: as its triangles one by one, the depth test on
            if (c.composite_only)
                continue;
            if (c.mesh->x1 < left || c.mesh->x0 > right || c.mesh->y1 < top || c.mesh->y0 > bottom) {
                stats_.culled++;
                continue;
            }
            for (const MeshTri &m : c.mesh->tris) {
                if (m.texture != last_repeat) {
                    auto it = repeat_.find(m.texture);
                    repeat_texture = it == repeat_.end() ? 0 : it->second.texture;
                    if (repeat_texture)
                        repeat_w = it->second.w, repeat_h = it->second.h;
                    last_repeat = m.texture;
                }
                if (!repeat_texture)
                    continue;
                use(repeat_texture, true);
                const float iw = 1.0f / float(repeat_w), ih = 1.0f / float(repeat_h);
                for (int i = 0; i < 3; i++) {
                    const float zc = std::clamp(-m.dv[i] / kDepthRange, -1.0f, 1.0f);
                    verts_.push_back({ m.px[i], m.py[i], zc, m.u[i] * iw, m.v[i] * ih, m.tint[i] });
                }
                stats_.sprites++;
            }
            continue;
        }
        if (c.kind == DrawKind::Triangle) {
            const float l = std::min({ c.px[0], c.px[1], c.px[2] }), r = std::max({ c.px[0], c.px[1], c.px[2] });
            const float t = std::min({ c.py[0], c.py[1], c.py[2] }), b = std::max({ c.py[0], c.py[1], c.py[2] });
            if (r < left || l > right || b < top || t > bottom) {
                stats_.culled++;
                continue;
            }
            if (c.image != last_repeat) {
                auto it = repeat_.find(c.image);
                repeat_texture = it == repeat_.end() ? 0 : it->second.texture;
                if (repeat_texture)
                    repeat_w = it->second.w, repeat_h = it->second.h;
                last_repeat = c.image;
            }
            if (!repeat_texture)
                continue;
            const bool own = c.depth == DepthMode::Own;
            use(repeat_texture, own);
            for (int i = 0; i < 3; i++) {
                // Lot depth grows towards the viewer (about +-90 over the whole lot); clip z shrinks.
                const float z = own ? std::clamp(-c.dv[i] / kDepthRange, -1.0f, 1.0f) : 0.0f;
                verts_.push_back({ c.px[i], c.py[i], z, c.u[i] / repeat_w, c.v[i] / repeat_h, c.tint[i] });
            }
            stats_.sprites++;
            continue;
        }
        if (c.kind == DrawKind::Rect) {
            if (c.x + c.half_w < left || c.x > right || c.y + c.half_h < top || c.y > bottom) {
                stats_.culled++;
                continue;
            }
            use(pages_[0].texture);
            const float u = 2 * inv, v = 2 * inv;
            const float x0 = float(c.x), x1 = float(c.x + c.half_w), y0 = float(c.y), y1 = float(c.y + c.half_h);
            quad({ x0, y0, 0, u, v, c.color }, { x1, y0, 0, u, v, c.color }, { x1, y1, 0, u, v, c.color },
                 { x0, y1, 0, u, v, c.color });
            stats_.sprites++;
            continue;
        }
        if (c.kind == DrawKind::Diamond) {
            if (c.x + c.half_w < left || c.x - c.half_w > right || c.y + c.half_h < top || c.y - c.half_h > bottom) {
                stats_.culled++;
                continue;
            }
            use(pages_[0].texture);
            const float u = 2 * inv, v = 2 * inv;
            const float x0 = float(c.x - c.half_w), x1 = float(c.x), x2 = float(c.x + c.half_w);
            const float y0 = float(c.y - c.half_h), y1 = float(c.y), y2 = float(c.y + c.half_h);
            quad({ x1, y0, 0, u, v, c.color }, { x2, y1, 0, u, v, c.color }, { x1, y2, 0, u, v, c.color },
                 { x0, y1, 0, u, v, c.color });
            stats_.sprites++;
            continue;
        }
        if (c.image != last_sprite) {
            auto it = slots_.find(c.image);
            sprite_slot = it == slots_.end() ? nullptr : &it->second;
            last_sprite = c.image;
        }
        if (!sprite_slot)
            continue;
        const Slot &s = *sprite_slot;
        const int sw = std::min(c.src_w, s.iw - c.src_x), sh = std::min(c.src_h, s.ih - c.src_y);
        if (sw <= 0 || sh <= 0)
            continue;
        // Where the part lands: mirroring moves it to the other side of the whole image.
        const int dx = c.x + (c.flip_h ? s.iw - c.src_x - sw : c.src_x);
        const int dy = c.y + (c.flip_v ? s.ih - c.src_y - sh : c.src_y);
        if (dx + sw < left || dx > right || dy + sh < top || dy > bottom) {
            stats_.culled++;
            continue;
        }
        use(pages_[size_t(s.page)].texture);
        float u0 = (s.x + c.src_x) * inv, u1 = (s.x + c.src_x + sw) * inv;
        float v0 = (s.y + c.src_y) * inv, v1 = (s.y + c.src_y + sh) * inv;
        if (c.flip_h)
            std::swap(u0, u1);
        if (c.flip_v)
            std::swap(v0, v1);
        const float x0 = float(dx), x1 = float(dx + sw), y0 = float(dy), y1 = float(dy + sh);
        const uint32_t tint = c.color ? c.color : 0xffffffffu;
        quad({ x0, y0, 0, u0, v0, tint }, { x1, y0, 0, u1, v0, tint }, { x1, y1, 0, u1, v1, tint }, { x0, y1, 0, u0, v1, tint });
        stats_.sprites++;
    }
    flush(bound);
    if (depth_on)
        glDisable(GL_DEPTH_TEST);
}

void SpriteRenderer::depth_quad(const DrawCmd &c, const Slot &s)
{
    const int sw = std::min(c.src_w, s.iw - c.src_x), sh = std::min(c.src_h, s.ih - c.src_y);
    if (sw <= 0 || sh <= 0)
        return;
    const int dx = c.x + (c.flip_h ? s.iw - c.src_x - sw : c.src_x);
    const int dy = c.y + (c.flip_v ? s.ih - c.src_y - sh : c.src_y);
    const float inv = 1.0f / kPageSize;
    float u0 = (s.x + c.src_x) * inv, u1 = (s.x + c.src_x + sw) * inv;
    float v0 = (s.y + c.src_y) * inv, v1 = (s.y + c.src_y + sh) * inv;
    if (c.flip_h)
        std::swap(u0, u1);
    if (c.flip_v)
        std::swap(v0, v1);
    const float x0 = float(dx), x1 = float(dx + sw), y0 = float(dy), y1 = float(dy + sh);
    // Clip-space depth at a corner: a wall's plane there, or the sprite's base (its z-buffer's 255).
    auto z = [&](float x, float y) {
        const float d = c.depth == DepthMode::Plane ? c.da * x + c.db * y + c.dc : c.dc;
        return std::clamp(-d / kDepthRange, -1.0f, 1.0f);
    };
    const uint32_t tint = c.color ? c.color : 0xffffffffu;
    const Vertex a{ x0, y0, z(x0, y0), u0, v0, tint }, b{ x1, y0, z(x1, y0), u1, v0, tint },
        cc{ x1, y1, z(x1, y1), u1, v1, tint }, d{ x0, y1, z(x0, y1), u0, v1, tint };
    verts_.insert(verts_.end(), { a, b, cc, a, cc, d });
}

void SpriteRenderer::flush_depth(const Page &page)
{
    if (verts_.empty())
        return;
    gl::ActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, page.depth);
    gl::ActiveTexture(GL_TEXTURE0);
    flush(page.texture);
}

bool g_depth_tiny = false;
bool &SpriteRenderer::depth_tiny() { return g_depth_tiny; }
bool g_depth_no_nearer = false;
bool &SpriteRenderer::depth_no_nearer() { return g_depth_no_nearer; }
bool g_depth_grid_all = TS_ENV("TS_GRID_ALL") != nullptr;
bool &SpriteRenderer::depth_grid_all() { return g_depth_grid_all; }
bool g_depth_prefilter = TS_ENV("TS_PREFILTER_OFF") == nullptr;
bool &SpriteRenderer::depth_prefilter() { return g_depth_prefilter; }
int g_depth_prefilter_max = TS_ENV("TS_PREFILTER_MAX") ? std::atoi(TS_ENV("TS_PREFILTER_MAX")) : 2;
int &SpriteRenderer::depth_prefilter_max() { return g_depth_prefilter_max; }

std::string SpriteRenderer::gl_bench(int view_w, int view_h)
{
    if (!depth_program_ || pages_.empty())
        return "error: no depth program or no pages yet";
    using C = ts::FastClock;
    auto ms = [](C::time_point t) { return std::chrono::duration<double, std::milli>(C::now() - t).count(); };
    constexpr int kRounds = 300;
    const float sx = 2.0f / float(view_w), sy = -2.0f / float(view_h);
    glViewport(0, 0, view_w, view_h);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, 64, 64);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_ALWAYS);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);   // (depth only: nothing shows)
    auto plain = [&] {
        gl::UseProgram(program_);
        gl::Uniform1i(sampler_, 0);
        gl::Uniform4f(xform_, sx, sy, -1, 1);
    };
    auto depth = [&] {
        gl::UseProgram(depth_program_);
        gl::Uniform1i(depth_tex_, 0);
        gl::Uniform1i(depth_ztex_, 1);
        gl::Uniform4f(depth_xform_, sx, sy, -1, 1);
        gl::Uniform4f(depth_params_, 1, 1, 0, 0);
    };
    auto two_triangles = [&] {
        const float z = 0.5f, u = 0.01f;
        verts_.insert(verts_.end(), { { 1, 1, z, u, u, 0xffffffffu }, { 30, 1, z, u, u, 0xffffffffu }, { 30, 30, z, u, u, 0xffffffffu },
                                      { 1, 1, z, u, u, 0xffffffffu }, { 30, 30, z, u, u, 0xffffffffu }, { 1, 30, z, u, u, 0xffffffffu } });
    };
    char line[200];
    std::string out;
    // 1. Small draws, one program.
    plain();
    auto t = C::now();
    for (int i = 0; i < kRounds; i++) {
        two_triangles();
        flush(pages_[0].texture);
    }
    const double draws_ms = ms(t);
    glFinish();
    const double draws_done_ms = ms(t);
    std::snprintf(line, sizeof line, "glbench: %d small draws (one program): %.1f us each, %.1f with the GPU done\n", kRounds,
                  1000 * draws_ms / kRounds, 1000 * draws_done_ms / kRounds);
    out += line;
    // 2. The same with a program switch before each draw (the two programs by turns).
    t = C::now();
    for (int i = 0; i < kRounds; i++) {
        if (i & 1) {
            depth();
            two_triangles();
            flush_depth(pages_[0]);
        } else {
            plain();
            two_triangles();
            flush(pages_[0].texture);
        }
    }
    const double switch_ms = ms(t);
    glFinish();
    std::snprintf(line, sizeof line, "glbench: %d draws with a program switch each: %.1f us each (so a switch ~%.1f us)\n", kRounds,
                  1000 * switch_ms / kRounds, 1000 * (switch_ms - draws_ms) / kRounds);
    out += line;
    // 3. Scissored depth clears.
    plain();
    glClearDepth(0.0);
    t = C::now();
    for (int i = 0; i < kRounds; i++)
        glClear(GL_DEPTH_BUFFER_BIT);
    const double clear_ms = ms(t);
    glFinish();
    const double clear_done_ms = ms(t);
    glClearDepth(1.0);
    std::snprintf(line, sizeof line, "glbench: %d scissored depth clears (64x64): %.1f us each, %.1f with the GPU done\n", kRounds,
                  1000 * clear_ms / kRounds, 1000 * clear_done_ms / kRounds);
    out += line;
    // 4. A group's state changes (colour mask, depth mask and function, scissor) round a draw.
    t = C::now();
    for (int i = 0; i < kRounds; i++) {
        glScissor(i & 7, 0, 64, 64);
        glDepthMask(GL_TRUE);
        glDepthFunc(GL_ALWAYS);
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        two_triangles();
        flush(pages_[0].texture);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDepthMask(GL_FALSE);
        glDepthFunc(GL_LEQUAL);
        two_triangles();
        flush(pages_[0].texture);
    }
    const double state_ms = ms(t);
    glFinish();
    std::snprintf(line, sizeof line, "glbench: %d rounds of a group's state changes with two draws: %.1f us each (so the changes ~%.1f us)\n",
                  kRounds, 1000 * state_ms / kRounds, 1000 * (state_ms - 2 * draws_ms) / kRounds);
    out += line;
    // 5. A Sim-sized draw (1200 vertices) from a client array, as the depth pass draws a mesh.
    plain();
    std::vector<Vertex> big;
    for (int i = 0; i < 200; i++)
        two_triangles();
    big = verts_;
    verts_.clear();
    t = C::now();
    for (int i = 0; i < kRounds; i++)
        flush_range(big.data(), big.size(), pages_[0].texture);
    const double big_ms = ms(t);
    glFinish();
    const double big_done_ms = ms(t);
    std::snprintf(line, sizeof line, "glbench: %d draws of %lu vertices from a client array: %.1f us each, %.1f with the GPU done\n", kRounds,
                  (unsigned long)big.size(), 1000 * big_ms / kRounds, 1000 * big_done_ms / kRounds);
    out += line;
    // 6. The same from a buffer object: uploaded once, then drawn; and uploaded each time.
    GLuint vbo = 0;
    gl::GenBuffers(1, &vbo);
    gl::BindBuffer(GL_ARRAY_BUFFER, vbo);
    gl::BufferData(GL_ARRAY_BUFFER, GLsizeiptr(big.size() * sizeof(Vertex)), big.data(), GL_STATIC_DRAW);
    auto draw_vbo = [&] {
        glBindTexture(GL_TEXTURE_2D, pages_[0].texture);
        gl::VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<const void *>(0));
        gl::VertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<const void *>(12));
        gl::VertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex), reinterpret_cast<const void *>(20));
        glDrawArrays(GL_TRIANGLES, 0, GLsizei(big.size()));
    };
    t = C::now();
    for (int i = 0; i < kRounds; i++)
        draw_vbo();
    const double vbo_ms = ms(t);
    glFinish();
    const double vbo_done_ms = ms(t);
    t = C::now();
    for (int i = 0; i < kRounds; i++) {
        gl::BufferData(GL_ARRAY_BUFFER, GLsizeiptr(big.size() * sizeof(Vertex)), big.data(), GL_STREAM_DRAW);
        draw_vbo();
    }
    const double vbo_up_ms = ms(t);
    glFinish();
    const double vbo_up_done_ms = ms(t);
    gl::BindBuffer(GL_ARRAY_BUFFER, 0);
    gl::DeleteBuffers(1, &vbo);
    std::snprintf(line, sizeof line, "glbench: the same from a buffer object: %.1f us each (%.1f with the GPU done); uploaded each time: %.1f us (%.1f)\n",
                  1000 * vbo_ms / kRounds, 1000 * vbo_done_ms / kRounds, 1000 * vbo_up_ms / kRounds, 1000 * vbo_up_done_ms / kRounds);
    out += line;
    // 7. A scissored depth clear between draws (as the pass has them), and the same "clear" as a
    //    quad drawn at the nearest depth instead (no clear call at all).
    plain();
    glClearDepth(0.0);
    t = C::now();
    for (int i = 0; i < kRounds; i++) {
        glScissor(i & 7, 0, 64, 64);
        glClear(GL_DEPTH_BUFFER_BIT);
        two_triangles();
        flush(pages_[0].texture);
    }
    const double clear_draw_ms = ms(t);
    glFinish();
    const double clear_draw_done_ms = ms(t);
    glClearDepth(1.0);
    t = C::now();
    for (int i = 0; i < kRounds; i++) {
        glScissor(i & 7, 0, 64, 64);
        nearest_quad(float(i & 7), 0, 64, 64);
        two_triangles();
        flush(pages_[0].texture);
    }
    const double quad_draw_ms = ms(t);
    glFinish();
    const double quad_draw_done_ms = ms(t);
    std::snprintf(line, sizeof line, "glbench: %d scissored clears each followed by a draw: %.1f us a pair (%.1f with the GPU done); "
                  "a nearest quad instead of the clear: %.1f (%.1f)\n",
                  kRounds, 1000 * clear_draw_ms / kRounds, 1000 * clear_draw_done_ms / kRounds, 1000 * quad_draw_ms / kRounds,
                  1000 * quad_draw_done_ms / kRounds);
    out += line;
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LESS);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_SCISSOR_TEST);
    std::printf("%s", out.c_str());
    return out;
}

// A quad over (x, y, w, h) (window pixels, the plain program and its transform set) at the
// nearest clip depth, through the colour mask off and GL_ALWAYS: what glClearDepth(0.0) +
// glClear within the scissor does, as a draw (a clear between draws may split the GPU's scene).
void SpriteRenderer::nearest_quad(float x, float y, float w, float h)
{
    const float inv = 1.0f / kPageSize, u = 2 * inv, v = 2 * inv;   // (the first page's white texels)
    const float z = -1.0f;
    const Vertex a{ x, y, z, u, v, 0xffffffffu }, b{ x + w, y, z, u, v, 0xffffffffu }, c{ x + w, y + h, z, u, v, 0xffffffffu },
        d{ x, y + h, z, u, v, 0xffffffffu };
    verts_.insert(verts_.end(), { a, b, c, a, c, d });
    flush(pages_[0].texture);
}
bool g_depth_quad_clear = TS_ENV("TS_DEPTH_QCLEAR") != nullptr;   // (from the start: shots on the PC)
bool &SpriteRenderer::depth_quad_clear() { return g_depth_quad_clear; }

bool SpriteRenderer::composite_depth(const DrawList &list, const std::vector<DrawBounds> &bounds,
                                     const std::vector<DepthGroup> &groups, const std::vector<DrawBounds> &clips, int view_w,
                                     int view_h, float cam_x, float cam_y, const std::vector<uint8_t> *clip_hits)
{
    if (!depth_program_ || pages_.empty() || bounds.size() != list.cmds.size())
        return false;
    // The software renderer's slack: a draw as near as the group (what it sits in) stays behind it.
    constexpr float kSlack = 0.01f / kDepthRange;
    using SClock = ts::FastClock;
    auto since = [](SClock::time_point t) { return std::chrono::duration<double, std::milli>(SClock::now() - t).count(); };
    CompositeStats &cs = composite_stats_;
    cs.calls++;
    const int batches_before = stats_.batches;
    const float zscale = 255.0f * kSpriteDepthScale / kDepthRange;
    const float sx = 2.0f / view_w, sy = -2.0f / view_h;
    glViewport(0, 0, view_w, view_h);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_CULL_FACE);
    glEnable(GL_SCISSOR_TEST);
    gl::EnableVertexAttribArray(0);
    gl::EnableVertexAttribArray(1);
    gl::EnableVertexAttribArray(2);
    std::vector<char> &in_group = in_group_;
    in_group.assign(list.cmds.size(), 0);
    auto slot_of = [&](const DrawCmd &c) -> const Slot * {
        if (c.kind != DrawKind::Sprite || !c.image)
            return nullptr;
        auto it = slots_.find(c.image);
        return it == slots_.end() || size_t(it->second.page) >= pages_.size() ? nullptr : &it->second;
    };
    // A Sim's triangles with their own depth (as draw() has them), through the plain program.
    // Its depth alone (`colour` false): back to front (with GL_ALWAYS the last, the nearest,
    // stays), the texture no matter, so one draw. Its colour, against that depth: each triangle
    // shows only where it is the nearest, in any order, so one draw a texture (a Sim's switch
    // every few triangles: hundreds of draws a frame on the Vita, the 2026-10-27 log).
    std::vector<const Image *> mesh_textures;
    auto mesh = [&](const DrawCmd &c, bool colour) {
        cs.programs++;
        gl::UseProgram(program_);
        gl::Uniform1i(sampler_, 0);
        gl::Uniform4f(xform_, sx, sy, -cam_x * sx - 1, -cam_y * sy + 1);
        // (A texture's picture's size as kept with the texture; the last one looked up kept: a Sim's
        // triangles come in runs of one texture. Only for triangles whose texture is in: texture_of.)
        const Image *size_of = nullptr;
        float size_iw = 1, size_ih = 1;
        auto size = [&](const Image *img) {
            if (img != size_of) {
                size_of = img;
                auto it = repeat_.find(img);
                size_iw = it == repeat_.end() ? 1.0f : 1.0f / float(it->second.w);
                size_ih = it == repeat_.end() ? 1.0f : 1.0f / float(it->second.h);
            }
        };
        auto push = [&](const MeshTri &m) {
            size(m.texture);
            const float iw = size_iw, ih = size_ih;
            for (int i = 0; i < 3; i++) {
                const float zc = std::clamp(-m.dv[i] / kDepthRange, -1.0f, 1.0f);
                verts_.push_back({ m.px[i], m.py[i], zc, m.u[i] * iw, m.v[i] * ih, m.tint[i] });
            }
        };
        auto texture_of = [&](const Image *img) -> GLuint {
            auto it = repeat_.find(img);
            return it == repeat_.end() ? 0 : it->second.texture;
        };
        // Its vertices as kept from this pose (DrawMesh::gpu), made here the first time a pose is
        // drawn, when every texture is in: then each pass is a draw a texture, nothing a triangle.
        const DrawMesh &dm = *c.mesh;
        DrawMesh::Gpu &kept = dm.gpu;
        if (dm.pose_stamp != 0 && kept.built_for != dm.pose_stamp) {
            kept.depth.clear();
            kept.colour.clear();
            kept.buckets.clear();
            bool complete = true;
            for (const MeshTri &m : dm.tris)
                if (!texture_of(m.texture)) {
                    complete = false;
                    break;
                }
            if (complete) {
                const std::vector<MeshTri> &tris = dm.tris;
                kept.depth.reserve(tris.size() * 3);
                kept.colour.reserve(tris.size() * 3);
                auto vertex = [&](const MeshTri &m, int i) {
                    size(m.texture);
                    const float iw = size_iw, ih = size_ih;
                    const float zc = std::clamp(-m.dv[i] / kDepthRange, -1.0f, 1.0f);
                    return GpuVertex{ m.px[i], m.py[i], zc, m.u[i] * iw, m.v[i] * ih, m.tint[i] };
                };
                for (const MeshTri &m : tris)
                    for (int i = 0; i < 3; i++)
                        kept.depth.push_back(vertex(m, i));
                // By texture, in the order the textures first come, each one's triangles in order
                // (as the buckets below have them).
                for (uint32_t i = 0; i < uint32_t(tris.size()); i++) {
                    size_t b = 0;
                    while (b < kept.buckets.size() && kept.buckets[b].first != tris[i].texture)
                        b++;
                    if (b == kept.buckets.size())
                        kept.buckets.push_back({ tris[i].texture, 0 });
                    kept.buckets[b].second += 3;
                }
                std::vector<uint32_t> at(kept.buckets.size(), 0);
                for (size_t b = 1; b < kept.buckets.size(); b++)
                    at[b] = at[b - 1] + kept.buckets[b - 1].second;
                kept.colour.resize(tris.size() * 3);
                for (uint32_t i = 0; i < uint32_t(tris.size()); i++) {
                    size_t b = 0;
                    while (kept.buckets[b].first != tris[i].texture)
                        b++;
                    for (int k = 0; k < 3; k++)
                        kept.colour[at[b]++] = vertex(tris[i], k);
                }
                kept.built_for = dm.pose_stamp;
            }
        }
        if (dm.pose_stamp != 0 && kept.built_for == dm.pose_stamp) {
            if (!colour) {   // (one draw, the first texture: what it samples doesn't matter here)
                GLuint any = 0;
                for (const auto &[img, count] : kept.buckets)
                    if ((any = texture_of(img)) != 0)
                        break;
                if (any)
                    flush_range(kept.depth.data(), kept.depth.size(), any);
                return;
            }
            size_t from = 0;
            for (const auto &[img, count] : kept.buckets) {
                if (const GLuint t = texture_of(img))
                    flush_range(kept.colour.data() + from, count, t);
                from += count;
            }
            return;
        }
        if (!colour) {
            GLuint any = 0;
            for (const MeshTri &m : c.mesh->tris)
                if (const GLuint t = texture_of(m.texture)) {
                    any = any ? any : t;
                    push(m);
                }
            flush(any);
            return;
        }
        // One pass putting each triangle in its texture's bucket, then a draw a bucket (it went over
        // every triangle once for each texture: the Sims' depth pass, 2.7 ms a frame at Magic Town).
        mesh_textures.clear();
        const std::vector<MeshTri> &tris = c.mesh->tris;
        for (uint32_t i = 0; i < uint32_t(tris.size()); i++) {
            size_t b = 0;
            while (b < mesh_textures.size() && mesh_textures[b] != tris[i].texture)
                b++;
            if (b == mesh_textures.size()) {
                mesh_textures.push_back(tris[i].texture);
                if (mesh_buckets_.size() <= b)
                    mesh_buckets_.emplace_back();
                mesh_buckets_[b].clear();
            }
            mesh_buckets_[b].push_back(i);
        }
        for (size_t b = 0; b < mesh_textures.size(); b++) {
            const GLuint t = texture_of(mesh_textures[b]);
            if (!t)
                continue;
            for (const uint32_t i : mesh_buckets_[b])
                push(tris[i]);
            flush(t);
        }
    };
    // Sprites (a group's, or those nearer than it) through the depth program: their z-buffers
    // (or a wall's plane) give each pixel's depth, pushed back by `bias`; with `opaque_only`
    // the see-through pixels are left out.
    // Triangles with a depth at each corner (the roof) at that depth, `bias` further back.
    auto corner_triangles = [&](const std::vector<uint32_t> &which, float bias) {
        if (which.empty())   // (the program was switched for nothing, twice a group: most groups have no triangles)
            return;
        cs.programs++;
        gl::UseProgram(program_);
        gl::Uniform1i(sampler_, 0);
        gl::Uniform4f(xform_, sx, sy, -cam_x * sx - 1, -cam_y * sy + 1);
        const Image *last = nullptr;
        GLuint texture = 0;
        int tw = 1, th = 1;
        for (const uint32_t i : which) {
            const DrawCmd &c = list.cmds[i];
            if (c.kind != DrawKind::Triangle || c.depth != DepthMode::Corners || !c.image)
                continue;
            if (c.image != last) {
                if (texture && !verts_.empty())
                    flush(texture);
                last = c.image;
                auto it = repeat_.find(c.image);
                texture = it == repeat_.end() ? 0 : it->second.texture;
                if (texture)
                    tw = it->second.w, th = it->second.h;
            }
            if (!texture)
                continue;
            for (int k = 0; k < 3; k++) {
                const float z = std::clamp(-c.dv[k] / kDepthRange + bias, -1.0f, 1.0f);
                verts_.push_back({ c.px[k], c.py[k], z, c.u[k] / tw, c.v[k] / th, c.tint[k] });
            }
        }
        if (texture && !verts_.empty())
            flush(texture);
    };
    auto sprites = [&](const std::vector<uint32_t> &which, float bias, bool opaque_only) {
        if (which.empty())
            return;
        cs.programs++;
        gl::UseProgram(depth_program_);
        gl::Uniform1i(depth_tex_, 0);
        gl::Uniform1i(depth_ztex_, 1);
        gl::Uniform4f(depth_xform_, sx, sy, -cam_x * sx - 1, -cam_y * sy + 1);
        int page = -1;
        float use = -1;
        for (const uint32_t i : which) {
            const DrawCmd &c = list.cmds[i];
            const Slot *s = slot_of(c);
            if (!s)
                continue;
            const float want = c.depth == DepthMode::Sprite ? 1.0f : 0.0f;   // a wall: its plane only
            if (s->page != page || want != use) {
                if (page >= 0)
                    flush_depth(pages_[size_t(page)]);
                page = s->page;
                use = want;
                gl::Uniform4f(depth_params_, zscale, use, bias, opaque_only ? 1.0f : 0.0f);
            }
            depth_quad(c, *s);
        }
        if (page >= 0)
            flush_depth(pages_[size_t(page)]);
    };
    // What may be drawn over a group (step 3): the sprites and walls in the clips, in a coarse
    // grid of their boxes so each group looks only at those round it (there may be many
    // groups: the furniture against walls). Made once for all the clips.
    const auto t_grid = SClock::now();
    DrawBounds all{ 1e9f, 1e9f, -1e9f, -1e9f };
    for (const DrawBounds &clip : clips)
        all = { std::min(all.x0, clip.x0), std::min(all.y0, clip.y0), std::max(all.x1, clip.x1), std::max(all.y1, clip.y1) };
    constexpr float kCell = 128;
    // A flat grid of cells over `all` (the clips' bounds), its vectors reused.
    const int gx0 = int(std::floor(all.x0 / kCell)), gy0 = int(std::floor(all.y0 / kCell));
    const int gw = std::max(1, int(std::floor(all.x1 / kCell)) - gx0 + 1), gh = std::max(1, int(std::floor(all.y1 / kCell)) - gy0 + 1);
    if (grid_cells_.size() < size_t(gw) * size_t(gh))
        grid_cells_.resize(size_t(gw) * size_t(gh));
    for (size_t k = 0; k < size_t(gw) * size_t(gh); k++)
        grid_cells_[k].clear();
    auto cell_at = [&](int cx, int cy) -> std::vector<uint32_t> * {
        cx -= gx0, cy -= gy0;
        return cx >= 0 && cy >= 0 && cx < gw && cy < gh ? &grid_cells_[size_t(cy) * size_t(gw) + size_t(cx)] : nullptr;
    };
    // Only the cells some group's step 3 looks in (its box within each clip, the same cells as there)
    // are filled. The heads' pass has the whole screen as its clip, and every draw of the frame went into
    // the grid for a few plumbobs: 2-3 ms a frame at the diner's far zoom (~5,500 draws, 26 plumbobs; the
    // Vita, 2026-11-17). A draw still goes into every wanted cell it touches, so step 3 finds the same.
    // TS_GRID_ALL=1: every cell filled, as before.
    const bool grid_all = g_depth_grid_all;
    grid_wanted_.assign(size_t(gw) * size_t(gh), grid_all ? uint8_t(1) : uint8_t(0));
    if (!grid_all)
        for (const DrawBounds &clip : clips)
            for (const DepthGroup &g : groups) {
                const float x0 = std::max(g.box.x0, clip.x0), y0 = std::max(g.box.y0, clip.y0);
                const float x1 = std::min(g.box.x1, clip.x1), y1 = std::min(g.box.y1, clip.y1);
                const int cy0 = std::max(gy0, int(std::floor(y0 / kCell))), cy1 = std::min(gy0 + gh - 1, int(std::floor(y1 / kCell)));
                const int cx0 = std::max(gx0, int(std::floor(x0 / kCell))), cx1 = std::min(gx0 + gw - 1, int(std::floor(x1 / kCell)));
                for (int cy = cy0; cy <= cy1; cy++)
                    for (int cx = cx0; cx <= cx1; cx++)
                        grid_wanted_[size_t(cy - gy0) * size_t(gw) + size_t(cx - gx0)] = 1;
            }
    // A first test on the bounds alone, when few boxes are to be met: each group's box within each clip, where
    // step 3 runs, by the same tests as there. A draw that meets none of them is one step 3 never takes, and
    // is passed over without the rest. On the Vita four draws at a time (NEON: comparisons only, the same
    // answers but for denormal coordinates, which a screen's never are): each of this loop's float comparisons
    // is a stall there (the result handed over to the integer side), and the heads' pass, the whole screen
    // its clip and one plumbob its group, went over ~5,500 draws so: 3.4 ms a frame at the diner's far zoom
    // (2026-11-17). Not with more than 16 boxes (the cells' test, below, is then as cheap), nor with a NaN one.
    // TS_PREFILTER_OFF=1 (the remote's "prefilter 0"): as before.
    std::vector<DrawBounds> &pre = pre_boxes_;
    std::vector<uint8_t> &pass = pre_pass_;
    pre.clear();
    bool pre_ok = g_depth_prefilter && !grid_all;
    for (size_t c = 0; pre_ok && c < clips.size(); c++)
        for (const DepthGroup &g : groups) {
            const DrawBounds &clip = clips[c];
            const float x0 = std::max(g.box.x0, clip.x0), y0 = std::max(g.box.y0, clip.y0);
            const float x1 = std::min(g.box.x1, clip.x1), y1 = std::min(g.box.y1, clip.y1);
            if (!(x0 == x0 && x1 == x1 && y0 == y0 && y1 == y1)) {
                pre_ok = false;
                break;
            }
            const int ix0 = std::max(0, int(std::floor(x0 - cam_x))), iy0 = std::max(0, int(std::floor(y0 - cam_y)));
            const int ix1 = std::min(view_w, int(std::ceil(x1 - cam_x))), iy1 = std::min(view_h, int(std::ceil(y1 - cam_y)));
            if (ix1 <= ix0 || iy1 <= iy0)
                continue;   // (step 3 doesn't run there)
            pre.push_back({ x0, y0, x1, y1 });
        }
    // Only for a box or two: the test goes over every draw against every box, while the loop below turns most
    // away on its first comparisons where the clips are small (the lot's areas). With up to 16 the lot's pass
    // spent ~1.2 ms a frame on it at the diner; the heads' pass (the whole screen, one plumbob) is where it pays.
    if (pre.size() > size_t(g_depth_prefilter_max))
        pre_ok = false;
    if (pre_ok) {
        pass.resize(list.cmds.size());
        meets_any(bounds.data(), list.cmds.size(), pre.data(), pre.size(), pass.data());
    }
    cs.grid_setup_ms += since(t_grid);
    const auto t_grid_loop = SClock::now();
    // The draws in: each tested on its bounds first (the clips, then whether it touches a wanted cell)
    // and read only if it may go in. The cells by an exact floor of our own: std::floor is a library call on
    // the Vita (no instruction for it), four a draw for every draw on the screen in the heads' pass. (A
    // finer map of the wanted places, tried first, cost more than it saved: 2026-11-17.)
    auto cell_of = [](float v) {   // int(std::floor(v / kCell)), for v within +-1e9 (the cells are clamped after)
        const float t = std::clamp(v, -1e9f, 1e9f) * (1.0f / 128.0f);   // (kCell's 128)
        const int i = int(t);
        return float(i) > t ? i - 1 : i;
    };
    // The caller's answer to the clips' test, where it gives one (the redraw's filter, the same test on the same
    // areas): read, not worked out again for every draw (~1.2 ms a frame at the diner, 2026-11-17).
    const uint8_t *hits = clip_hits && clip_hits->size() == list.cmds.size() ? clip_hits->data() : nullptr;
    for (uint32_t i = 0; i < list.cmds.size(); i++) {
        if (pre_ok && !pass[i])
            continue;
        if (hits && !hits[i])
            continue;
        const DrawBounds &b = bounds[i];
        if (b.x1 <= all.x0 || b.x0 >= all.x1 || b.y1 <= all.y0 || b.y0 >= all.y1)
            continue;
        bool in = hits != nullptr;
        for (size_t c = 0; !in && c < clips.size(); c++) {
            const DrawBounds &clip = clips[c];
            in = b.x1 > clip.x0 && b.x0 < clip.x1 && b.y1 > clip.y0 && b.y0 < clip.y1;
        }
        if (!in)
            continue;
        // Within the grid only: a bound gone wrong (a freed picture's size, a NaN) walked billions
        // of cells outside it, the main thread stuck for good (the Vita, 2026-11-05 soak). Noted once.
        const int cy0 = std::max(gy0, cell_of(b.y0)), cy1 = std::min(gy0 + gh - 1, cell_of(b.y1));
        const int cx0 = std::max(gx0, cell_of(b.x0)), cx1 = std::min(gx0 + gw - 1, cell_of(b.x1));
        bool wanted = false;
        for (int cy = cy0; cy <= cy1 && !wanted; cy++)
            for (int cx = cx0; cx <= cx1 && !wanted; cx++)
                wanted = grid_wanted_[size_t(cy - gy0) * size_t(gw) + size_t(cx - gx0)] != 0;
        const bool absurd = !(b.x1 - b.x0 < 1e5f) || !(b.y1 - b.y0 < 1e5f);
        if (!wanted && !absurd)
            continue;
        const DrawCmd &c = list.cmds[i];
        const bool corner_tri = c.kind == DrawKind::Triangle && c.depth == DepthMode::Corners && c.image;
        if (!corner_tri && (c.kind != DrawKind::Sprite || (c.depth != DepthMode::Sprite && c.depth != DepthMode::Plane)))
            continue;
        static bool noted = false;
        if (!noted && (!(b.x1 - b.x0 < 1e5f) || !(b.y1 - b.y0 < 1e5f))) {
            noted = true;
            std::printf("depth pass: a draw with an absurd bound: kind %d depth %d image %p (%dx%d) at %.0f,%.0f - %.0f,%.0f\n",
                        int(c.kind), int(c.depth), (const void *)c.image, c.image ? c.image->width : 0,
                        c.image ? c.image->height : 0, double(b.x0), double(b.y0), double(b.x1), double(b.y1));
        }
        for (int cy = cy0; cy <= cy1; cy++)
            for (int cx = cx0; cx <= cx1; cx++)
                if (grid_wanted_[size_t(cy - gy0) * size_t(gw) + size_t(cx - gx0)])
                    grid_cells_[size_t(cy - gy0) * size_t(gw) + size_t(cx - gx0)].push_back(i);
    }
    cs.grid_loop_ms += since(t_grid_loop);
    std::vector<uint32_t> &seen = seen_;
    seen.assign(list.cmds.size(), 0);
    cs.grid_ms += since(t_grid);
    uint32_t stamp = 0;
    for (const DrawBounds &clip : clips)
    for (const DepthGroup &g : groups) {
        const float x0 = std::max(g.box.x0, clip.x0), y0 = std::max(g.box.y0, clip.y0);
        const float x1 = std::min(g.box.x1, clip.x1), y1 = std::min(g.box.y1, clip.y1);
        const int ix0 = std::max(0, int(std::floor(x0 - cam_x))), iy0 = std::max(0, int(std::floor(y0 - cam_y)));
        const int ix1 = std::min(view_w, int(std::ceil(x1 - cam_x))), iy1 = std::min(view_h, int(std::ceil(y1 - cam_y)));
        if (ix1 <= ix0 || iy1 <= iy0)
            continue;
        // Debug (the remote's "tiny 1"): every group's scissor one pixel, the same calls with no
        // fill: how much of the pass is the GPU's work the CPU waits for.
        if (g_depth_tiny)
            glScissor(ix0, view_h - iy1, 1, 1);
        else
            glScissor(ix0, view_h - iy1, ix1 - ix0, iy1 - iy0);
        cs.groups++;
        const auto t_own = SClock::now();
        std::vector<uint32_t> group_sprites, group_meshes, group_triangles;
        for (const uint32_t i : g.cmds) {
            in_group[i] = 1;
            (list.cmds[i].kind == DrawKind::Mesh       ? group_meshes
             : list.cmds[i].kind == DrawKind::Triangle ? group_triangles
                                                       : group_sprites)
                .push_back(i);
        }
        // 1. The group's depth where it shows (its triangles come back to front: the last is
        //    the nearest); elsewhere the nearest possible, so nothing is drawn there again.
        glDepthMask(GL_TRUE);
        const auto t_clear = SClock::now();
        if (g_depth_quad_clear) {
            // As a draw: the scissor's rectangle at the nearest depth (a clear between draws may
            // make the GPU end its scene and begin another).
            glEnable(GL_DEPTH_TEST);
            glDepthFunc(GL_ALWAYS);
            glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
            gl::UseProgram(program_);
            gl::Uniform1i(sampler_, 0);
            gl::Uniform4f(xform_, sx, sy, -1, 1);   // (window pixels straight: no camera)
            nearest_quad(float(ix0), float(iy0), float(ix1 - ix0), float(iy1 - iy0));
        } else {
            glClearDepth(0.0);
            glClear(GL_DEPTH_BUFFER_BIT);
            glClearDepth(1.0);
        }
        cs.clears++;
        cs.clear_ms += since(t_clear);
        const auto t_step1 = SClock::now();
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_ALWAYS);
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        auto group_mesh = [&](bool colour) {
            if (!g.meshes.empty() && !group_meshes.empty()) {
                DrawCmd each = list.cmds[group_meshes[0]];
                for (const DrawMesh *m : g.meshes) {
                    each.mesh = m;
                    mesh(each, colour);
                }
                return;
            }
            if (g.merged && !group_meshes.empty()) {
                DrawCmd merged = list.cmds[group_meshes[0]];
                merged.mesh = g.merged;
                mesh(merged, colour);
                return;
            }
            for (const uint32_t i : group_meshes)
                mesh(list.cmds[i], colour);
        };
        group_mesh(false);
        {   // Sims' meshes overlapping on screen (DepthGroup::nearest): once more, keeping the nearer,
            // so their bodies sort pixel by pixel whatever the order they were drawn in.
            bool any = false;
            for (size_t i = 0; i < g.meshes.size() && i < g.nearest.size(); i++)
                any = any || g.nearest[i];
            if (any && !group_meshes.empty()) {
                glDepthFunc(GL_LESS);
                DrawCmd each = list.cmds[group_meshes[0]];
                for (size_t i = 0; i < g.meshes.size() && i < g.nearest.size(); i++)
                    if (g.nearest[i]) {
                        each.mesh = g.meshes[i];
                        mesh(each, false);
                    }
                glDepthFunc(GL_ALWAYS);
            }
        }
        corner_triangles(group_triangles, 0);   // (a lower storey's roof)
        // (Its soft edges too: else what's nearer never covers them, and the painter's first
        // draw of them stays, a faint outline of the crisps inside a fridge on its door.)
        sprites(group_sprites, 0, false);
        // 2. The group again, over whatever painter's order put on it (only its nearest parts).
        static const bool finish_each = TS_ENV("TS_DEPTH_FINISH") != nullptr;   // debug: the GPU's time in each step too
        if (finish_each)
            glFinish();
        cs.step1_ms += since(t_step1);
        (group_meshes.empty() ? cs.sprite_groups : cs.mesh_groups)++;
        const auto t_step2 = SClock::now();
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDepthMask(GL_FALSE);
        glDepthFunc(GL_LEQUAL);
        group_mesh(true);
        corner_triangles(group_triangles, 0);
        sprites(group_sprites, 0, false);
        // 2b. Its overlay (the censor's blocks), on its own pixels only: there the depth is the
        //     group's, elsewhere the nearest possible (step 1), which the blocks, just behind
        //     that, never pass. The group's depth stays for what's nearer to cover them.
        if (!g.overlay.empty()) {
            glDepthFunc(GL_LESS);
            gl::UseProgram(program_);
            gl::Uniform1i(sampler_, 0);
            gl::Uniform4f(xform_, sx, sy, -cam_x * sx - 1, -cam_y * sy + 1);
            const float inv = 1.0f / kPageSize, u = 2 * inv, v = 2 * inv;   // the first page's white texels
            const float z = -0.9999f;   // just behind the nearest possible
            for (const DrawCmd &c : g.overlay) {
                const float x0 = float(c.x), x1 = float(c.x + c.half_w), y0 = float(c.y), y1 = float(c.y + c.half_h);
                const Vertex a{ x0, y0, z, u, v, c.color }, b{ x1, y0, z, u, v, c.color }, cc{ x1, y1, z, u, v, c.color },
                    d{ x0, y1, z, u, v, c.color };
                verts_.insert(verts_.end(), { a, b, cc, a, cc, d });
            }
            flush(pages_[0].texture);
        }
        if (finish_each)
            glFinish();
        cs.step2_ms += since(t_step2);
        (group_meshes.empty() ? cs.sprite_own_ms : cs.mesh_own_ms) += since(t_own);
        cs.own_ms += since(t_own);
        const auto t_nearer = SClock::now();
        // 3. The lot's sprites and walls nearer than it, over it.
        glDepthFunc(GL_LESS);
        std::vector<uint32_t> &nearer = nearer_;
        nearer.clear();
        stamp++;
        for (int cy = std::max(gy0, int(std::floor(y0 / kCell))); cy <= std::min(gy0 + gh - 1, int(std::floor(y1 / kCell))); cy++)
            for (int cx = std::max(gx0, int(std::floor(x0 / kCell))); cx <= std::min(gx0 + gw - 1, int(std::floor(x1 / kCell))); cx++) {
                const std::vector<uint32_t> *cell = cell_at(cx, cy);
                if (!cell)
                    continue;
                for (const uint32_t i : *cell) {
                    if (seen[i] == stamp || in_group[i])
                        continue;
                    seen[i] = stamp;
                    const DrawBounds &b = bounds[i];
                    if (b.x1 <= x0 || b.x0 >= x1 || b.y1 <= y0 || b.y0 >= y1)
                        continue;
                    nearer.push_back(i);
                }
            }
        std::sort(nearer.begin(), nearer.end());   // painter's order
        cs.gather_ms += since(t_nearer);
        if (g_depth_no_nearer)   // (debug: see depth_no_nearer)
            nearer.clear();
        // The roof first (drawn without depth in painter's order, it was never put back over a group
        // redrawn here, so Sims and furniture behind a house showed through it as holes, 2026-11-03),
        // then the sprites, as the main pass has them: a wall after the roof in painter's order covers
        // it. Drawn after the sprites, the roof painted inside a chair's or a Sim's silhouette on the
        // upstairs wall (both nearer than the group): the Goths' wall with a chair-shaped patch of
        // roof, the user's photos. (No depth written here: the game's depths of walls and roofs need
        // not agree with its painter's order, which is what shows.)
        // (Drawn in runs, each kind's in turn, so the order is the main pass's: all the roofs first
        // let the bedroom's floor and walls paint over the top roof where the lower roof's box covered
        // them, a hole in the roof over the room.)
        // Fewer runs: each kind keeps its own order, and a draw waits only for the draws of the other
        // kind before it that overlap it (their boxes), so non-overlapping roofs and sprites go in
        // the same run, the same picture with far fewer batch breaks (188 batches a frame in roof
        // view on the Vita against 89 without the roof here).
        std::vector<uint32_t> &run = run_, &tri_list = tri_list_, &spr_list = spr_list_;
        std::vector<uint32_t> &need_s = need_s_, &need_t = need_t_;
        tri_list.clear();
        spr_list.clear();
        for (const uint32_t i : nearer)
            (list.cmds[i].kind == DrawKind::Triangle ? tri_list : spr_list).push_back(i);
        if (tri_list.empty() || !g_roof_depth) {
            sprites(spr_list, kSlack, false);
        } else {
            auto overlap = [&](uint32_t a, uint32_t b) {
                const DrawBounds &p = bounds[a], &q = bounds[b];
                return p.x0 < q.x1 && q.x0 < p.x1 && p.y0 < q.y1 && q.y0 < p.y1;
            };
            // need_s[k]: how many of the triangles must be drawn before sprite k; need_t likewise.
            need_s.assign(spr_list.size(), 0);
            need_t.assign(tri_list.size(), 0);
            for (size_t k = 0; k < spr_list.size(); k++)
                for (size_t m = tri_list.size(); m-- > 0;)
                    if (tri_list[m] < spr_list[k] && overlap(tri_list[m], spr_list[k])) {
                        need_s[k] = uint32_t(m + 1);
                        break;
                    }
            for (size_t m = 0; m < tri_list.size(); m++)
                for (size_t k = spr_list.size(); k-- > 0;)
                    if (spr_list[k] < tri_list[m] && overlap(spr_list[k], tri_list[m])) {
                        need_t[m] = uint32_t(k + 1);
                        break;
                    }
            size_t ds = 0, dt = 0;
            while (ds < spr_list.size() || dt < tri_list.size()) {
                run.clear();
                while (ds < spr_list.size() && need_s[ds] <= dt)
                    run.push_back(spr_list[ds++]);
                if (!run.empty())
                    sprites(run, kSlack, false);
                run.clear();
                while (dt < tri_list.size() && need_t[dt] <= ds)
                    run.push_back(tri_list[dt++]);
                if (!run.empty())
                    corner_triangles(run, kSlack);
            }
        }
        cs.nearer += int(nearer.size());
        if (finish_each)
            glFinish();
        cs.nearer_ms += since(t_nearer);
        for (const uint32_t i : g.cmds)
            in_group[i] = 0;
    }
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LESS);
    glDisable(GL_SCISSOR_TEST);
    cs.draws += stats_.batches - batches_before;
    return true;
}

} // namespace ts
