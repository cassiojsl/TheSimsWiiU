#include "render/grass.h"

#include <algorithm>
#include <map>
#include <vector>

namespace ts {

namespace {

constexpr int kSize = 64;

uint32_t hash(uint32_t x, uint32_t y, uint32_t seed)
{
    uint32_t h = x * 0x8da6b343u ^ y * 0xd8163841u ^ seed * 0xcb1ab31fu;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return h;
}

float unit(uint32_t h)
{
    return (h & 0xffffff) / float(0x1000000);
}

// `share`: that part of the blades (the first of them: a smaller share's are all in a larger one's); `fade`:
// how much of their darkness they keep (1: the lawn's).
Image make_texture(float share = 1.0f, float fade = 1.0f)
{
    // As the original's grass looks (the Legacy Collection, near zoom): a light ground with
    // short dark blades standing up in it, 4-8 pixels tall, darkest at the foot.
    Image img;
    img.width = img.height = kSize;
    std::vector<float> v(size_t(kSize) * kSize);
    for (int y = 0; y < kSize; y++)
        for (int x = 0; x < kSize; x++)
            v[size_t(y) * kSize + x] = 0.94f + 0.06f * unit(hash(x, y, 1));
    const int all = kSize * kSize / 9, count = std::clamp(int(float(all) * share + 0.5f), 0, all);
    for (int i = 0; i < count; i++) {
        const int bx = int(unit(hash(i, 0, 3)) * kSize), by = int(unit(hash(i, 0, 4)) * kSize);
        const int len = 4 + int(unit(hash(i, 0, 5)) * 5.0f);
        const float dark = 1.0f - (1.0f - (0.66f + 0.10f * unit(hash(i, 0, 6)))) * fade;
        for (int k = 0; k < len; k++) {
            const int y = (by - k + kSize) % kSize;
            const float t = float(k) / float(len);   // 0 foot, towards 1 tip
            float &px = v[size_t(y) * kSize + size_t(bx)];
            px = std::min(px, dark + (0.94f - dark) * t * t);
        }
    }
    img.rgba.resize(v.size());
    for (size_t i = 0; i < v.size(); i++) {
        const uint32_t g = uint32_t(std::clamp(v[i], 0.0f, 1.0f) * 255 + 0.5f);
        img.rgba[i] = 0xff000000u | g << 16 | g << 8 | g;
    }
    return img;
}

} // namespace

const Image &grass_texture()
{
    static const Image texture = make_texture();
    return texture;
}

namespace {

float texture_mean();

} // namespace

const Image &grass_speckle_texture()
{
    static const Image texture = [] {
        // Measured in the Legacy Collection's medium and far views (the Goths' lawn, 2026-10-26):
        // a pixel's brightness spread about 10.5 on 100, uncorrelated with its neighbours'.
        // Uniform noise of width 0.48 (0.48 / sqrt(12) = 0.14 before the lawn colour damps it:
        // measured on screen 9.9, the original 10.2-11.7).
        Image img;
        img.width = img.height = kSize;
        img.rgba.resize(size_t(kSize) * kSize);
        const float mean = texture_mean();
        for (int y = 0; y < kSize; y++)
            for (int x = 0; x < kSize; x++) {
                const float v = mean * (1.0f + 0.48f * (unit(hash(x, y, 9)) - 0.5f));
                const uint32_t g = uint32_t(std::clamp(v, 0.0f, 1.0f) * 255 + 0.5f);
                img.rgba[size_t(y) * kSize + size_t(x)] = 0xff000000u | g << 16 | g << 8 | g;
            }
        return img;
    }();
    return texture;
}

const Image &ground_near_speckle_texture()
{
    static const Image texture = [] {
        Image img;
        img.width = img.height = kSize;
        img.rgba.resize(size_t(kSize) * kSize);
        for (int y = 0; y < kSize; y++)
            for (int x = 0; x < kSize; x++) {
                // A fifth of the pixels darker, by up to an eighth: mean 0.9875.
                const float pick = unit(hash(x, y, 11)), depth = unit(hash(x, y, 12));
                const float v = pick < 0.2f ? 1.0f - 0.125f * depth : 1.0f;
                const uint32_t g = uint32_t(std::clamp(v, 0.0f, 1.0f) * 255 + 0.5f);
                img.rgba[size_t(y) * kSize + size_t(x)] = 0xff000000u | g << 16 | g << 8 | g;
            }
        return img;
    }();
    return texture;
}

namespace {

// The fewest blades' share of all: the exe's 500 of 1200 a tile (its high terrain quality's fQ2Min and fQ2Max).
constexpr float kFewestShare = 500.0f / 1200.0f;

const std::vector<Image> &blade_textures()
{
    static const std::vector<Image> all = [] {
        std::vector<Image> out;
        out.reserve(size_t(kGrassDensities) * kGrassStrengths);
        for (int d = 0; d < kGrassDensities; d++)
            for (int s = 0; s < kGrassStrengths; s++)
                out.push_back(make_texture(kFewestShare + (1.0f - kFewestShare) * float(d) / float(kGrassDensities - 1), 1.0f - 0.2f * float(s)));
        return out;
    }();
    return all;
}

} // namespace

const Image &grass_blades_texture(int density, int strength)
{
    density = std::clamp(density, 0, kGrassDensities - 1);
    strength = std::clamp(strength, 0, kGrassStrengths - 1);
    if (density == kGrassDensities - 1 && strength == 0)
        return grass_texture();
    return blade_textures()[size_t(density) * kGrassStrengths + size_t(strength)];
}

int grass_density_level(float grass_value)
{
    // (As the original: at fGrassHighDensityValue, 85, and over the most; at fGrassLowDensityValue, -73, and
    // under the fewest; between, by the value.)
    const float t = std::clamp((grass_value + 73.0f) / (85.0f + 73.0f), 0.0f, 1.0f);
    return std::clamp(int(t * float(kGrassDensities - 1) + 0.5f), 0, kGrassDensities - 1);
}

int grass_strength_level(float grass_value, const GroundStyle &style)
{
    // The blades are the ground's dark colour on its light one: where the two are close (sand, Magic Town's
    // dirt) they are faint. By the pair's brightnesses at the ramp's position: the lawn's (the dark 0.37 of
    // the light) the texture's own blades, 0.73 of the ground at the foot; a pair at 0.86 (sand: a fifth of the
    // pixels up to an eighth darker, measured 2026-10-31) the faintest, 0.89. A lawn's lush half keeps its
    // own, as calibrated.
    const float f = std::clamp((grass_value + 128.0f) / 255.0f, 0.0f, 1.0f);
    if (style.green && f >= 0.5f)
        return 0;
    auto lum = [](uint32_t a, uint32_t b, float f) {
        float out = 0;
        static const float kWeight[3] = { 0.30f, 0.59f, 0.11f };
        for (int c = 0; c < 3; c++) {
            const int shift = 16 - 8 * c;
            const float wa = float(a >> shift & 0xff), wb = float(b >> shift & 0xff);
            out += kWeight[c] * (wa + (wb - wa) * f);
        }
        return out;
    };
    const float light = lum(style.worn_light, style.lush_light, f), dark = lum(style.worn_dark, style.lush_dark, f);
    const float ratio = light > 0 ? dark / light : 1.0f;
    const float foot = std::clamp(0.73f + 0.347f * (ratio - 0.37f), 0.71f, 0.90f);
    return std::clamp(int((foot - 0.71f) / 0.058f + 0.5f), 0, kGrassStrengths - 1);
}

namespace {

// (The spread of a uniform noise is its width over the square root of 12: these give 7.5% to 15.6%.)
constexpr float kGrainWidths[kGroundGrains] = { 0.26f, 0.35f, 0.45f, 0.54f };

const std::vector<Image> &grain_textures()
{
    static const std::vector<Image> all = [] {
        std::vector<Image> out;
        for (int level = 0; level < kGroundGrains; level++) {
            Image img;
            img.width = img.height = kSize;
            img.rgba.resize(size_t(kSize) * kSize);
            for (int y = 0; y < kSize; y++)
                for (int x = 0; x < kSize; x++) {
                    // (Its brightest pixel white, none of the noise cut off; the tint divides by the mean.)
                    const float w = kGrainWidths[level];
                    const float v = (1.0f + w * (unit(hash(x, y, 13)) - 0.5f)) / (1.0f + w / 2.0f);
                    const uint32_t g = uint32_t(std::clamp(v, 0.0f, 1.0f) * 255 + 0.5f);
                    img.rgba[size_t(y) * kSize + size_t(x)] = 0xff000000u | g << 16 | g << 8 | g;
                }
            out.push_back(std::move(img));
        }
        return out;
    }();
    return all;
}

float pair_ratio(float grass_value, const GroundStyle &style)   // the dark colour's brightness over the light's, at the ramp's place
{
    const float f = std::clamp((grass_value + 128.0f) / 255.0f, 0.0f, 1.0f);
    static const float kWeight[3] = { 0.30f, 0.59f, 0.11f };
    float light = 0, dark = 0;
    for (int c = 0; c < 3; c++) {
        const int shift = 16 - 8 * c;
        const float wl = float(style.worn_light >> shift & 0xff), ll = float(style.lush_light >> shift & 0xff);
        const float wd = float(style.worn_dark >> shift & 0xff), ld = float(style.lush_dark >> shift & 0xff);
        light += kWeight[c] * (wl + (ll - wl) * f);
        dark += kWeight[c] * (wd + (ld - wd) * f);
    }
    return light > 0 ? dark / light : 1.0f;
}

} // namespace

const Image &ground_grain_texture(int level)
{
    return grain_textures()[size_t(std::clamp(level, 0, kGroundGrains - 1))];
}

int ground_grain_level(float grass_value, const GroundStyle &style)
{
    const float width = 0.2f * (1.0f - pair_ratio(grass_value, style)) * 3.4641f;   // the spread wanted, as a noise's width
    if (width < 0.2f)
        return -1;
    int best = 0;
    for (int level = 1; level < kGroundGrains; level++)
        if (std::abs(kGrainWidths[level] - width) < std::abs(kGrainWidths[best] - width))
            best = level;
    return best;
}

bool is_grass_texture(const Image *image)
{
    if (const std::vector<Image> &grains = grain_textures(); image >= grains.data() && image < grains.data() + grains.size())
        return true;
    if (image == &grass_texture() || image == &grass_speckle_texture() || image == &ground_near_speckle_texture() ||
        image == &ground_speckle_texture())
        return true;
    const std::vector<Image> &blades = blade_textures();
    return image >= blades.data() && image < blades.data() + blades.size();
}

namespace {

float image_mean(const Image &t)
{
    static std::map<const Image *, float> means;   // (the ground's few textures, static ones)
    auto it = means.find(&t);
    if (it != means.end())
        return it->second;
    double sum = 0;
    for (uint32_t p : t.rgba)
        sum += double(p & 0xff) / 255.0;
    return means[&t] = float(sum / double(std::max<size_t>(1, t.rgba.size())));
}

float texture_mean()
{
    return image_mean(grass_texture());
}

} // namespace

const Image &grass_fringe_texture()
{
    static const Image texture = [] {
        constexpr int kH = 6;
        Image img;
        img.width = kSize;
        img.height = kH;
        img.rgba.assign(size_t(kSize) * kH, 0);
        for (int x = 0; x < kSize; x++) {
            // Every column a blade, from 1 to 6 pixels tall, as the original's ragged edge.
            const int h = 1 + int(unit(hash(x, 0, 7)) * float(kH));
            const float dark = 0.66f + 0.10f * unit(hash(x, 0, 8));
            for (int k = 0; k < h; k++) {
                const float t = float(k) / float(kH);
                const uint32_t g = uint32_t(std::clamp(dark + (0.94f - dark) * t * t, 0.0f, 1.0f) * 255 + 0.5f);
                img.rgba[size_t(kH - 1 - k) * kSize + size_t(x)] = 0xff000000u | g << 16 | g << 8 | g;
            }
        }
        return img;
    }();
    return texture;
}

const GroundStyle &ground_style(int house)
{
    // The original's palettes, chosen by house number in
    // its lot loader. Checked against the lots' own thumbnails (2026-10-31): 40 white, 46 and
    // 28 sand, 90 dark green, 95 dirt brown, 99 white with a dark blue rim where its edge
    // tiles are -128.
    static const GroundStyle grass = { 0x50743b, 0x0e3508, 0x9d7541, 0x513c12, true, true };
    static const GroundStyle beach = { 0x50743b, 0x0e3508, 0xdcd2aa, 0xbdb38b, true, true, false };
    static const GroundStyle snow = { 0xe6f0ff, 0xa1b4d2, 0x9d7541, 0x513c12, false, false };
    static const GroundStyle magic = { 0x505c48, 0x0e180a, 0x5a482b, 0x47460f, true, false };
    static const GroundStyle magic_fair = { 0x907a38, 0x683c20, 0xb47832, 0x502819, true, false };
    static const GroundStyle clouds = { 0xe6f0ff, 0xa1b4d2, 0x14148c, 0x14148c, false, false };
    if (house == 28 || house == 29 || (house >= 46 && house <= 48))   // Downtown's and Vacation Island's beaches
        return beach;
    if (house >= 40 && house <= 42)   // Vacation Island's mountain
        return snow;
    if (house == 95 || house == 96)
        return magic_fair;
    if (house >= 90 && house <= 94)
        return magic;
    if (house == 99)
        return clouds;
    return grass;
}

uint32_t ground_near_tint(float grass_value, const GroundStyle &style)
{
    // The light colour of the ramp's position (the texture carries the darker fifth), at 0.98:
    // the original's snow on screen is 220, 232, 251 for a light colour of 230, 240, 255.
    const float f = std::clamp((grass_value + 128.0f) / 255.0f, 0.0f, 1.0f);
    uint32_t out = 0xff000000u;
    for (int c = 0; c < 3; c++) {
        const int shift = 16 - 8 * c;   // 0xRRGGBB
        const float ll = float(style.lush_light >> shift & 0xff), wl = float(style.worn_light >> shift & 0xff);
        const float v = (wl + (ll - wl) * f) * 0.98f / 0.9875f;
        out |= uint32_t(std::clamp(int(v + 0.5f), 0, 255)) << (8 * c);
    }
    return out;
}

const Image &ground_speckle_texture()
{
    static const Image texture = [] {
        // Uniform noise of width 0.22 (a spread of 6%): the original's snow at the far zoom
        // measures 213, 227, 245 with a spread of 10-12, the medium's 6-13 (2026-10-31).
        Image img;
        img.width = img.height = kSize;
        img.rgba.resize(size_t(kSize) * kSize);
        for (int y = 0; y < kSize; y++)
            for (int x = 0; x < kSize; x++) {
                const float v = 1.0f + 0.22f * (unit(hash(x, y, 13)) - 0.5f);
                const uint32_t g = uint32_t(std::clamp(v, 0.0f, 1.0f) * 255 + 0.5f);
                img.rgba[size_t(y) * kSize + size_t(x)] = 0xff000000u | g << 16 | g << 8 | g;
            }
        return img;
    }();
    return texture;
}

uint32_t grass_tint(float grass_value, const GroundStyle &style, const Image &texture)
{
    // The ramp's position: -128 worn, 127 lush. Divided by the texture's average brightness so
    // the product lands on the colour.
    const float f = std::clamp((grass_value + 128.0f) / 255.0f, 0.0f, 1.0f);
    const float mean = image_mean(texture);
    // A lawn (the lush half of a green style): each end a speckle of its light and dark colours,
    // about 58% light in the thumbnails, and the Legacy's lawn on screen 1.15x the thumbnail's
    // (the Goths' lawn 2026-10-26: about 80, 102, 47, where the tiles are 0..95 and the
    // thumbnail has 68, 96, 38). Anything else (snow, sand, Magic Town's grounds): the light
    // colour less 0.22 of the way to the dark, which is where the original's snow measures on
    // screen at the near, medium and far zooms (2026-10-31; the same rule gives the lawn's green
    // and blue, only its red comes out lower than the Legacy shows, hence the lawn's own path).
    const bool lawn = style.green && f >= 0.5f;
    uint32_t out = 0xff000000u;
    for (int c = 0; c < 3; c++) {
        const int shift = 16 - 8 * c;   // 0xRRGGBB
        const float ll = float(style.lush_light >> shift & 0xff), ld = float(style.lush_dark >> shift & 0xff);
        const float wl = float(style.worn_light >> shift & 0xff), wd = float(style.worn_dark >> shift & 0xff);
        const float light = wl + (ll - wl) * f, dark = wd + (ld - wd) * f;
        const float v = lawn ? (0.58f * light + 0.42f * dark) * 1.15f / mean : (light - 0.22f * (light - dark)) / mean;
        out |= uint32_t(std::clamp(int(v + 0.5f), 0, 255)) << (8 * c);
    }
    return out;
}

} // namespace ts
