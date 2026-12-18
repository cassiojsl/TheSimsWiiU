#include "ui/buttons.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <tuple>

#include "ui/text.h"

namespace ts {

namespace {

constexpr int kSize = 22;     // a round button's picture, a little taller than the text
constexpr int kGap = 3;       // between a picture and what follows
constexpr uint32_t kBlack = 0xff101010u, kRim = 0xff707070u, kWhite = 0xffffffffu, kGrey = 0xff4c4c4c;

// What a point (unit square, 0-1 across and down) is: 0 outside, else a colour.
using Shape = std::function<uint32_t(float x, float y)>;

// An image of `w` x `h` pixels from a shape, 4x4 samples a pixel for smooth edges.
// (`ux0` .. `uy1`: a rectangle of pixels the caller knows to be all alike, every sample of each the same: one of
// them is sampled and the rest take its value. A box's inside: sampled whole, a label's box of a new width was
// 217,000 calls of its shape, 69 to 137 ms of the Vita's in the frame its words first showed.)
Image render(int w, int h, const Shape &shape, int ux0 = 0, int uy0 = 0, int ux1 = 0, int uy1 = 0)
{
    Image img;
    img.width = w;
    img.height = h;
    img.rgba.assign(size_t(w) * size_t(h), 0);
    bool alike_known = false;
    uint32_t alike = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const bool in_alike = x >= ux0 && x < ux1 && y >= uy0 && y < uy1;
            if (in_alike && alike_known) {
                img.rgba[size_t(y) * size_t(w) + size_t(x)] = alike;
                continue;
            }
            if (in_alike)
                alike_known = true;   // (this one sampled below: `alike` is what it comes to, nothing if it is clear)
            float r = 0, g = 0, b = 0, a = 0, opacity = 0;
            for (int sy = 0; sy < 4; sy++)
                for (int sx = 0; sx < 4; sx++) {
                    const uint32_t c = shape((float(x) + (float(sx) + 0.5f) / 4) / float(w),
                                             (float(y) + (float(sy) + 0.5f) / 4) / float(h));
                    if (!c)
                        continue;
                    r += float(c & 0xff);
                    g += float((c >> 8) & 0xff);
                    b += float((c >> 16) & 0xff);
                    a += 1;
                    opacity += float(c >> 24) / 255.0f;
                }
            if (a == 0)
                continue;
            // The colour averaged over the covered samples; alpha is the coverage times
            // the colours' own (a see-through panel stays see-through).
            img.rgba[size_t(y) * size_t(w) + size_t(x)] = uint32_t(r / a) | uint32_t(g / a) << 8 |
                                                         uint32_t(b / a) << 16 | uint32_t(opacity / 16 * 255) << 24;
            if (in_alike)
                alike = img.rgba[size_t(y) * size_t(w) + size_t(x)];
        }
    return img;
}

float distance_to_segment(float px, float py, float ax, float ay, float bx, float by)
{
    const float dx = bx - ax, dy = by - ay;
    const float t = std::clamp(((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy), 0.0f, 1.0f);
    return std::hypot(px - ax - t * dx, py - ay - t * dy);
}

// A round button: black with a grey rim, `symbol` (true where white) on it.
Shape round(std::function<bool(float, float)> symbol)
{
    return [symbol](float x, float y) -> uint32_t {
        const float d = std::hypot(x - 0.5f, y - 0.5f);
        if (d > 0.49f)
            return 0;
        if (symbol(x, y))
            return kWhite;
        return d > 0.43f ? kRim : kBlack;
    };
}

constexpr float kStroke = 0.055f;   // half the width of a symbol's lines

bool cross(float x, float y)
{
    return distance_to_segment(x, y, 0.28f, 0.28f, 0.72f, 0.72f) < kStroke ||
           distance_to_segment(x, y, 0.72f, 0.28f, 0.28f, 0.72f) < kStroke;
}

bool circle(float x, float y)
{
    return std::fabs(std::hypot(x - 0.5f, y - 0.5f) - 0.22f) < kStroke;
}

bool square(float x, float y)
{
    const float d = std::max(std::fabs(x - 0.5f), std::fabs(y - 0.5f));
    return std::fabs(d - 0.2f) < kStroke;
}

bool triangle(float x, float y)
{
    const float top = 0.25f, base = 0.67f, half = 0.25f;
    return distance_to_segment(x, y, 0.5f, top, 0.5f + half, base) < kStroke ||
           distance_to_segment(x, y, 0.5f + half, base, 0.5f - half, base) < kStroke ||
           distance_to_segment(x, y, 0.5f - half, base, 0.5f, top) < kStroke;
}

// The D-pad: a black cross with a grey rim; the arms in `lit` (up, down, left,
// right) carry a white arrow, the others a grey one.
Shape dpad(bool up, bool down, bool left, bool right)
{
    return [=](float x, float y) -> uint32_t {
        const float ax = std::fabs(x - 0.5f), ay = std::fabs(y - 0.5f);
        const float arm = 0.17f, reach = 0.49f;
        const bool in = (ax < arm && ay < reach) || (ay < arm && ax < reach);
        if (!in)
            return 0;
        const bool edge = (ax < arm && ay < reach && (ax > arm - 0.06f || ay > reach - 0.06f) && !(ay < arm)) ||
                          (ay < arm && ax < reach && (ay > arm - 0.06f || ax > reach - 0.06f) && !(ax < arm));
        // Arrows: small triangles pointing out along each arm.
        auto arrow = [&](float along, float across) {   // along: 0 at the centre, out to the tip
            return along > 0.22f && along < 0.40f && std::fabs(across) < (0.40f - along) * 0.75f;
        };
        if (arrow(0.5f - y, x - 0.5f))
            return up ? kWhite : kGrey;
        if (arrow(y - 0.5f, x - 0.5f))
            return down ? kWhite : kGrey;
        if (arrow(0.5f - x, y - 0.5f))
            return left ? kWhite : kGrey;
        if (arrow(x - 0.5f, y - 0.5f))
            return right ? kWhite : kGrey;
        return edge ? kRim : kBlack;
    };
}

// A stick: a black disc with a grey rim and a grey ring for its dished top; the
// caller writes L or R in it.
uint32_t stick(float x, float y)
{
    const float d = std::hypot(x - 0.5f, y - 0.5f);
    if (d > 0.49f)
        return 0;
    if (d > 0.43f || std::fabs(d - 0.36f) < 0.025f)
        return kRim;
    return kBlack;
}

// A face button for a letter (the Wii U's A, B, X, Y): a black disc with a grey rim.
uint32_t face_disc(float x, float y)
{
    const float d = std::hypot(x - 0.5f, y - 0.5f);
    if (d > 0.49f)
        return 0;
    return d > 0.43f ? kRim : kBlack;
}

// A pill for a lettered button (L, R, START, SELECT): black, grey rim.
Image pill(int w, int h)
{
    const float r = 0.5f * float(h);
    return render(w, h, [w, h, r](float u, float v) -> uint32_t {
        const float x = u * float(w), y = v * float(h);
        const float cx = std::clamp(x, r, float(w) - r);
        const float d = std::hypot(x - cx, y - r);
        if (d > r - 0.3f)
            return 0;
        return d > r - 2.0f ? kRim : kBlack;
    });
}

struct Picture {
    const Image *image = nullptr;
    std::string label;   // white letters drawn on the picture (pills, sticks)
};

// The picture for a tag, made on first use (and kept: the renderer keys its
// texture atlas by the image's address).
bool picture(const std::string &tag, Picture &out)
{
    static std::map<std::string, Image> made;
    auto make = [&](const std::string &key, const std::function<Image()> &how) -> const Image * {
        auto it = made.find(key);
        if (it == made.end())
            it = made.emplace(key, how()).first;
        return &it->second;
    };
    auto round_button = [&](bool (*symbol)(float, float)) {
        return make(tag, [&] { return render(kSize, kSize, round(symbol)); });
    };
    auto pad = [&](bool u, bool d, bool l, bool r) {
        return make(tag, [&] { return render(kSize, kSize, dpad(u, d, l, r)); });
    };
    auto lettered = [&](const std::string &label) {
        const int w = std::max(kSize + 10, ui_font().width(label) + 14);   // wide, like the shoulder buttons
        out.label = label;
        return make("pill " + std::to_string(w), [&] { return pill(w, kSize); });
    };
    out = Picture();
#if defined(__WIIU__)
    // The GamePad's buttons: lettered face buttons (SDL reads them by their letters, so Cross is
    // A, Circle B, Square X and Triangle Y), + and - for Start and Select.
    auto face = [&](const char *letter) {
        out.label = letter;
        return make("face", [&] { return render(kSize, kSize, face_disc); });
    };
    if (tag == "cross") out.image = face("A");
    else if (tag == "circle") out.image = face("B");
    else if (tag == "square") out.image = face("X");
    else if (tag == "triangle") out.image = face("Y");
    else if (tag == "start") out.image = lettered("+");
    else if (tag == "select") out.image = lettered("-");
#else
    if (false) {}
#endif
    else if (tag == "cross") out.image = round_button(cross);
    else if (tag == "circle") out.image = round_button(circle);
    else if (tag == "square") out.image = round_button(square);
    else if (tag == "triangle") out.image = round_button(triangle);
    else if (tag == "dpad") out.image = pad(true, true, true, true);
    else if (tag == "up") out.image = pad(true, false, false, false);
    else if (tag == "down") out.image = pad(false, true, false, false);
    else if (tag == "left") out.image = pad(false, false, true, false);
    else if (tag == "right") out.image = pad(false, false, false, true);
    else if (tag == "updown") out.image = pad(true, true, false, false);
    else if (tag == "leftright") out.image = pad(false, false, true, true);
    else if (tag == "lstick" || tag == "rstick") {
        out.image = make("stick", [&] { return render(kSize, kSize, stick); });
        out.label = tag == "lstick" ? "L" : "R";
    } else if (tag == "l") out.image = lettered("L");
    else if (tag == "r") out.image = lettered("R");
    else if (tag == "start") out.image = lettered("START");
    else if (tag == "select") out.image = lettered("SELECT");
    return out.image != nullptr;
}

// Walks `text`: words go to `word`, tags with a picture to `pic`.
void walk(const std::string &text, const std::function<void(const std::string &)> &word,
          const std::function<void(const Picture &)> &pic)
{
    // A '{' only where a character starts: a two-byte character's second byte can be one (Shift-JIS,
    // Big5: ui/text.h); taken for a tag's, the character was cut in two.
    auto find_open = [&](size_t from) {
        for (size_t k = from; k < text.size(); k += char_len(text, k))
            if (text[k] == '{')
                return k;
        return std::string::npos;
    };
    size_t i = 0;
    while (i < text.size()) {
        const size_t open = find_open(i);
        const size_t close = open == std::string::npos ? std::string::npos : text.find('}', open);
        Picture p;
        if (close == std::string::npos) {
            word(text.substr(i));
            return;
        }
        if (open > i)
            word(text.substr(i, open - i));
        if (picture(text.substr(open + 1, close - open - 1), p))
            pic(p);
        else
            word(text.substr(open, close - open + 1));
        i = close + 1;
    }
}

} // namespace

const Image &rounded_box(int w, int h, uint32_t fill, uint32_t edge)
{
    static std::map<std::tuple<int, int, uint32_t, uint32_t>, Image> made;
    const auto key = std::make_tuple(w, h, fill, edge);
    auto it = made.find(key);
    if (it != made.end())
        return it->second;
    const float r = std::min({ float(h) * 0.38f, float(w) / 2, 12.0f });   // corner radius, in pixels
    Image img = render(w, h, [=](float u, float v) -> uint32_t {
        const float x = u * float(w), y = v * float(h);
        const float cx = std::clamp(x, r, float(w) - r), cy = std::clamp(y, r, float(h) - r);
        const float d = std::hypot(x - cx, y - cy);
        if (d > r)
            return 0;
        const bool rim = d > r - 1.2f || x < 1.2f || y < 1.2f || x > float(w) - 1.2f || y > float(h) - 1.2f;
        return rim ? edge : fill;
    },
                       // Between the corners' columns and two rows in from the top and the bottom every sample is the
                       // fill (its distance past the corners' centres is at most r less 2): sampled once.
                       // TS_BOX_RENDER_OLD=1: every pixel sampled, as before.
                       std::getenv("TS_BOX_RENDER_OLD") ? 0 : int(std::ceil(r)) + 1, 2, std::getenv("TS_BOX_RENDER_OLD") ? 0 : w - int(std::ceil(r)) - 1,
                       h - 2);
    if (std::getenv("TS_BOX_CHECK")) {   // debug: the same picture as every pixel sampled?
        const Image whole = render(w, h, [=](float u, float v) -> uint32_t {
            const float x = u * float(w), y = v * float(h);
            const float cx = std::clamp(x, r, float(w) - r), cy = std::clamp(y, r, float(h) - r);
            const float d = std::hypot(x - cx, y - cy);
            if (d > r)
                return 0;
            const bool rim = d > r - 1.2f || x < 1.2f || y < 1.2f || x > float(w) - 1.2f || y > float(h) - 1.2f;
            return rim ? edge : fill;
        });
        size_t differ = 0;
        for (size_t i = 0; i < whole.rgba.size(); i++)
            differ += whole.rgba[i] != img.rgba[i];
        std::printf("box check: %d x %d, fill %08x edge %08x: %lu pixels differ\n", w, h, unsigned(fill), unsigned(edge), (unsigned long)differ);
    }
    return made.emplace(key, std::move(img)).first->second;
}

const Image &page_arrow(int w, int h, bool right, uint32_t fill, uint32_t edge)
{
    static std::map<std::tuple<int, int, bool, uint32_t, uint32_t>, Image> made;
    const auto key = std::make_tuple(w, h, right, fill, edge);
    auto it = made.find(key);
    if (it != made.end())
        return it->second;
    // The tip at one side's middle, the base along the other side. A point's distance inside the
    // triangle, from its nearest edge: under 1.5 pixels it's the outline, outside it's clear, and
    // the outermost half pixel is part covered.
    const float W = float(w), H = float(h), half = H / 2;
    const float len = std::sqrt(W * W + half * half);
    Image img = render(w, h, [=](float u, float v) -> uint32_t {
        const float x = right ? u * W : W - u * W, y = v * H;   // x from the base (0) to the tip (W)
        const float d_base = x - 0.5f;
        const float d_slope = ((W - x) * half - std::fabs(y - half) * W) / len;   // inside the two slopes
        const float d = std::min(d_base, d_slope);
        if (d <= -0.5f)
            return 0;
        const uint32_t colour = d < 1.5f ? edge : fill;
        const float cover = std::clamp(d + 0.5f, 0.0f, 1.0f);
        const uint32_t a = uint32_t(float(colour >> 24) * cover + 0.5f);
        return (colour & 0x00ffffffu) | a << 24;
    });
    return made.emplace(key, std::move(img)).first->second;
}

const Image &page_arrow_v(int w, int h, bool down, uint32_t fill, uint32_t edge)
{
    static std::map<std::tuple<int, int, bool, uint32_t, uint32_t>, Image> made;
    const auto key = std::make_tuple(w, h, down, fill, edge);
    auto it = made.find(key);
    if (it != made.end())
        return it->second;
    const Image &side = page_arrow(h, w, down, fill, edge);   // pointing right (down) or left (up), turned
    Image img;
    img.width = w;
    img.height = h;
    img.rgba.resize(size_t(w) * size_t(h));
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            img.rgba[size_t(y) * size_t(w) + size_t(x)] = side.rgba[size_t(x) * size_t(h) + size_t(y)];
    return made.emplace(key, std::move(img)).first->second;
}

const Image &chevron(int w, int h, int thick, bool right, uint32_t colour)
{
    static std::map<std::tuple<int, int, int, bool, uint32_t>, Image> made;
    const auto key = std::make_tuple(w, h, thick, right, colour);
    auto it = made.find(key);
    if (it != made.end())
        return it->second;
    // Two strokes from the middle of one side to the corners of the other, each a band
    // `thick` wide measured along x; the edge pixels half covered.
    Image img = render(w, h, [=](float u, float v) -> uint32_t {
        const float x = right ? u * float(w) : float(w) - u * float(w), y = v * float(h);
        const float half = float(h) / 2;
        // the stroke's x at this y: the point's distance from the tip, scaled to the width
        const float along = (half - std::fabs(y - half)) / half;   // 1 at the middle, 0 at the corners
        const float stroke_x = along * float(w - thick);
        const float d = x - stroke_x;   // inside the band when 0 <= d <= thick
        const float cover = std::clamp(std::min(d + 0.5f, float(thick) - d + 0.5f), 0.0f, 1.0f);
        if (cover <= 0)
            return 0;
        const uint32_t a = uint32_t(float(colour >> 24) * cover + 0.5f);
        return (colour & 0x00ffffffu) | a << 24;
    });
    return made.emplace(key, std::move(img)).first->second;
}

const Image &tool_icon(int which, int size, uint32_t colour)
{
    static std::map<std::tuple<int, int, uint32_t>, Image> made;
    const auto key = std::make_tuple(which, size, colour);
    auto it = made.find(key);
    if (it != made.end())
        return it->second;
    // Solid shapes in the unit square (a pixel is too few for outlines at this size): the distance to a
    // stroke from a to b, less its half width.
    auto stroke = [](float x, float y, float ax, float ay, float bx, float by, float half) {
        const float dx = bx - ax, dy = by - ay;
        const float t = std::clamp(((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy), 0.0f, 1.0f);
        return std::hypot(x - ax - t * dx, y - ay - t * dy) - half;
    };
    Image img = render(size, size, [=](float u, float v) -> uint32_t {
        float d;
        if (which == 0) {   // the pipette: a fine tip, the tube, a collar across it, the bulb
            d = stroke(u, v, 0.07f, 0.93f, 0.16f, 0.84f, 0.035f);
            d = std::min(d, stroke(u, v, 0.16f, 0.84f, 0.54f, 0.46f, 0.075f));
            d = std::min(d, stroke(u, v, 0.43f, 0.33f, 0.67f, 0.57f, 0.06f));
            d = std::min(d, stroke(u, v, 0.64f, 0.36f, 0.80f, 0.20f, 0.135f));
        } else if (which == 2) {   // a cross (the search bar's: the search ended)
            d = std::min(stroke(u, v, 0.2f, 0.2f, 0.8f, 0.8f, 0.085f), stroke(u, v, 0.8f, 0.2f, 0.2f, 0.8f, 0.085f));
        } else if (which == 3) {   // a funnel (the catalogue's sort, by room or by function): a wide top, the spout cut slanting
            const float top = 0.14f, neck = 0.50f, half_top = 0.40f, half_neck = 0.085f;
            d = 1;
            if (v >= top && v <= neck) {   // the cone, its sides straight from the top's ends to the neck's
                const float half = half_top + (half_neck - half_top) * (v - top) / (neck - top);
                d = std::fabs(u - 0.5f) - half;
            } else if (v > neck && std::fabs(u - 0.5f) <= half_neck) {   // the spout, longer on the right
                const float bottom = 0.80f + 0.08f * (u - (0.5f - half_neck)) / (2 * half_neck);
                d = v <= bottom ? -1.0f : 1.0f;
            }
        } else {            // the glass: a ring and its handle
            d = std::fabs(std::hypot(u - 0.41f, v - 0.41f) - 0.27f) - 0.065f;
            d = std::min(d, stroke(u, v, 0.64f, 0.64f, 0.90f, 0.90f, 0.075f));
        }
        return d <= 0 ? colour : 0u;
    });
    return made.emplace(key, std::move(img)).first->second;
}

const Image &soft_disc(int r, uint8_t alpha, uint32_t rgb)
{
    static std::map<std::tuple<int, uint8_t, uint32_t>, Image> made;
    const auto key = std::make_tuple(r, alpha, rgb);
    auto it = made.find(key);
    if (it != made.end())
        return it->second;
    Image img;
    img.width = img.height = 2 * r;
    img.rgba.assign(size_t(img.width) * size_t(img.height), 0);
    for (int y = 0; y < img.height; y++)
        for (int x = 0; x < img.width; x++) {
            const float d = std::hypot(float(x) + 0.5f - float(r), float(y) + 0.5f - float(r)) / float(r);
            if (d >= 1)
                continue;
            const float k = std::clamp((1 - d) / 0.3f, 0.0f, 1.0f);   // even, softening over its outer third
            img.rgba[size_t(y) * size_t(img.width) + size_t(x)] = uint32_t(float(alpha) * k) << 24 | (rgb & 0xffffffu);
        }
    return made.emplace(key, std::move(img)).first->second;
}

int rich_width(const std::string &text)
{
    return rich_width(text, ui_font());
}

int rich_width(const std::string &text, const Font &font)
{
    int w = 0;
    walk(text, [&](const std::string &s) { w += font.width(s); },
         [&](const Picture &p) { w += p.image->width + kGap; });
    return w;
}

std::string fit_rich(const std::string &text, int max_w)
{
    std::string out = text;
    for (int widest = 3; widest >= 2 && rich_width(out) > max_w; widest--) {
        // Every run of `widest` spaces or more one shorter, then again, while it is too wide.
        bool shorter = true;
        while (shorter && rich_width(out) > max_w) {
            shorter = false;
            std::string next;
            for (size_t i = 0; i < out.size();) {
                size_t run = 0;
                while (i + run < out.size() && out[i + run] == ' ')
                    run++;
                if (run >= size_t(widest)) {
                    next.append(run - 1, ' ');
                    shorter = true;
                    i += run;
                } else if (run) {
                    next.append(run, ' ');
                    i += run;
                } else {
                    next += out[i++];
                }
            }
            out = std::move(next);
        }
    }
    return out;
}

void draw_rich(DrawList &out, int x, int y, const std::string &text, uint32_t color)
{
    draw_rich(out, x, y, text, color, ui_font());
}

void draw_rich(DrawList &out, int x, int y, const std::string &text, uint32_t color, const Font &font)
{
    const int line = font.line_height();
    // The words' letters centred on the pictures' middle (the line's), not drawn from the line's
    // top: they sat 2-3 pixels high beside the buttons (the user, 2026-10-28).
    const int word_y = y + int(std::lround(float(line) / 2 - font.cap_middle()));
    walk(
        text,
        [&](const std::string &s) {
            font.draw(out, x, word_y, s, color);
            x += font.width(s);
        },
        [&](const Picture &p) {
            const int top = y + (line - p.image->height) / 2;
            out.sprite(*p.image, x, top);
            if (!p.label.empty()) {   // white letters, centred on the picture's body
                const int lw = font.width(p.label);
                font.draw(out, x + (p.image->width - lw) / 2, font.centred_y_on(p.image, top, p.image->height), p.label,
                          0xffffffffu, false);
            }
            x += p.image->width + kGap;
        });
}

} // namespace ts
