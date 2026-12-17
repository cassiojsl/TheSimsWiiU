// A frame as a list of 2D draws in painter's order: sprites (or parts of
// them, mirrored), flat diamonds, and triangles filled with a repeating
// texture (roofs, grass). Each draw can carry a depth per pixel, like the
// game's z-buffer, so overlaps resolve per pixel. The lot painter builds the
// list; the software compositor and the GL renderer draw it.
#pragma once

#include <cstdint>
#include <vector>

#include "files/chunks.h"
#include "render/canvas.h"

namespace ts {

enum class DrawKind : uint8_t { Sprite, Diamond, Triangle, Rect, Mesh };

// A Sim's triangles, as one draw: in the order drawn (back to front), each with its texture,
// depth-tested among themselves (DepthMode::Own); its bounds on the scene. Its owner keeps it;
// a draw only points at it.
struct MeshTri {
    float px[3], py[3], u[3], v[3];   // corners on screen; texture coordinates in texels
    float dv[3];                      // each corner's depth
    uint32_t tint[3];
    const struct Image *texture;
};
// Lot depth (Projector::depth) that maps to the whole depth buffer: a draw's clip-space z is
// -depth / kDepthRange (the GL renderer's depth pass, and the poses' kept vertices).
constexpr float kDepthRange = 128.0f;
// A vertex as the GL renderer takes it (SpriteRenderer::Vertex): a screen place, the clip-space
// depth, texture coordinates in the texture's 0-1 and a tint.
struct GpuVertex {
    float x, y, z, u, v;
    uint32_t color;
};
struct DrawMesh {
    std::vector<MeshTri> tris;
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    // Counts the poses (draw_sim_mesh): the renderer's vertices below are made again when it
    // changes. 0: never kept (a mesh made for one frame, two Sims' merged).
    uint32_t pose_stamp = 0;
    // Its triangles' depths summed (each triangle's mean, in their order) and counted, for the pose
    // `depth_for` (the viewer's back-to-front order of the depth groups; summed every frame before).
    float depth_sum = 0;
    uint32_t depth_count = 0, depth_for = 0;
    // The triangles as GL vertices, made once a pose (by the pose itself, on its thread; by the renderer's
    // depth pass when a texture wasn't in yet: on the thread that draws, which is why a mesh a frame being
    // drawn points at is never posed in place, ObjectDrawCache::double_buffer) and drawn from
    // here in each area the Sim touches: back to front for the depth pass (`depth`), and by
    // texture for the colour pass (`colour`, `buckets`: each texture's vertex count, in the order
    // the textures first come). Made per draw before, ~1.4 ms a Sim a frame on the Vita (the
    // texture looked up and two divisions a triangle, 2400 vertices pushed), 2026-11-07.
    struct Gpu {
        uint32_t built_for = ~0u;
        std::vector<GpuVertex> depth, colour;
        std::vector<std::pair<const Image *, uint32_t>> buckets;
    };
    mutable Gpu gpu;
    // Where the body is (a Sim's pelvis, in lot space): with an animation that carries it away
    // from where the Sim stands (climbing stairs), it's sorted among the lot by this.
    bool has_anchor = false;
    float ax = 0, ay = 0, az = 0;
    // The parts the game can censor, on screen (scene pixels), in the order of its censorship
    // flags' bits (person data 30): pelvis, chest, head, left and right hand, left and right
    // foot; a bit each in `parts_found`, and a tile's width there in pixels (their size).
    float part_x[7] = {}, part_y[7] = {};
    float part_d[7] = {};   // and their depth (Projector::depth: grows towards the viewer)
    float part_lx[7] = {}, part_ly[7] = {}, part_lz[7] = {};   // and where they are in lot space (a held plate goes in the hand)
    uint8_t parts_found = 0;
    float tile_w = 0;
};

enum class DepthMode : uint8_t {
    None,     // drawn over whatever is there, writes no depth
    Plane,    // depth = da * x + db * y + dc at scene pixel (x, y) (floors, walls)
    Sprite,   // dc is the depth at z-buffer value 255; the image's depth channel adds to it (SPR2)
    Corners,  // triangles: depth given at each corner
    Own,      // triangles: depth at each corner (dv), tested only against other Own triangles (a Sim's
              // parts among themselves) by the GL renderer; the software one draws them in list order
};

// SPR2 z-buffer values: 255 is the back corner of the tile, and each step down is
// this much nearer (in tiles along the view, as Projector::depth). The game's floors
// fall 1.525 a screen row at near zoom (32 rows a tile step, 0.61237 nearer): 48.8
// steps a tile step, about 0.383 * 255 a tile diagonal. FreeSims' 0.4 * 255 a
// diagonal was 4.5% short: Sims in bed showed through the sheets (checked against
// the original's pictures of the Goths' double bed, two views, 2026-11-06).
constexpr float kSpriteDepthScale = 0.61237244f / (32 * 1.525f);

struct DepthPlane {
    float a = 0, b = 0, c = 0;
    float at(float x, float y) const { return a * x + b * y + c; }
    // The plane through three screen points with known depths. A plane seen
    // edge-on (no unique solution) gets the first point's depth everywhere.
    static DepthPlane through(float x0, float y0, float d0, float x1, float y1, float d1, float x2, float y2, float d2)
    {
        DepthPlane p;
        const float det = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
        if (det > -1e-6f && det < 1e-6f) {
            p.c = d0;
            return p;
        }
        p.a = ((d1 - d0) * (y2 - y0) - (d2 - d0) * (y1 - y0)) / det;
        p.b = ((x1 - x0) * (d2 - d0) - (x2 - x0) * (d1 - d0)) / det;
        p.c = d0 - p.a * x0 - p.b * y0;
        return p;
    }
};

// The owner of a lowered (cut-down) wall's pieces: no object, but the depth pass sorts the
// furniture against them by depth (painter's order puts a sofa over the low wall before it).
constexpr uint16_t kLoweredWallOwner = 0xffff;
// The owner of a roof over a lower storey's triangles: no object, but the depth pass puts the taller
// storey's nearer walls back over them (painter's order put the Kats' wing roof over their upstairs
// wall, 2026-11-03).
constexpr uint16_t kLowerRoofOwner = 0xfffe;
// The roof in the depth pass (debug switch, the remote's "roofdepth": to time it on the Vita).
inline bool g_roof_depth = true;

struct DrawCmd {
    DrawKind kind = DrawKind::Sprite;
    DepthMode depth = DepthMode::None;
    const Image *image = nullptr;   // sprite, or the triangle's texture
    int x = 0, y = 0;               // sprite: top-left of the whole (mirrored) image; diamond: centre
    int src_x = 0, src_y = 0, src_w = 0, src_h = 0;   // sprite: part drawn, in unflipped image coordinates
    bool flip_h = false, flip_v = false;
    int half_w = 0, half_h = 0;     // diamond size; rect: width and height
    uint32_t color = 0;             // diamond and rect: 0xAABBGGRR; sprite: multiplied in if not 0 (text)
    uint16_t owner = 0;             // the lot object this sprite belongs to (instance id), for picking
    // The room whose light it takes (light_room(storey, room)), 0 none: the viewer darkens it as
    // the game does (lit_by_rooms).
    uint16_t room = 0;
    const DrawMesh *mesh = nullptr; // mesh: its triangles
    // Drawn only by the depth compositing, not in painter's order (a ghost: see-through, it
    // would show twice where drawn again; drawn once in order, things after it covered it).
    bool composite_only = false;
    // Triangle: corners on screen, texture coordinates in texels (they wrap),
    // and a colour per corner (0xAABBGGRR) multiplied into the texture.
    float px[3] = {}, py[3] = {}, u[3] = {}, v[3] = {};
    uint32_t tint[3] = {};
    float da = 0, db = 0, dc = 0;   // see DepthMode
    float dv[3] = {};               // DepthMode::Corners

    void set_plane(const DepthPlane &p)
    {
        depth = DepthMode::Plane;
        da = p.a;
        db = p.b;
        dc = p.c;
    }
    // Screen-space bounds (inclusive-exclusive), for culling and tiling.
    void bounds(float &x0, float &y0, float &x1, float &y1) const;
};

// A draw's screen-space bounds, worked out once (DrawCmd::bounds).
struct DrawBounds {
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};
// Which of `n` bounds meet any of `boxes` (b.x1 > x0, b.x0 < x1, b.y1 > y0 and b.y0 < y1, as the depth pass's tests
// have it): pass[i] 1 or 0. (A NEON version, eight at a time, was 1.5-3 times slower than this on the Vita: measured
// over the diner's 5,512 draws, the remote's benchmeets, 2026-11-17.)
void meets_any(const DrawBounds *bounds, size_t n, const DrawBounds *boxes, size_t box_count, uint8_t *pass);
inline DrawBounds bounds_of(const DrawCmd &c)
{
    DrawBounds b;
    c.bounds(b.x0, b.y0, b.x1, b.y1);
    return b;
}

struct DrawList {
    std::vector<DrawCmd> cmds;

    DrawCmd &sprite(const Image &img, int x, int y, bool flip_h = false, bool flip_v = false)
    {
        return sprite_part(img, x, y, 0, 0, img.width, img.height, flip_h, flip_v);
    }
    DrawCmd &sprite_part(const Image &img, int x, int y, int sx, int sy, int sw, int sh, bool flip_h, bool flip_v)
    {
        DrawCmd c;
        c.image = &img;
        c.x = x;
        c.y = y;
        c.src_x = sx;
        c.src_y = sy;
        c.src_w = sw;
        c.src_h = sh;
        c.flip_h = flip_h;
        c.flip_v = flip_v;
        cmds.push_back(c);
        return cmds.back();
    }
    DrawCmd &diamond(int cx, int cy, int half_w, int half_h, uint32_t color)
    {
        DrawCmd c;
        c.kind = DrawKind::Diamond;
        c.x = cx;
        c.y = cy;
        c.half_w = half_w;
        c.half_h = half_h;
        c.color = color;
        cmds.push_back(c);
        return cmds.back();
    }
    DrawCmd &rect(int x, int y, int w, int h, uint32_t color)
    {
        DrawCmd c;
        c.kind = DrawKind::Rect;
        c.x = x;
        c.y = y;
        c.half_w = w;
        c.half_h = h;
        c.color = color;
        cmds.push_back(c);
        return cmds.back();
    }
    DrawCmd &mesh(const DrawMesh &m, uint16_t owner)
    {
        DrawCmd c;
        c.kind = DrawKind::Mesh;
        c.mesh = &m;
        c.owner = owner;
        c.depth = DepthMode::Own;
        cmds.push_back(c);
        return cmds.back();
    }
    DrawCmd &triangle(const Image &texture, const float px[3], const float py[3], const float u[3], const float v[3],
                      const uint32_t tint[3])
    {
        DrawCmd c;
        c.kind = DrawKind::Triangle;
        c.image = &texture;
        for (int i = 0; i < 3; i++) {
            c.px[i] = px[i];
            c.py[i] = py[i];
            c.u[i] = u[i];
            c.v[i] = v[i];
            c.tint[i] = tint[i];
        }
        cmds.push_back(c);
        return cmds.back();
    }
};

// The owner of the front-most sprite with a visible pixel at scene pixel
// (x, y), or 0 (walls, floors, nothing).
// (skip: owners looked through. filled: owners hit anywhere between a row's first and last opaque
// pixel, so a window's pane counts as the window.)
// A sprite draw with a fairly opaque pixel at scene pixel (x, y): pick()'s own test for a sprite.
bool sprite_opaque_at(const DrawCmd &c, int x, int y);
uint16_t pick(const DrawList &list, int x, int y, const uint16_t *skip = nullptr, size_t skip_count = 0,
              const uint16_t *filled = nullptr, size_t filled_count = 0);

// Draws a list onto a canvas, offset by (dx, dy): canvas pixel (x, y) shows
// scene pixel (x - dx, y - dy). With `depth_test`, pixels are kept or
// dropped per pixel by depth, like the game; the canvas's depth buffer is
// cleared first. `only`, if given, lists the commands to draw (in order).
void rasterize(const DrawList &list, Canvas &canvas, int dx = 0, int dy = 0, bool depth_test = false,
               const std::vector<uint32_t> *only = nullptr);

} // namespace ts
