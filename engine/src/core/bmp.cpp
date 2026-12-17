#include "core/bmp.h"

#include <cstdlib>

#include "core/bytes.h"

namespace ts {

bool decode_bmp(const uint8_t *data, size_t size, Image &out, std::string &error)
{
    if (!data || size < 54) {   // (a chunk left out of memory has no body: the 2026-11-05 Vita crash)
        error = "no bytes";
        return false;
    }
    ByteReader r(data, size);
    if (r.fixed_string(2) != "BM") {
        error = "not a BMP";
        return false;
    }
    r.skip(8);
    const uint32_t pixels = r.u32le();
    const uint32_t header = r.u32le();
    const int32_t width = int32_t(r.u32le()), raw_height = int32_t(r.u32le());
    r.u16le();   // planes
    const int bpp = r.u16le();
    const uint32_t compression = r.u32le();
    r.skip(12);
    uint32_t colours = r.u32le();
    if (!r.ok() || width <= 0 || raw_height == 0 || width > 8192 || std::abs(raw_height) > 8192) {
        error = "bad BMP header";
        return false;
    }
    const bool rle8 = compression == 1 && bpp == 8;   // the interface's pictures (UIGraphics)
    if ((compression != 0 && !rle8) || (bpp != 8 && bpp != 24 && bpp != 32)) {
        error = "unsupported BMP (" + std::to_string(bpp) + " bpp, compression " + std::to_string(compression) + ")";
        return false;
    }
    uint32_t palette[256] = {};
    if (bpp == 8) {
        if (colours == 0 || colours > 256)
            colours = 256;
        r.seek(14 + header);
        for (uint32_t i = 0; i < colours; i++) {
            const uint8_t b = r.u8(), g = r.u8(), rd = r.u8();
            r.u8();
            palette[i] = 0xff000000u | uint32_t(b) << 16 | uint32_t(g) << 8 | rd;
        }
    }
    const bool bottom_up = raw_height > 0;
    const int height = std::abs(raw_height);
    if (rle8) {
        // Runs: (count, index) repeats an index; (0, n >= 3) copies n indices (padded to
        // an even count); (0, 0) ends the row, (0, 1) the picture, (0, 2, dx, dy) moves on.
        out.width = width;
        out.height = height;
        out.rgba.assign(size_t(width) * size_t(height), 0);
        out.depth.clear();
        size_t at = pixels;
        int x = 0, row = 0;
        auto put = [&](uint8_t index) {
            if (x < width && row < height)
                out.rgba[size_t(bottom_up ? height - 1 - row : row) * size_t(width) + size_t(x)] = palette[index];
            x++;
        };
        while (at + 1 < size && row < height) {
            const uint8_t count = data[at], value = data[at + 1];
            at += 2;
            if (count) {
                for (int i = 0; i < count; i++)
                    put(value);
            } else if (value == 0) {
                x = 0;
                row++;
            } else if (value == 1) {
                break;
            } else if (value == 2) {
                if (at + 1 >= size)
                    break;
                x += data[at];
                row += data[at + 1];
                at += 2;
            } else {
                for (int i = 0; i < value && at < size; i++)
                    put(data[at++]);
                at += value & 1;
            }
        }
        return true;
    }
    const size_t stride = (size_t(width) * bpp / 8 + 3) & ~size_t(3);
    if (pixels + stride * height > size) {
        error = "BMP is truncated";
        return false;
    }
    out.width = width;
    out.height = height;
    out.rgba.assign(size_t(width) * height, 0);
    out.depth.clear();
    // 32-bit: the fourth byte is alpha when any pixel uses it (remastered interface
    // pictures), else it is padding and everything is opaque.
    bool alpha = false;
    if (bpp == 32)
        for (int y = 0; y < height && !alpha; y++)
            for (int x = 0; x < width && !alpha; x++)
                alpha = data[pixels + stride * size_t(y) + size_t(x) * 4 + 3] != 0;
    for (int y = 0; y < height; y++) {
        const uint8_t *row = data + pixels + stride * size_t(bottom_up ? height - 1 - y : y);
        uint32_t *dst = &out.rgba[size_t(y) * width];
        for (int x = 0; x < width; x++) {
            if (bpp == 8) {
                dst[x] = palette[row[x]];
            } else {
                const uint8_t *p = row + x * (bpp / 8);
                const uint32_t a = alpha ? uint32_t(p[3]) << 24 : 0xff000000u;
                dst[x] = a | uint32_t(p[0]) << 16 | uint32_t(p[1]) << 8 | p[2];
            }
        }
    }
    return true;
}

} // namespace ts
