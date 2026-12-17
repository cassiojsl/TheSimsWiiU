// A software RGBA canvas for drawing sprites, used by offline tools.
#pragma once

#include <cstdint>
#include <vector>

#include "files/chunks.h"

namespace ts {

struct Canvas {
    int width = 0, height = 0;
    std::vector<uint32_t> rgba;   // 0xAABBGGRR
    std::vector<float> depth;     // per pixel, bigger is nearer; empty unless depth-tested drawing is used

    Canvas(int w, int h, uint32_t fill) : width(w), height(h), rgba(size_t(w) * h, fill) {}
    Canvas() = default;
    // Sized and filled again, in the memory it has (a canvas kept and drawn into over and over
    // asks the heap for nothing: a fresh 1 MB one each frame was what the Vita couldn't give).
    void reset(int w, int h, uint32_t fill)
    {
        width = w;
        height = h;
        rgba.assign(size_t(w) * size_t(h), fill);
        depth.clear();
    }

    // Alpha-blends an image with its top-left at (x, y). The optional source
    // rectangle picks part of the image (in its unflipped coordinates).
    void blit(const Image &img, int x, int y, bool flip_h = false, bool flip_v = false);
    // Draws `img` only where `mask` is opaque (walls: wallpaper cut to a wall shape).
    void blit_masked(const Image &img, const Image &mask, int x, int y);
    void blit_part(const Image &img, int x, int y, int src_x, int src_y, int src_w, int src_h, bool flip_h,
                   bool flip_v);
    void fill_diamond(int cx, int cy, int half_w, int half_h, uint32_t color);
    void line(int x0, int y0, int x1, int y1, uint32_t color, int thickness = 1);
    // Fills a convex polygon given as x0, y0, x1, y1, ...
    void fill_convex(const int *xy, int points, uint32_t color);
};

} // namespace ts
