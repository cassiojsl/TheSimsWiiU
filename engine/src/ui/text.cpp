#include "ui/text.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <fstream>
#include <mutex>

#include "files/chunks.h"
#include "files/far.h"
#include "files/install.h"
#include "ui/font_data.h"

namespace ts {

Font::Font()
{
    std::vector<Source> glyphs;
    for (const font_data::Glyph &g : font_data::kGlyphs)
        glyphs.push_back({ g.code, g.x, g.y, g.w, g.h, g.advance, font_data::kPixels + g.offset });
    ascent_ = font_data::kAscent;
    descent_ = font_data::kDescent;
    build(glyphs);
}

void Font::build(const std::vector<Source> &glyphs)
{
    // Rows of glyphs a pixel apart, wrapped at 1024 (a texture page is 2048 at most).
    constexpr int kRowWidth = 1024;
    int x = 0, y = 0, row_h = 0, width = 0;
    std::vector<std::pair<int, int>> at;
    for (const Source &g : glyphs) {
        if (x + g.w > kRowWidth) {
            x = 0;
            y += row_h + 1;
            row_h = 0;
        }
        at.emplace_back(x, y);
        x += g.w + 1;
        width = std::max(width, x);
        row_h = std::max<int>(row_h, g.h);
    }
    atlas_.width = std::max(width, 1);
    atlas_.height = std::max(y + row_h, 1);
    atlas_.rgba.assign(size_t(atlas_.width) * size_t(atlas_.height), 0x00ffffffu);
    for (Placed &p : glyphs_)
        p = Placed();
    for (size_t k = 0; k < glyphs.size(); k++) {
        const Source &g = glyphs[k];
        const auto [gx, gy] = at[k];
        for (int j = 0; j < g.h; j++)
            for (int i = 0; i < g.w; i++)
                atlas_.rgba[size_t(gy + j) * size_t(atlas_.width) + size_t(gx + i)] =
                    0x00ffffffu | uint32_t(g.pixels[size_t(j) * g.w + size_t(i)]) << 24;
        glyphs_[g.code] = { gx, gy, g.w, g.h, g.x, g.y, g.advance, true };
    }
}

bool Font::load(const std::string &path)
{
    // "TSFN", version 1, ascent, descent, glyph count; per glyph code, x, y, w, h,
    // advance (bytes, x and y signed) and the offset of its alpha bytes; the bytes.
    std::vector<uint8_t> bytes;
    if (!read_file(path, bytes) || bytes.size() < 20 || std::memcmp(bytes.data(), "TSFN", 4) != 0)
        return false;
    auto u32 = [&](size_t at) {
        uint32_t v;
        std::memcpy(&v, bytes.data() + at, 4);
        return v;
    };
    const uint32_t count = u32(16);
    const size_t table = 20, pixels = table + size_t(count) * 10;
    if (u32(4) != 1 || count > 256 || pixels > bytes.size())
        return false;
    const int ascent = int(int32_t(u32(8))), descent = int(int32_t(u32(12)));
    file_ = std::move(bytes);   // (u32() reads `bytes`: not after this)
    std::vector<Source> glyphs;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *r = file_.data() + table + size_t(i) * 10;
        uint32_t offset;
        std::memcpy(&offset, r + 6, 4);
        if (pixels + offset + size_t(r[3]) * r[4] > file_.size())
            return false;
        glyphs.push_back({ r[0], int8_t(r[1]), int8_t(r[2]), r[3], r[4], r[5], file_.data() + pixels + offset });
    }
    ascent_ = ascent;
    descent_ = descent;
    build(glyphs);
    return true;
}

bool Font::load_ffn(const std::vector<uint8_t> &bytes)
{
    // "FNTF", size; at 10 the glyph count; from 0x20 per glyph: code (u16), w, h, atlas x, y (u16),
    // the space before and after it and its top (signed bytes); then 4 bytes, the atlas's width
    // and height (u16), and the atlas at the file's end, 4 bits a pixel, the high nibble first.
    if (bytes.size() < 0x20 || std::memcmp(bytes.data(), "FNTF", 4) != 0)
        return false;
    auto u16 = [&](size_t at) { return uint32_t(bytes[at] | bytes[at + 1] << 8); };
    const uint32_t count = u16(10);
    const size_t table = 0x20, after = table + size_t(count) * 11;
    if (count == 0 || count > 256 || after + 8 > bytes.size())
        return false;
    const int aw = int(u16(after + 4)), ah = int(u16(after + 6));
    const size_t atlas_bytes = size_t(aw) * size_t(ah) / 2;
    if (aw <= 0 || ah <= 0 || atlas_bytes > bytes.size() - after)
        return false;
    const uint8_t *atlas = bytes.data() + bytes.size() - atlas_bytes;
    auto coverage = [&](int x, int y) {
        const size_t i = size_t(y) * size_t(aw) + size_t(x);
        const uint8_t b = atlas[i / 2];
        return uint8_t(((i & 1) ? (b & 15) : (b >> 4)) * 17);
    };
    std::vector<Source> glyphs;
    std::vector<std::vector<uint8_t>> pixels(count);
    int line = 0, n_width = 0;
    // The Polish set's files (byte 0x13 set) keep a glyph's advance and its left bearing where the
    // others keep the space before and after it: read as the others, its letters stood apart.
    const bool advance_first = bytes[0x13] != 0;
    for (uint32_t k = 0; k < count; k++) {
        const uint8_t *r = bytes.data() + table + size_t(k) * 11;
        const uint32_t code = u16(table + size_t(k) * 11);
        const int w = r[2], h = r[3], x = int(u16(table + size_t(k) * 11 + 4)), y = int(u16(table + size_t(k) * 11 + 6));
        int before = int8_t(r[8]), behind = int8_t(r[9]);
        const int top = int8_t(r[10]);
        if (advance_first) {
            before = int8_t(r[9]);
            behind = int8_t(r[8]) - w - before;
            if (code == ' ') {   // (its advance as it is: the space below takes the n's)
                before = 0;
                behind = 0;
            }
        }
        if (code > 255)
            continue;
        if (code == 'n')
            n_width = w;
        if (code >= 33 && code < 127)
            line = std::max(line, top + h);   // the line from the plain letters (some symbols reach far down)
        if (code == ' ' || x + w > aw || y + h > ah)
            continue;   // the space's spacing is set below (its own fields are negative)
        std::vector<uint8_t> &px = pixels[k];
        for (int j = 0; j < h; j++)
            for (int i = 0; i < w; i++)
                px.push_back(coverage(x + i, y + j));
        glyphs.push_back({ uint8_t(code), int8_t(before), int8_t(top), uint8_t(w), uint8_t(h),
                           uint8_t(std::max(1, before + w + behind)), nullptr });
        glyphs.back().pixels = px.data();
    }
    static const uint8_t none = 0;
    glyphs.push_back({ ' ', 0, 0, 0, 0, uint8_t(std::max(3, n_width / 2 + 1)), &none });
    ascent_ = line;
    descent_ = 2;
    build(glyphs);
    return true;
}

int Font::line_height() const
{
    return ascent_ + descent_;
}

void art_body_rows(const Image *art, int frame_h, int &top, int &height)
{
    top = 0;
    height = frame_h;
    if (!art || !art->width || !art->height)
        return;
    const int x = art->width / 2;
    int first = -1, last = -1;
    for (int y = 0; y < art->height; y++)
        if ((art->rgba[size_t(y) * size_t(art->width) + size_t(x)] >> 24) > 128) {
            if (first < 0)
                first = y;
            last = y;
        }
    if (first >= 0) {
        top = first;
        height = last - first + 1;
    }
}

int Font::centred_y_on(const Image *art, int y, int frame_h) const
{
    int top, height;
    art_body_rows(art, frame_h, top, height);
    return centred_y(y + top, height);
}

float Font::cap_middle() const
{
    // centred_y in a box of no height at 0 puts the capitals' middle at 0, less half a row of
    // rounding: so the middle is its negative.
    const Placed &g = glyph('H');
    if (!g.h)
        return float(line_height()) / 2;
    int first = -1, last = -1;
    for (int y = 0; y < g.h; y++)
        for (int x = 0; x < g.w; x++)
            if (atlas_.rgba[size_t(g.y + y) * size_t(atlas_.width) + size_t(g.x + x)] >> 24 > 96) {
                if (first < 0)
                    first = y;
                last = y;
                break;
            }
    if (first < 0)
        return float(line_height()) / 2;
    return float(g.oy + first) + float(last - first) / 2;
}

void Font::figure_rows(int &first, int &last) const
{
    const Placed &g = glyph('0');
    first = last = -1;
    if (g.h && !g.image)
        for (int y = 0; y < g.h; y++)
            for (int x = 0; x < g.w; x++)
                if (atlas_.rgba[size_t(g.y + y) * size_t(atlas_.width) + size_t(g.x + x)] >> 24 > 160) {
                    if (first < 0)
                        first = y;
                    last = y;
                    break;
                }
    if (first < 0) {   // no such glyph: the whole line
        first = 0;
        last = line_height() - 1;
        return;
    }
    first += g.oy;
    last += g.oy;
}

int Font::centred_y(int box_y, int box_h) const
{
    const Placed &g = glyph('H');
    if (!g.h)
        return box_y + (box_h - line_height()) / 2;
    // The capital's inked rows (its glyph's box can have a blank row), centred, rounding down
    // (the half row left over goes below, where the buttons' darker lip is).
    int first = -1, last = -1;
    for (int y = 0; y < g.h; y++)
        for (int x = 0; x < g.w; x++)
            if (atlas_.rgba[size_t(g.y + y) * size_t(atlas_.width) + size_t(g.x + x)] >> 24 > 96) {
                if (first < 0)
                    first = y;
                last = y;
                break;
            }
    if (first < 0)
        return box_y + (box_h - line_height()) / 2;
    return box_y + (box_h - (last - first + 1)) / 2 - g.oy - first;
}

const Font::Placed &Font::glyph(unsigned char c) const
{
    static const Placed nothing{};
    if (glyphs_[c].present)
        return glyphs_[c];
    switch (c) {
    case 13: return nothing;   // carriage return
    case 0x91: case 0x92: return glyphs_[39];   // curly single quotes: '
    case 0x93: case 0x94: return glyphs_['"'];
    case 0x96: case 0x97: return glyphs_['-'];
    case 0x85: return glyphs_['.'];
    case 0xa0: return glyphs_[' '];
    default: return glyphs_['?'];
    }
}

namespace {

// The lead bytes of each language's two-byte characters (as the exe's).
bool lead_byte(uint8_t language, uint8_t b)
{
    switch (language) {
    case 15: return (b >= 0x81 && b <= 0x9f) || (b >= 0xe0 && b <= 0xfc);   // Shift-JIS
    case 17: return b >= 0xa1 && b <= 0xfc;                                  // GB
    case 18: return b >= 0x81 && b <= 0xfe;                                  // Big5
    case 20: return b >= 0xb0 && b <= 0xc8;                                  // Korean: the hangul rows
    default: return false;
    }
}

// Thai's vowel and tone marks over and under the letter (Windows-874).
bool thai_mark(uint8_t b)
{
    return b == 0xd1 || (b >= 0xd4 && b <= 0xda) || (b >= 0xe7 && b <= 0xee);
}

// A two-byte character's glyph number in its font, -1 none (as the exe finds it).
int fon_index(uint8_t language, uint32_t code)
{
    const uint32_t a = code >> 8, b = code & 0xff;
    switch (language) {
    case 15:
        if (((a > 0x80 && a < 0xa0) || (a >= 0xe0 && a <= 0xfc)) && ((b >= 0x40 && b < 0x7f) || (b >= 0x80 && b <= 0xfc)))
            return int(a * 0xbc - (a < 0xe0 ? 0x8dbc - 0x2f00 : 0x8dbc) - (0x41 - (b < 0x80 ? 1 : 0)) + b);
        return -1;
    case 17:
        if (a >= 0xa1 && a <= 0xfc && b >= 0xa1 && b <= 0xfe)
            return int(a * 0x5e - 0x3bbf + b);
        return -1;
    case 18:
        if (a >= 0xa1 && a <= 0xf9 && ((b >= 0x40 && b < 0x7f) || (b >= 0xa1 && b <= 0xfe)))
            return int(a * 0x9d + b - (b < 0x80 ? 0x62fd : 0x631f));
        return -1;
    case 20:
        if (a >= 0xb0 && a <= 0xc8 && b >= 0xa1 && b <= 0xfe)
            return int(a * 0x5e - 0x4141 + b);
        return -1;
    default: return -1;
    }
}

std::mutex &big_glyph_mutex()
{
    static std::mutex m;
    return m;
}

} // namespace

bool Font::load_fon(const std::vector<uint8_t> &bytes, const FonLayout &l)
{
    if (l.half_w <= 0 || l.half_h <= 0 || bytes.size() < size_t(256) * size_t(l.half_bytes))
        return false;
    fon_ = l;
    fon_bytes_ = bytes;
    language_ = l.language;
    // The 256 half-width glyphs (ASCII, and the half-width katakana in Japanese's) in the atlas.
    std::vector<Source> glyphs;
    std::vector<std::vector<uint8_t>> pixels(256);
    const int stride = (l.half_w + 7) / 8;
    for (int c = 32; c < 256; c++) {
        const uint8_t *g = bytes.data() + size_t(c) * size_t(l.half_bytes);
        std::vector<uint8_t> &px = pixels[size_t(c)];
        px.assign(size_t(l.half_w) * size_t(l.half_h), 0);
        for (int y = 0; y < l.half_h && size_t(y * stride + stride) <= size_t(l.half_bytes); y++)
            for (int x = 0; x < l.half_w; x++)
                if (g[y * stride + x / 8] & (0x80 >> (x % 8)))
                    px[size_t(y) * size_t(l.half_w) + size_t(x)] = 255;
        // Thai's letters as wide as their ink (in their cells they stood apart), its marks no width:
        // drawn where the letter before them was (draw), as they sit in their cells over it.
        int advance = l.half_w;
        if (l.language == 19) {
            int right = -1;
            for (int y = 0; y < l.half_h; y++)
                for (int x = 0; x < l.half_w; x++)
                    if (px[size_t(y) * size_t(l.half_w) + size_t(x)])
                        right = std::max(right, x);
            // ('_': the game's Thai text marks where a line may break so, between words written
            // without spaces; never drawn.)
            advance = thai_mark(uint8_t(c)) || c == '_' ? 0 : right < 0 ? 5 : right + 2;
            if (c == '_')
                std::fill(px.begin(), px.end(), uint8_t(0));
        }
        glyphs.push_back({ uint8_t(c), 0, 0, uint8_t(l.half_w), uint8_t(l.half_h), uint8_t(advance), px.data() });
    }
    ascent_ = std::max(l.half_h, l.full_h);
    descent_ = 2;
    build(glyphs);
    big_.clear();
    big_images_.clear();
    return true;
}

size_t Font::char_len(const std::string &text, size_t i) const
{
    return language_ && i + 1 < text.size() && lead_byte(language_, uint8_t(text[i])) ? 2 : 1;
}

bool Font::mark_at(const std::string &text, size_t i) const
{
    return i < text.size() && (language_ == 19 || (!language_ && text_language() == 19)) && thai_mark(uint8_t(text[i]));
}

const Font::Placed &Font::big_glyph(uint32_t code) const
{
    std::lock_guard<std::mutex> hold(big_glyph_mutex());
    auto it = big_.find(code);
    if (it != big_.end())
        return it->second;
    Placed p{};
    p.advance = fon_.full_w;
    const int index = fon_index(language_, code);
    const size_t at = size_t(256) * size_t(fon_.half_bytes) + size_t(std::max(index, 0)) * size_t(fon_.full_bytes);
    if (index >= 0 && index < fon_.count && at + size_t(fon_.full_bytes) <= fon_bytes_.size()) {
        Image img;
        img.width = fon_.full_w;
        img.height = fon_.full_h;
        img.rgba.assign(size_t(img.width) * size_t(img.height), 0x00ffffffu);
        const int stride = (fon_.full_w + 7) / 8;
        const uint8_t *g = fon_bytes_.data() + at;
        bool ink = false;
        for (int y = 0; y < fon_.full_h && y * stride + stride <= fon_.full_bytes; y++)
            for (int x = 0; x < fon_.full_w; x++)
                if (g[y * stride + x / 8] & (0x80 >> (x % 8))) {
                    img.rgba[size_t(y) * size_t(img.width) + size_t(x)] = 0xffffffffu;
                    ink = true;
                }
        if (ink) {
            big_images_.push_back(std::move(img));
            p.image = &big_images_.back();
            p.w = fon_.full_w;
            p.h = fon_.full_h;
            p.present = true;
        }
    }
    return big_.emplace(code, p).first->second;
}

const Font::Placed &Font::glyph_at(const std::string &text, size_t i, size_t &len) const
{
    len = char_len(text, i);
    if (len == 2)
        return big_glyph(uint32_t(uint8_t(text[i])) << 8 | uint8_t(text[i + 1]));
    return glyph(uint8_t(text[i]));
}

int Font::width(const std::string &text) const
{
    int w = 0;
    for (size_t i = 0, n = 0; i < text.size(); i += n)
        w += glyph_at(text, i, n).advance;
    return w;
}

void Font::draw(DrawList &out, int x, int y, const std::string &text, uint32_t color, bool shadow) const
{
    if ((color >> 24) == 0)
        return;   // faded right out (a colour of 0 would mean none: drawn as the atlas has it)
    if (shadow)   // as see-through as the lettering (text fading in or out)
        draw(out, x + 1, y + 1, text, ((0xc0u * (color >> 24)) / 255u) << 24, false);
    int letter_x = x;   // where the last letter was drawn (a Thai mark goes over it)
    for (size_t i = 0, n = 0; i < text.size(); i += n) {
        const Placed &g = glyph_at(text, i, n);
        if (language_ == 19 && n == 1 && thai_mark(uint8_t(text[i]))) {
            if (g.w && g.h)
                out.sprite_part(atlas_, letter_x + g.ox - g.x, y + g.oy - g.y, g.x, g.y, g.w, g.h, false, false).color = color;
            continue;
        }
        letter_x = x;
        if (g.image)
            out.sprite_part(*g.image, x + g.ox, y + g.oy, 0, 0, g.w, g.h, false, false).color = color;
        else if (g.w && g.h)
            out.sprite_part(atlas_, x + g.ox - g.x, y + g.oy - g.y, g.x, g.y, g.w, g.h, false, false).color = color;
        x += g.advance;
    }
}

size_t char_len(const std::string &text, size_t i)
{
    return i + 1 < text.size() && lead_byte(text_language(), uint8_t(text[i])) ? 2 : 1;
}

std::vector<std::string> wrap_words(const Font &font, const std::string &para, const std::function<int(size_t)> &width)
{
    std::vector<std::string> lines;
    std::string cur;
    auto room = [&] { return width(lines.size()); };
    size_t i = 0;
    while (i <= para.size()) {
        const size_t sp = std::min(para.find(' ', i), para.size());
        const std::string word = para.substr(i, sp - i);
        const std::string trial = cur.empty() ? word : cur + " " + word;
        if (font.width(trial) <= room()) {
            cur = trial;
        } else {
            if (!cur.empty()) {
                lines.push_back(cur);
                cur.clear();
            }
            if (font.width(word) <= room()) {
                cur = word;
            } else {   // a word too long for a line: broken between its characters (in Thai after
                       // its last '_', the game's word break, where it has one)
                const bool thai = font.mark_at(" \xd1", 1) || text_language() == 19;
                for (size_t k = 0, n = 0; k < word.size(); k += n) {
                    n = font.char_len(word, k);
                    const std::string ch = word.substr(k, n);
                    if (!cur.empty() && font.width(cur + ch) > room() && !font.mark_at(word, k)) {
                        const size_t cut = thai ? cur.rfind('_') : std::string::npos;
                        if (cut != std::string::npos && cut > 0) {
                            lines.push_back(cur.substr(0, cut + 1));
                            cur = cur.substr(cut + 1);
                        } else {
                            lines.push_back(cur);
                            cur.clear();
                        }
                    }
                    cur += ch;
                }
            }
        }
        i = sp + 1;
    }
    lines.push_back(cur);
    return lines;
}

std::vector<std::string> wrap_words(const Font &font, const std::string &para, int width)
{
    return wrap_words(font, para, [width](size_t) { return width; });
}

std::string fit_text(const Font &font, const std::string &text, int width)
{
    if (font.width(text) <= width)
        return text;
    std::vector<size_t> starts;   // each character's first byte
    for (size_t i = 0; i < text.size(); i += font.char_len(text, i))
        starts.push_back(i);
    while (!starts.empty() && font.width(text.substr(0, starts.back()) + "...") > width)
        starts.pop_back();
    return (starts.empty() ? std::string() : text.substr(0, starts.back())) + "...";
}

namespace {
std::string g_font_file, g_game_dir;

// The game's font of that size from its UIGraphics.far.
// A file of UIGraphics.far's Fonts folder (`name` under it).
bool read_font_file(const std::string &name, std::vector<uint8_t> &bytes)
{
    if (g_game_dir.empty())
        return false;
    FarArchive far;
    std::string err;
    const std::string path = g_game_dir + "/UIGraphics/UIGraphics.far";
    if (!read_far_manifest(path, far, err))
        return false;
    const FarEntry *e = far.find("Fonts\\" + name);
    if (!e)
        return false;
    std::lock_guard<std::mutex> card(card_mutex());   // (one thread on the card at a time: the Vita's fd layer, 2026-11-05)
    std::ifstream in(path, std::ios::binary);
    bytes.assign(e->size, 0);
    return in.seekg(e->offset) && in.read(reinterpret_cast<char *>(bytes.data()), std::streamsize(bytes.size()));
}

// The game's Comic Sans of that size; `folder`: a language's own ("Polish\\": its letters of Windows-1250).
bool load_game_font(Font &f, const char *size, const char *folder = "")
{
    std::vector<uint8_t> bytes;
    return read_font_file(std::string(folder) + "variablesans_" + size + ".ffn", bytes) && f.load_ffn(bytes);
}
}

void set_ui_font_file(const std::string &path)
{
    g_font_file = path;
}

void set_ui_font_game(const std::string &game_dir)
{
    g_game_dir = game_dir;
}

const Font &western_font()
{
    static const Font font = [] {
        Font f;
        if (!load_game_font(f, "11") && !g_font_file.empty())
            f.load(g_font_file);   // the game's own font; else a made one; else the embedded one stays
        return f;
    }();
    return font;
}

namespace {

// The font file named "<font file><suffix>.bin", else the normal font.
const Font *variant(const char *suffix)
{
    auto *f = new Font;   // kept for the program's life
    const size_t dot = g_font_file.rfind(".bin");
    if (dot != std::string::npos && f->load(g_font_file.substr(0, dot) + suffix + ".bin"))
        return f;
    delete f;
    return &western_font();
}

} // namespace

const Font &western_large()
{
    static const Font *font = variant("_large");
    return *font;
}

const Font &western_small()
{
    static const Font *font = [] {
        auto *f = new Font;   // kept for the program's life
        if (load_game_font(*f, "08"))
            return static_cast<const Font *>(f);
        delete f;
        return variant("_small");
    }();
    return *font;
}

bool same_letters(uint8_t a, uint8_t b)
{
    auto page = [](uint8_t l) { return l >= 15 || l == 12 || l == 13 ? int(l) : 0; };   // (Western European: 0)
    return page(a) == page(b);
}

const Font &ui_font_for(uint8_t language, int which)
{
    which = std::clamp(which, 0, 2);
    if (language < 12 || language == 14 || language > 20 || language == 12 || language == 13)
        return which == 1 ? western_small() : which == 2 ? western_large() : western_font();
    static std::atomic<const Font *> made[21][3] = {};
    if (const Font *f = made[language][which].load())
        return *f;
    static std::mutex making;
    std::lock_guard<std::mutex> hold(making);
    if (const Font *f = made[language][which].load())
        return *f;
    auto *f = new Font;   // kept for the program's life
    bool ok = false;
    if (language == 16) {   // Polish: the game's Comic Sans of Windows-1250
        ok = load_game_font(*f, which == 1 ? "08" : which == 2 ? "20" : "11", "Polish\\");
    } else {   // the Asian languages' bitmap fonts, as the exe sets them out
        static const struct {
            uint8_t language;
            bool small;
            const char *file;
            Font::FonLayout layout;
        } kFon[] = {
            { 15, false, "FONT16J.FON", { 15, 8, 16, 16, 16, 16, 32, 0x2284 } },
            { 15, true, "FONT12J.FON", { 15, 6, 12, 12, 12, 12, 24, 0x2284 } },
            { 17, false, "font16gb.fon", { 17, 8, 16, 16, 16, 16, 32, 0x2179 } },
            { 18, false, "font16b5.fon", { 18, 8, 16, 16, 16, 16, 32, 0x366c } },
            { 19, false, "font20th.fon", { 19, 12, 20, 40, 12, 20, 40, 0 } },
            { 20, false, "FONT16K.FON", { 20, 8, 16, 16, 16, 16, 32, 0xa2e } },
            { 20, true, "FONT12K.FON", { 20, 6, 12, 12, 12, 13, 26, 0xa2e } },
        };
        // The 12-pixel one where the language has one, but for the large: as the exe, which takes the
        // 16 for sizes 16 and up alone ("FONT16J" unless under 16), and the game's words
        // are of size 11 and 12. (FONT16J.FON's rows 0x88-0x8a are blank in the install: 家, 引, 越 and
        // 400 more were missing; its 12 has them.)
        for (bool small : { which != 2, false })
            for (const auto &k : kFon)
                if (!ok && k.language == language && k.small == small) {
                    std::vector<uint8_t> bytes;
                    ok = read_font_file(k.file, bytes) && f->load_fon(bytes, k.layout);
                }
    }
    if (!ok) {   // (no such file: the Western font, its letters wrong but nothing broken)
        delete f;
        return which == 1 ? western_small() : which == 2 ? western_large() : western_font();
    }
    made[language][which].store(f);
    return *f;
}

const Font &ui_font()
{
    return ui_font_for(text_language(), 0);
}

const Font &ui_font_small()
{
    return ui_font_for(text_language(), 1);
}

const Font &ui_font_large()
{
    return ui_font_for(text_language(), 2);
}

} // namespace ts
