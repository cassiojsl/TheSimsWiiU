#include "render/draw_list.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>

namespace ts {

void DrawCmd::bounds(float &x0, float &y0, float &x1, float &y1) const
{
    switch (kind) {
    case DrawKind::Sprite: {
        const int sw = std::min(src_w, image->width - src_x), sh = std::min(src_h, image->height - src_y);
        x0 = float(x + (flip_h ? image->width - src_x - sw : src_x));
        y0 = float(y + (flip_v ? image->height - src_y - sh : src_y));
        x1 = x0 + std::max(sw, 0);
        y1 = y0 + std::max(sh, 0);
        break;
    }
    case DrawKind::Rect:
        x0 = float(x);
        y0 = float(y);
        x1 = float(x + half_w);
        y1 = float(y + half_h);
        break;
    case DrawKind::Diamond:
        x0 = float(x - half_w);
        y0 = float(y - half_h);
        x1 = float(x + half_w);
        y1 = float(y + half_h);
        break;
    case DrawKind::Mesh:
        x0 = mesh->x0;
        y0 = mesh->y0;
        x1 = mesh->x1;
        y1 = mesh->y1;
        break;
    case DrawKind::Triangle:
        x0 = std::floor(std::min({ px[0], px[1], px[2] }));
        y0 = std::floor(std::min({ py[0], py[1], py[2] }));
        x1 = std::ceil(std::max({ px[0], px[1], px[2] })) + 1;
        y1 = std::ceil(std::max({ py[0], py[1], py[2] })) + 1;
        break;
    }
}

namespace {

constexpr float kDepthSlack = 0.01f;   // equal depths pass, so later draws win ties as in painter's order
constexpr uint32_t kOpaqueEnough = 128; // only fairly opaque pixels hide what comes after them

uint32_t blend(uint32_t dst, uint32_t src)
{
    const uint32_t a = src >> 24;
    if (a == 255)
        return src;
    if (a == 0)
        return dst;
    uint32_t out = 0xff000000u;
    for (int s = 0; s < 24; s += 8) {
        const uint32_t d = (dst >> s) & 0xff, c = (src >> s) & 0xff;
        out |= ((c * a + d * (255 - a)) / 255) << s;
    }
    return out;
}

struct Target {
    Canvas &canvas;
    int dx, dy;
    bool depth_test;

    // Draws one pixel at canvas (x, y) with depth d.
    void put(int x, int y, uint32_t color, float d, bool has_depth)
    {
        const size_t i = size_t(y) * canvas.width + x;
        if (depth_test && has_depth) {
            if (d < canvas.depth[i] - kDepthSlack)
                return;
            if ((color >> 24) >= kOpaqueEnough)
                canvas.depth[i] = d;
        }
        canvas.rgba[i] = blend(canvas.rgba[i], color);
    }
};

void draw_sprite(Target &t, const DrawCmd &c)
{
    const Image &img = *c.image;
    const bool has_depth = c.depth != DepthMode::None;
    for (int sy = c.src_y; sy < c.src_y + c.src_h && sy < img.height; sy++) {
        const int y = c.y + t.dy + (c.flip_v ? img.height - 1 - sy : sy);
        if (y < 0 || y >= t.canvas.height)
            continue;
        for (int sx = c.src_x; sx < c.src_x + c.src_w && sx < img.width; sx++) {
            const int x = c.x + t.dx + (c.flip_h ? img.width - 1 - sx : sx);
            if (x < 0 || x >= t.canvas.width)
                continue;
            uint32_t color = img.rgba[size_t(sy) * img.width + sx];
            if (!(color >> 24))
                continue;
            if (c.color) {   // tinted (text): multiply each channel
                uint32_t out = 0;
                for (int s = 0; s < 32; s += 8)
                    out |= ((((color >> s) & 0xff) * ((c.color >> s) & 0xff) + 127) / 255) << s;
                color = out;
                if (!(color >> 24))
                    continue;
            }
            float d = 0;
            if (c.depth == DepthMode::Plane) {
                d = c.da * float(x - t.dx) + c.db * float(y - t.dy) + c.dc;
            } else if (c.depth == DepthMode::Sprite) {
                // Without a depth channel the sprite counts as standing in the tile's middle.
                const float z = img.depth.empty() ? 204.0f : float(img.depth[size_t(sy) * img.width + sx]);
                d = c.dc + (255 - z) * kSpriteDepthScale;
            }
            t.put(x, y, color, d, has_depth);
        }
    }
}

void draw_rect(Target &t, const DrawCmd &c)
{
    for (int y = std::max(0, c.y + t.dy); y < std::min(t.canvas.height, c.y + t.dy + c.half_h); y++)
        for (int x = std::max(0, c.x + t.dx); x < std::min(t.canvas.width, c.x + t.dx + c.half_w); x++)
            t.put(x, y, c.color, 0, false);
}

void draw_diamond(Target &t, const DrawCmd &c)
{
    const bool has_depth = c.depth != DepthMode::None;
    for (int dy = -c.half_h; dy < c.half_h; dy++) {
        const int y = c.y + t.dy + dy;
        if (y < 0 || y >= t.canvas.height)
            continue;
        const int span = c.half_w * (c.half_h - std::abs(dy + (dy < 0 ? 1 : 0))) / c.half_h;
        for (int x = c.x + t.dx - span; x < c.x + t.dx + span; x++)
            if (x >= 0 && x < t.canvas.width)
                t.put(x, y, c.color, c.da * float(x - t.dx) + c.db * float(y - t.dy) + c.dc, has_depth);
    }
}

// Fills a triangle with a wrapping texture (affine mapping, exact for the
// game's parallel projection) times a colour blended between the corners.
// Pixels whose centre is inside the triangle or on its edge are drawn.
void draw_triangle(Target &t, const DrawCmd &c)
{
    const Image &tex = *c.image;
    if (!tex.width || !tex.height)
        return;
    const float dx = float(t.dx), dy = float(t.dy);
    const float x0 = c.px[0] + dx, y0 = c.py[0] + dy, x1 = c.px[1] + dx, y1 = c.py[1] + dy, x2 = c.px[2] + dx,
                y2 = c.py[2] + dy;
    const float area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
    if (std::fabs(area) < 1e-6f)
        return;
    const bool has_depth = c.depth != DepthMode::None && c.depth != DepthMode::Own;   // Own: list order here
    const int min_x = std::max(0, int(std::floor(std::min({ x0, x1, x2 }))));
    const int max_x = std::min(t.canvas.width - 1, int(std::ceil(std::max({ x0, x1, x2 }))));
    const int min_y = std::max(0, int(std::floor(std::min({ y0, y1, y2 }))));
    const int max_y = std::min(t.canvas.height - 1, int(std::ceil(std::max({ y0, y1, y2 }))));
    for (int y = min_y; y <= max_y; y++)
        for (int x = min_x; x <= max_x; x++) {
            const float sx = x + 0.5f, sy = y + 0.5f;
            // Barycentric weights of corners 0, 1, 2.
            const float w1 = ((sx - x0) * (y2 - y0) - (x2 - x0) * (sy - y0)) / area;
            const float w2 = ((x1 - x0) * (sy - y0) - (sx - x0) * (y1 - y0)) / area;
            const float w0 = 1 - w1 - w2;
            if (w0 < 0 || w1 < 0 || w2 < 0)
                continue;
            const float u = w0 * c.u[0] + w1 * c.u[1] + w2 * c.u[2];
            const float v = w0 * c.v[0] + w1 * c.v[1] + w2 * c.v[2];
            int tu = int(std::floor(u)) % tex.width, tv = int(std::floor(v)) % tex.height;
            if (tu < 0)
                tu += tex.width;
            if (tv < 0)
                tv += tex.height;
            const uint32_t texel = tex.rgba[size_t(tv) * tex.width + tu];
            uint32_t out = 0;
            for (int s = 0; s < 32; s += 8) {   // texel times tint, alpha too (a ghost is see-through)
                const float k = (w0 * ((c.tint[0] >> s) & 0xff) + w1 * ((c.tint[1] >> s) & 0xff) +
                                 w2 * ((c.tint[2] >> s) & 0xff)) / 255.0f;
                out |= uint32_t(std::clamp(int(((texel >> s) & 0xff) * k + 0.5f), 0, 255)) << s;
            }
            const float d = w0 * c.dv[0] + w1 * c.dv[1] + w2 * c.dv[2];
            t.put(x, y, out, d, has_depth);
        }
}

} // namespace

bool sprite_opaque_at(const DrawCmd &c, int x, int y)
{
    if (c.kind != DrawKind::Sprite || !c.image)
        return false;
    float x0, y0, x1, y1;
    c.bounds(x0, y0, x1, y1);
    if (x < x0 || x >= x1 || y < y0 || y >= y1)
        return false;
    const Image &img = *c.image;   // back to the image pixel, undoing the mirroring
    const int ix = c.flip_h ? img.width - 1 - (x - c.x) : x - c.x;
    const int iy = c.flip_v ? img.height - 1 - (y - c.y) : y - c.y;
    return ix >= 0 && iy >= 0 && ix < img.width && iy < img.height && img.has_pixels() &&   // (pixels let go: nothing to hit)
           (img.rgba[size_t(iy) * img.width + ix] >> 24) > 64;
}

uint16_t pick(const DrawList &list, int x, int y, const uint16_t *skip, size_t skip_count, const uint16_t *filled,
              size_t filled_count)
{
    auto is_filled = [&](uint16_t owner) {
        for (size_t k = 0; k < filled_count; k++)
            if (filled[k] == owner)
                return true;
        return false;
    };
    // Inside a window's outline: opaque pixels on both sides of x on row y, or above and below y in column x.
    // A window of several tiles is a sprite a tile, the middle one's glass framed only above and below (its
    // sides are the end tiles' sprites): by the row alone that glass was never hit, and the pick took what
    // showed through it, another window or nothing (release issue 11). TS_PANE_ROW_ONLY=1: the row only.
    static const bool row_only = std::getenv("TS_PANE_ROW_ONLY") != nullptr;
    auto inside_at = [&](const DrawCmd &c) {
        if (c.kind != DrawKind::Sprite || !c.image)
            return false;
        float x0, y0, x1, y1;
        c.bounds(x0, y0, x1, y1);
        if (x < x0 || x >= x1 || y < y0 || y >= y1)
            return false;
        const Image &img = *c.image;
        const int ix = c.flip_h ? img.width - 1 - (x - c.x) : x - c.x;
        const int iy = c.flip_v ? img.height - 1 - (y - c.y) : y - c.y;
        if (ix < 0 || iy < 0 || ix >= img.width || iy >= img.height || !img.has_pixels())
            return false;
        const uint32_t *row = &img.rgba[size_t(iy) * img.width];
        bool left = false, right = false;
        for (int k = ix; k >= 0 && !left; k--)
            left = (row[k] >> 24) > 64;
        for (int k = ix; k < img.width && !right; k++)
            right = (row[k] >> 24) > 64;
        if ((left && right) || row_only)
            return left && right;
        bool up = false, down = false;
        for (int k = iy; k >= 0 && !up; k--)
            up = (img.rgba[size_t(k) * img.width + ix] >> 24) > 64;
        for (int k = iy; k < img.height && !down; k++)
            down = (img.rgba[size_t(k) * img.width + ix] >> 24) > 64;
        return up && down;
    };
    auto skipped = [&](uint16_t owner) {
        for (size_t k = 0; k < skip_count; k++)
            if (skip[k] == owner)
                return true;
        return false;
    };
    auto opaque_at = [&](const DrawCmd &c) {   // a sprite with a fairly opaque pixel at (x, y)
        if (c.kind != DrawKind::Sprite || !c.image)
            return false;
        float x0, y0, x1, y1;
        c.bounds(x0, y0, x1, y1);
        if (x < x0 || x >= x1 || y < y0 || y >= y1)
            return false;
        const Image &img = *c.image;   // back to the image pixel, undoing the mirroring
        const int ix = c.flip_h ? img.width - 1 - (x - c.x) : x - c.x;
        const int iy = c.flip_v ? img.height - 1 - (y - c.y) : y - c.y;
        return ix >= 0 && iy >= 0 && ix < img.width && iy < img.height && img.has_pixels() &&   // (pixels let go: nothing to hit)
               (img.rgba[size_t(iy) * img.width + ix] >> 24) > 64;
    };
    for (size_t i = list.cmds.size(); i-- > 0;) {
        const DrawCmd &c = list.cmds[i];
        if (!c.owner || c.owner == kLoweredWallOwner || c.owner == kLowerRoofOwner) {
            // Walls and floors aren't picked, but one under the cursor hides what's behind it: the
            // school bus on the road beyond the house was named through the living room's floor
            // (the 2026-11-01 screenshot).
            if (opaque_at(c))
                return 0;
            continue;
        }
        if (skip_count && skipped(c.owner))
            continue;
        if (c.kind == DrawKind::Mesh) {   // a Sim: its triangles, the front-most (drawn last) first
            const float px = x + 0.5f, py = y + 0.5f;
            if (px < c.mesh->x0 || py < c.mesh->y0 || px >= c.mesh->x1 || py >= c.mesh->y1)
                continue;
            for (size_t k = c.mesh->tris.size(); k-- > 0;) {
                const MeshTri &t = c.mesh->tris[k];
                const float area = (t.px[1] - t.px[0]) * (t.py[2] - t.py[0]) - (t.px[2] - t.px[0]) * (t.py[1] - t.py[0]);
                if (area > -1e-6f && area < 1e-6f)
                    continue;
                const float w1 = ((px - t.px[0]) * (t.py[2] - t.py[0]) - (t.px[2] - t.px[0]) * (py - t.py[0])) / area;
                const float w2 = ((t.px[1] - t.px[0]) * (py - t.py[0]) - (px - t.px[0]) * (t.py[1] - t.py[0])) / area;
                if (w1 >= 0 && w2 >= 0 && w1 + w2 <= 1)
                    return c.owner;
            }
            continue;
        }
        if (c.kind == DrawKind::Triangle) {   // a Sim
            const float px = x + 0.5f, py = y + 0.5f;
            const float area = (c.px[1] - c.px[0]) * (c.py[2] - c.py[0]) - (c.px[2] - c.px[0]) * (c.py[1] - c.py[0]);
            if (area > -1e-6f && area < 1e-6f)
                continue;
            const float w1 = ((px - c.px[0]) * (c.py[2] - c.py[0]) - (c.px[2] - c.px[0]) * (py - c.py[0])) / area;
            const float w2 = ((c.px[1] - c.px[0]) * (py - c.py[0]) - (px - c.px[0]) * (c.py[1] - c.py[0])) / area;
            if (w1 >= 0 && w2 >= 0 && w1 + w2 <= 1)
                return c.owner;
            continue;
        }
        if (opaque_at(c) || (filled_count && is_filled(c.owner) && inside_at(c)))
            return c.owner;
    }
    return 0;
}

void rasterize(const DrawList &list, Canvas &canvas, int dx, int dy, bool depth_test,
               const std::vector<uint32_t> *only)
{
    if (depth_test)
        canvas.depth.assign(size_t(canvas.width) * canvas.height, -std::numeric_limits<float>::infinity());
    Target t{ canvas, dx, dy, depth_test };
    auto draw = [&](const DrawCmd &c) {
        switch (c.kind) {
        case DrawKind::Sprite: draw_sprite(t, c); break;
        case DrawKind::Diamond: draw_diamond(t, c); break;
        case DrawKind::Triangle: draw_triangle(t, c); break;
        case DrawKind::Rect: draw_rect(t, c); break;
        case DrawKind::Mesh:
            for (const MeshTri &m : c.mesh->tris) {   // each as a triangle draw of its own
                DrawCmd one;
                one.kind = DrawKind::Triangle;
                one.depth = DepthMode::Own;
                one.image = m.texture;
                for (int k = 0; k < 3; k++) {
                    one.px[k] = m.px[k], one.py[k] = m.py[k], one.u[k] = m.u[k], one.v[k] = m.v[k];
                    one.tint[k] = m.tint[k], one.dv[k] = m.dv[k];
                }
                draw_triangle(t, one);
            }
            break;
        }
    };
    if (only)
        for (uint32_t i : *only)
            draw(list.cmds[i]);
    else
        for (const DrawCmd &c : list.cmds)
            draw(c);
}

void meets_any(const DrawBounds *bounds, size_t n, const DrawBounds *boxes, size_t box_count, uint8_t *pass)
{
    size_t i = 0;
    for (; i < n; i++) {
        const DrawBounds &b = bounds[i];
        uint8_t hit = 0;
        for (size_t k = 0; k < box_count && !hit; k++) {
            const DrawBounds &p = boxes[k];
            hit = b.x1 > p.x0 && b.x0 < p.x1 && b.y1 > p.y0 && b.y0 < p.y1;
        }
        pass[i] = hit;
    }
}

} // namespace ts
