#include "render/canvas.h"

#include <algorithm>
#include <cstdlib>

namespace ts {

namespace {

uint32_t blend(uint32_t dst, uint32_t src)
{
    uint32_t a = src >> 24;
    if (a == 255)
        return src;
    if (a == 0)
        return dst;
    uint32_t out = 0xff000000u;
    for (int s = 0; s < 24; s += 8) {
        uint32_t d = (dst >> s) & 0xff, c = (src >> s) & 0xff;
        out |= ((c * a + d * (255 - a)) / 255) << s;
    }
    return out;
}

} // namespace

void Canvas::blit(const Image &img, int x, int y, bool flip_h, bool flip_v)
{
    blit_part(img, x, y, 0, 0, img.width, img.height, flip_h, flip_v);
}

void Canvas::blit_part(const Image &img, int x, int y, int src_x, int src_y, int src_w, int src_h, bool flip_h,
                       bool flip_v)
{
    // Flipping mirrors the whole image; the part keeps its place in the mirrored image.
    for (int sy = src_y; sy < src_y + src_h && sy < img.height; sy++) {
        int dy = y + (flip_v ? img.height - 1 - sy : sy);
        if (dy < 0 || dy >= height)
            continue;
        for (int sx = src_x; sx < src_x + src_w && sx < img.width; sx++) {
            int dx = x + (flip_h ? img.width - 1 - sx : sx);
            if (dx < 0 || dx >= width)
                continue;
            uint32_t &d = rgba[size_t(dy) * width + dx];
            d = blend(d, img.rgba[size_t(sy) * img.width + sx]);
        }
    }
}

void Canvas::blit_masked(const Image &img, const Image &mask, int x, int y)
{
    for (int sy = 0; sy < img.height && sy < mask.height; sy++) {
        int dy = y + sy;
        if (dy < 0 || dy >= height)
            continue;
        for (int sx = 0; sx < img.width && sx < mask.width; sx++) {
            int dx = x + sx;
            uint32_t a = mask.rgba[size_t(sy) * mask.width + sx] >> 24;
            if (dx < 0 || dx >= width || a == 0)
                continue;
            uint32_t &d = rgba[size_t(dy) * width + dx];
            d = blend(d, (img.rgba[size_t(sy) * img.width + sx] & 0x00ffffffu) | a << 24);
        }
    }
}

void Canvas::fill_diamond(int cx, int cy, int half_w, int half_h, uint32_t color)
{
    for (int dy = -half_h; dy < half_h; dy++) {
        int y = cy + dy;
        if (y < 0 || y >= height)
            continue;
        int span = half_w * (half_h - std::abs(dy + (dy < 0 ? 1 : 0))) / half_h;
        for (int x = cx - span; x < cx + span; x++)
            if (x >= 0 && x < width)
                rgba[size_t(y) * width + x] = color;
    }
}

void Canvas::line(int x0, int y0, int x1, int y1, uint32_t color, int thickness)
{
    int dx = std::abs(x1 - x0), dy = -std::abs(y1 - y0);
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx + dy;
    for (;;) {
        for (int t = 0; t < thickness; t++) {
            int py = y0 - t;
            if (x0 >= 0 && x0 < width && py >= 0 && py < height)
                rgba[size_t(py) * width + x0] = color;
        }
        if (x0 == x1 && y0 == y1)
            break;
        int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

void Canvas::fill_convex(const int *xy, int points, uint32_t color)
{
    int top = height, bottom = -1;
    for (int i = 0; i < points; i++) {
        top = std::min(top, xy[i * 2 + 1]);
        bottom = std::max(bottom, xy[i * 2 + 1]);
    }
    for (int y = std::max(top, 0); y <= std::min(bottom, height - 1); y++) {
        // Intersect the scanline (at pixel centres) with every edge.
        float lo = 1e9f, hi = -1e9f;
        for (int i = 0; i < points; i++) {
            int j = (i + 1) % points;
            float y0 = float(xy[i * 2 + 1]), y1 = float(xy[j * 2 + 1]), yc = y + 0.5f;
            if ((yc < y0) == (yc < y1))
                continue;
            float x = xy[i * 2] + (yc - y0) / (y1 - y0) * (xy[j * 2] - xy[i * 2]);
            lo = std::min(lo, x);
            hi = std::max(hi, x);
        }
        for (int x = std::max(int(lo + 0.5f), 0); x < std::min(int(hi + 0.5f), width); x++)
            rgba[size_t(y) * width + x] = color;
    }
}

} // namespace ts
