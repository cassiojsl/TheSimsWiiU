#include "ui/ui_art.h"
#include "core/memory_kind.h"

#include <cctype>
#include <cstdio>
#include <algorithm>
#include <cmath>
#include <fstream>

#include "core/bmp.h"
#include "files/install.h"

namespace ts {

namespace {

// Some of the neighbourhood's buttons (Create-A-Sim's Cancel and Done, the family screens')
// come on a solid surround with a dark drop shadow instead of the clear magenta: on our
// background it showed as a box round each button. The surround reached from the picture's
// edge goes: the edge's own colour clear, the same hue darker (its shadow) a see-through
// shadow. The button itself, another hue (or brighter), stops it.
void clear_surround(Image &img)
{
    const int w = img.width, h = img.height;
    auto ch = [](uint32_t px, int c) { return int((px >> (8 * c)) & 0xff); };
    std::vector<int> edge_g, edge_b;
    for (int i = 0; i < w * h; i++)
        if (i < w || i >= w * (h - 1) || i % w == 0 || i % w == w - 1) {
            edge_g.push_back(ch(img.rgba[size_t(i)], 1));
            edge_b.push_back(ch(img.rgba[size_t(i)], 2));
        }
    auto median = [](std::vector<int> &v) {
        std::nth_element(v.begin(), v.begin() + std::ptrdiff_t(v.size() / 2), v.end());
        return v[v.size() / 2];
    };
    const int eb = std::max(1, median(edge_b));
    const float hue = float(median(edge_g)) / float(eb);
    std::vector<uint8_t> seen(size_t(w) * size_t(h), 0);
    std::vector<int> todo;
    for (int x = 0; x < w; x++)
        todo.insert(todo.end(), { x, x + (h - 1) * w });
    for (int y = 0; y < h; y++)
        todo.insert(todo.end(), { y * w, y * w + w - 1 });
    while (!todo.empty()) {
        const int i = todo.back();
        todo.pop_back();
        if (seen[size_t(i)])
            continue;
        seen[size_t(i)] = 1;
        uint32_t &px = img.rgba[size_t(i)];
        const int g = ch(px, 1), b = ch(px, 2);
        if (px != 0 && (b < 30 || b > eb + 12 || std::fabs(float(g) / float(b) - hue) > 0.08f))
            continue;
        px = px == 0 || b >= eb - 15 ? 0u : uint32_t(255 * (eb - b) / eb) << 24;
        const int x = i % w, y = i / w;
        if (x > 0)
            todo.push_back(i - 1);
        if (x < w - 1)
            todo.push_back(i + 1);
        if (y > 0)
            todo.push_back(i - w);
        if (y < h - 1)
            todo.push_back(i + w);
    }
}

} // namespace

const std::vector<Image> &UiArt::button(const std::string &name, int states)
{
    MemScope scope(MemKind::Interface);   // (counted as the interface's on the Vita: core/memory_kind.h)
    auto it = buttons_.find(name);
    if (it != buttons_.end())
        return it->second;
    std::vector<Image> &out = buttons_[name];
    const std::string far = game_ + "/UIGraphics/UIGraphics.far";
    std::string err;
    if (!opened_) {
        opened_ = true;
        read_far_manifest(far, far_, err);
    }
    // The archive's names use backslashes ("cpanel\Buttons\people.bmp").
    std::string stored = name;
    for (char &c : stored)
        if (c == '/')
            c = '\\';
    const FarEntry *e = far_.find(stored);
    if (!e)
        e = far_.find(name);
    if (!e)
        return out;
    std::lock_guard<std::mutex> card(card_mutex());   // (one thread on the card at a time: the Vita's fd layer, 2026-11-05)
    std::ifstream f(far, std::ios::binary);
    std::vector<uint8_t> bytes(e->size);
    if (!f.seekg(e->offset) || !f.read(reinterpret_cast<char *>(bytes.data()), std::streamsize(bytes.size())))
        return out;
    Image whole;
    const bool tga = name.size() > 4 && name.compare(name.size() - 4, 4, ".tga") == 0;
    if (tga) {   // uncompressed, 32 bits (the mist and shadow pictures), their alpha kept
        if (bytes.size() < 18 || bytes[2] != 2 || bytes[16] != 32)
            return out;
        const size_t base = 18 + size_t(bytes[0]);
        const int tw = bytes[12] | bytes[13] << 8, th = bytes[14] | bytes[15] << 8;
        if (bytes.size() < base + size_t(tw) * size_t(th) * 4)
            return out;
        const bool top_first = bytes[17] & 0x20;
        whole.width = tw;
        whole.height = th;
        whole.rgba.resize(size_t(tw) * size_t(th));
        for (int y = 0; y < th; y++) {
            const uint8_t *row = bytes.data() + base + size_t(top_first ? y : th - 1 - y) * size_t(tw) * 4;
            for (int x = 0; x < tw; x++)
                whole.rgba[size_t(y) * size_t(tw) + size_t(x)] = uint32_t(row[x * 4 + 2]) | uint32_t(row[x * 4 + 1]) << 8 |
                                                                 uint32_t(row[x * 4]) << 16 | uint32_t(row[x * 4 + 3]) << 24;
        }
    } else if (!decode_bmp(bytes.data(), bytes.size(), whole, err) || whole.width < states)
        return out;
    for (uint32_t &px : whole.rgba)   // magenta is the clear colour
        if ((px & 0x00ffffffu) == 0x00ff00ffu)
            px = 0;
    if (states > 1 && whole.rgba[0] != 0)
        clear_surround(whole);
    const int w = whole.width / states;
    for (int s = 0; s < states; s++) {
        Image part;
        part.width = w;
        part.height = whole.height;
        part.rgba.resize(size_t(w) * size_t(whole.height));
        for (int y = 0; y < whole.height; y++)
            for (int x = 0; x < w; x++)
                part.rgba[size_t(y) * size_t(w) + size_t(x)] = whole.rgba[size_t(y) * size_t(whole.width) + size_t(s * w + x)];
        out.push_back(std::move(part));
    }
    return out;
}

void UiArt::forget(const std::string &name)
{
    buttons_.erase(name);
    recent_.clear();
    for (auto it = sized_.begin(); it != sized_.end();)
        it = std::get<0>(it->first) == name ? sized_.erase(it) : std::next(it);
    for (auto it = fitted_.begin(); it != fitted_.end();)
        it = std::get<0>(it->first) == name ? fitted_.erase(it) : std::next(it);
}

bool UiArt::read_entry(const std::string &name, std::vector<uint8_t> &bytes)
{
    const std::string far = game_ + "/UIGraphics/UIGraphics.far";
    std::string err;
    if (!opened_) {
        opened_ = true;
        read_far_manifest(far, far_, err);
    }
    std::string stored = name;
    for (char &c : stored)
        if (c == '/')
            c = '\\';
    const FarEntry *e = far_.find(stored);
    if (!e)
        e = far_.find(name);
    if (!e)
        return false;
    std::lock_guard<std::mutex> card(card_mutex());   // (one thread on the card at a time: the Vita's fd layer, 2026-11-05)
    std::ifstream f(far, std::ios::binary);
    bytes.resize(e->size);
    return f.seekg(e->offset) && f.read(reinterpret_cast<char *>(bytes.data()), std::streamsize(bytes.size()));
}

int UiArt::preload_cursors()
{
    std::vector<uint8_t> unused;
    read_entry("Shared/cursors/Arrow.cur", unused);   // (the archive's list read)
    std::vector<std::string> names;
    for (const FarEntry &e : far_.entries) {
        std::string n = e.name;
        for (char &c : n)
            c = c == '\\' ? '/' : c;
        std::string lower = n;
        for (char &c : lower)
            c = char(std::tolower(uint8_t(c)));
        const std::string prefix = "shared/cursors/";
        if (lower.compare(0, prefix.size(), prefix) == 0 && lower.size() > prefix.size() + 4 &&
            lower.compare(lower.size() - 4, 4, ".cur") == 0)
            names.push_back(n.substr(prefix.size(), n.size() - prefix.size() - 4));
    }
    int read = 0;
    for (const std::string &n : names)
        read += cursor(n) != nullptr;
    std::printf("cursors: %d of %d read\n", read, int(names.size()));
    return read;
}

const UiArt::Cursor *UiArt::cursor(const std::string &name)
{
    MemScope scope(MemKind::Interface);
    auto it = cursors_.find(name);
    if (it != cursors_.end()) {
        if (it->second.image.width)
            return &it->second;
        // Not read: tried again now and then, a few times (a read that failed while a lot was opening, the
        // card busy, left the pointer the plain cross for good: the user, 2026-12-20, "o cursor fica no
        // formato de cruz" on the first lot).
        if (it->second.tries >= 8 || ++it->second.wait < 30)
            return nullptr;
        it->second.wait = 0;
    }
    Cursor &out = cursors_[name];
    out.tries++;
    std::vector<uint8_t> b;
    if (!read_entry("Shared/cursors/" + name + ".cur", b) || b.size() < 22 + 40) {
        std::printf("cursor %s: not read (try %d)\n", name.c_str(), out.tries);
        return nullptr;
    }
    auto u16 = [&](size_t o) { return uint32_t(b[o] | b[o + 1] << 8); };
    auto u32 = [&](size_t o) { return u16(o) | u16(o + 2) << 16; };
    // ICONDIR (6), then the first entry: width, height, colours, -, hot x, hot y, size, offset.
    const int hot_x = int(u16(10)), hot_y = int(u16(12));
    const size_t at = u32(18);
    if (at + 40 > b.size())
        return nullptr;
    const int w = int(u32(at + 4)), h = int(u32(at + 8)) / 2;   // the height counts the mask too
    const int bits = int(u16(at + 14));
    if (w <= 0 || h <= 0 || w > 64 || h > 64 || (bits != 1 && bits != 4 && bits != 8))
        return nullptr;
    const size_t colours = size_t(1) << bits;
    const size_t pal = at + u32(at);
    const size_t xor_at = pal + colours * 4;
    const size_t xor_row = size_t(((w * bits + 31) / 32) * 4), and_row = size_t(((w + 31) / 32) * 4);
    const size_t and_at = xor_at + xor_row * size_t(h);
    if (and_at + and_row * size_t(h) > b.size())
        return nullptr;
    out.image.width = w;
    out.image.height = h;
    out.image.rgba.assign(size_t(w) * size_t(h), 0);
    for (int y = 0; y < h; y++) {
        const size_t row = size_t(h - 1 - y);   // bottom up
        for (int x = 0; x < w; x++) {
            const bool clear = (b[and_at + row * and_row + size_t(x / 8)] >> (7 - x % 8)) & 1;
            const size_t bit = size_t(x) * size_t(bits);
            const uint8_t byte = b[xor_at + row * xor_row + bit / 8];
            const uint32_t index = (byte >> (8 - bits - bit % 8)) & ((1u << bits) - 1);
            const size_t p = pal + index * 4;
            const uint32_t rgb = uint32_t(b[p + 2]) | uint32_t(b[p + 1]) << 8 | uint32_t(b[p]) << 16;
            if (clear)   // mask set: clear, or (with colour) the screen inverted: drawn black here
                out.image.rgba[size_t(y) * size_t(w) + size_t(x)] = rgb ? 0xff000000u : 0;
            else
                out.image.rgba[size_t(y) * size_t(w) + size_t(x)] = 0xff000000u | rgb;
        }
    }
    out.hot_x = hot_x;
    out.hot_y = hot_y;
    return &out;
}

namespace {

// Catmull-Rom cubic weight.
float cubic(float t)
{
    t = std::fabs(t);
    if (t < 1)
        return 1.5f * t * t * t - 2.5f * t * t + 1;
    if (t < 2)
        return -0.5f * t * t * t + 2.5f * t * t - 4 * t + 2;
    return 0;
}

// `src` resampled to w x h, bicubic on premultiplied colour (clear pixels don't bleed
// their colour into the edges).
Image resample(const Image &src, int w, int h)
{
    Image out;
    out.width = w;
    out.height = h;
    out.rgba.assign(size_t(w) * size_t(h), 0);
    const float sx = float(src.width) / float(w), sy = float(src.height) / float(h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const float fx = (float(x) + 0.5f) * sx - 0.5f, fy = (float(y) + 0.5f) * sy - 0.5f;
            const int ix = int(std::floor(fx)), iy = int(std::floor(fy));
            float acc[4] = {}, total = 0;
            for (int j = -1; j <= 2; j++)
                for (int i = -1; i <= 2; i++) {
                    const int px = std::clamp(ix + i, 0, src.width - 1), py = std::clamp(iy + j, 0, src.height - 1);
                    const float wgt = cubic(fx - float(ix + i)) * cubic(fy - float(iy + j));
                    const uint32_t c = src.rgba[size_t(py) * size_t(src.width) + size_t(px)];
                    const float a = float(c >> 24) / 255.0f;
                    acc[0] += wgt * float(c & 0xff) * a;
                    acc[1] += wgt * float((c >> 8) & 0xff) * a;
                    acc[2] += wgt * float((c >> 16) & 0xff) * a;
                    acc[3] += wgt * a;
                    total += wgt;
                }
            const float a = std::clamp(acc[3] / total, 0.0f, 1.0f);
            if (a <= 0.004f)
                continue;
            auto ch = [&](float v) { return uint32_t(std::clamp(v / total / a, 0.0f, 255.0f) + 0.5f); };
            out.rgba[size_t(y) * size_t(w) + size_t(x)] =
                ch(acc[0]) | ch(acc[1]) << 8 | ch(acc[2]) << 16 | uint32_t(a * 255 + 0.5f) << 24;
        }
    return out;
}

} // namespace

const Image *UiArt::button_sized(const char *name, int state, int size, int states)
{
    for (const SizedRecent &r : recent_)
        if (r.state == state && r.size == size && *r.name == name)
            return r.image;
    return button_sized(std::string(name), state, size, states);
}

const Image *UiArt::button_sized(const std::string &name, int state, int size, int states)
{
    for (const SizedRecent &r : recent_)
        if (r.state == state && r.size == size && *r.name == name)
            return r.image;
    const Image *made = button_sized_made(name, state, size, states);
    if (recent_.size() >= 48)
        recent_.clear();
    const auto it = sized_.find(std::make_tuple(name, state, size));   // (there now, readable or not)
    if (it != sized_.end())
        recent_.push_back({ &std::get<0>(it->first), state, size, made });
    return made;
}

const Image *UiArt::button_sized_made(const std::string &name, int state, int size, int states)
{
    const auto key = std::make_tuple(name, state, size);
    auto it = sized_.find(key);
    if (it != sized_.end())
        return it->second.width ? &it->second : nullptr;
    Image &out = sized_[key];
    // A remastered copy first: "<base name>_<state + 1>.bmp" in remaster_dir.
    if (!remaster_dir.empty()) {
        std::string base = name.substr(name.find_last_of("/\\") + 1);
        base = base.substr(0, base.find_last_of('.'));
        std::vector<uint8_t> bytes;
        Image big;
        std::string err;
        if (read_file(remaster_dir + "/" + base + "_" + std::to_string(state + 1) + ".bmp", bytes) &&
            decode_bmp(bytes.data(), bytes.size(), big, err) && big.height > 0) {
            // Halved (2x2 averages, premultiplied) to under twice the size first: the
            // cubic alone would alias shrinking a large picture.
            while (big.height >= size * 2 && big.width >= 2) {
                Image half;
                half.width = big.width / 2;
                half.height = big.height / 2;
                half.rgba.resize(size_t(half.width) * size_t(half.height));
                for (int y = 0; y < half.height; y++)
                    for (int x = 0; x < half.width; x++) {
                        float c[4] = {};
                        for (int j = 0; j < 2; j++)
                            for (int i = 0; i < 2; i++) {
                                const uint32_t p = big.rgba[size_t(2 * y + j) * size_t(big.width) + size_t(2 * x + i)];
                                const float a = float(p >> 24) / 255.0f;
                                c[0] += float(p & 0xff) * a;
                                c[1] += float((p >> 8) & 0xff) * a;
                                c[2] += float((p >> 16) & 0xff) * a;
                                c[3] += a;
                            }
                        uint32_t v = 0;
                        if (c[3] > 0)
                            v = uint32_t(c[0] / c[3] + 0.5f) | uint32_t(c[1] / c[3] + 0.5f) << 8 |
                                uint32_t(c[2] / c[3] + 0.5f) << 16 | uint32_t(c[3] / 4 * 255 + 0.5f) << 24;
                        half.rgba[size_t(y) * size_t(half.width) + size_t(x)] = v;
                    }
                big = std::move(half);
            }
            out = big.height == size ? big : resample(big, std::max(1, big.width * size / big.height), size);
            return &out;
        }
    }
    const auto &all = button(name, states);
    if (size_t(state) >= all.size())
        return nullptr;
    const Image &one = all[size_t(state)];
    out = one.height == size ? one : resample(one, std::max(1, one.width * size / one.height), size);
    return &out;
}

const Image *UiArt::button_fit(const std::string &name, int state, int w, int h, int states)
{
    const auto key = std::make_tuple(name, state, w, h);
    auto it = fitted_.find(key);
    if (it != fitted_.end())
        return it->second.width ? &it->second : nullptr;
    Image &out = fitted_[key];
    const auto &all = button(name, states);
    if (size_t(state) >= all.size())
        return nullptr;
    out = fit_image(all[size_t(state)], w, h);
    return &out;
}

Image resample_image(const Image &src, int w, int h)
{
    return resample(src, w, h);
}

Image halve_image(const Image &src)
{
    Image half;
    half.width = std::max(1, src.width / 2);
    half.height = std::max(1, src.height / 2);
    half.rgba.assign(size_t(half.width) * size_t(half.height), 0);
    for (int y = 0; y < half.height; y++)
        for (int x = 0; x < half.width; x++) {
            uint32_t r = 0, g = 0, b = 0, a = 0;
            for (int j = 0; j < 2; j++)
                for (int i = 0; i < 2; i++) {
                    const int sx = std::min(2 * x + i, src.width - 1), sy = std::min(2 * y + j, src.height - 1);
                    const uint32_t p = src.rgba[size_t(sy) * size_t(src.width) + size_t(sx)];
                    const uint32_t pa = p >> 24;
                    r += (p & 0xff) * pa;
                    g += ((p >> 8) & 0xff) * pa;
                    b += ((p >> 16) & 0xff) * pa;
                    a += pa;
                }
            if (a == 0)
                continue;
            half.rgba[size_t(y) * size_t(half.width) + size_t(x)] =
                (r + a / 2) / a | ((g + a / 2) / a) << 8 | ((b + a / 2) / a) << 16 | ((a + 2) / 4) << 24;
        }
    return half;
}

Image fit_image(const Image &src, int w, int h)
{
    Image out;
    // The ends keep their shape (cut at a third of the height each side), the middle stretches.
    const Image tall = resample(src, std::max(1, src.width * h / std::max(1, src.height)), h);
    const int cap = std::min(tall.width / 2, h * 2 / 3);
    out.width = std::max(w, 2 * cap);
    out.height = h;
    out.rgba.assign(size_t(out.width) * size_t(h), 0);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < out.width; x++) {
            int sx;
            if (x < cap)
                sx = x;
            else if (x >= out.width - cap)
                sx = tall.width - (out.width - x);
            else
                sx = cap + (x - cap) * std::max(1, tall.width - 2 * cap) / std::max(1, out.width - 2 * cap);
            out.rgba[size_t(y) * size_t(out.width) + size_t(x)] = tall.rgba[size_t(y) * size_t(tall.width) + size_t(sx)];
        }
    return out;
}

} // namespace ts
