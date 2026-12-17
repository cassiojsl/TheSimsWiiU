// On-screen text with the embedded UI font (ui/font_data.h). Strings are bytes in the shown
// language's code page, like the game's own strings: Windows-1252 for the Western languages, 1250
// Polish, and for Japanese, Chinese and Korean two bytes a character where the first is a lead byte
// (Shift-JIS, GBK, Big5, Korean's hangul rows), Thai 874 (its vowel and tone marks on the letter
// before them).
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "render/draw_list.h"

namespace ts {

class Font {
public:
    Font();   // the embedded font (font_data.h)
    // A font file made by tools/make_font_file.py (the game's own, Comic Sans MS, made
    // from the owner's Windows copy, so never shipped); false if it can't be read.
    bool load(const std::string &path);
    // The game's own bitmap font (UIGraphics/Fonts/variablesans_<size>.ffn: "FNTF", a glyph table
    // and a 4-bit atlas; the game's Comic Sans, drawn in advance); false if it can't be read.
    bool load_ffn(const std::vector<uint8_t> &bytes);
    // The game's bitmap font of an Asian language (UIGraphics/Fonts/*.fon: 256 half-width glyphs, then
    // the full-width ones, 1 bit a pixel, the rows a whole number of bytes, the high bit first; the
    // exe sets these out and finds a character's glyph so). `language`: the
    // original's code (15 Japanese, 17 Chinese (simplified), 18 Chinese (traditional), 19 Thai,
    // 20 Korean), which says the lead bytes and how a character's glyph is found.
    struct FonLayout {
        uint8_t language;
        int half_w, half_h, half_bytes, full_w, full_h, full_bytes, count;
    };
    bool load_fon(const std::vector<uint8_t> &bytes, const FonLayout &layout);
    // How many bytes the character at `i` takes in this font's language (2: a lead byte and its trail).
    size_t char_len(const std::string &text, size_t i) const;
    // A Thai vowel or tone mark at `i` (drawn on the letter before it, no width of its own).
    bool mark_at(const std::string &text, size_t i) const;

    int line_height() const;
    int width(const std::string &text) const;
    // The y to draw a line at for its capitals to sit centred in a box of height `box_h` at
    // `box_y` (centring the whole line, room below for descenders and all, put words like
    // "Delete" a pixel or two high in their buttons: the user).
    int centred_y(int box_y, int box_h) const;
    // How far below the y a line is drawn at its capitals' middle is (to line pictures up with
    // the words beside them).
    float cap_middle() const;
    // The rows of a line the figures' solid ink covers, counted from the y the line is drawn at (the
    // 0's glyph, without the faint row a rounded foot leaves): to set a number a measured distance
    // from what is above or below it.
    void figure_rows(int &first, int &last) const;
    // The same on a button picture `art` drawn at y (frame height `frame_h`): centred on the rows
    // its body covers, not its frame (the game's lozenges sit high in theirs, clear rows under
    // them). The standard for every word on a button (the user, 2026-10-28: "clean and consistent").
    int centred_y_on(const Image *art, int y, int frame_h) const;
    // Draws `text` with its top-left at (x, y) in `color` (0xAABBGGRR); with
    // `shadow`, a dark copy one pixel down-right first, for legibility over the lot.
    void draw(DrawList &out, int x, int y, const std::string &text, uint32_t color, bool shadow = true) const;

private:
    struct Placed {
        int x, y, w, h, ox, oy, advance;
        bool present = false;
        const Image *image = nullptr;   // a full-width glyph's own picture (else the atlas's part)
    };
    // A full-width character's glyph, made when first wanted (a few hundred of the thousands are).
    const Placed &big_glyph(uint32_t code) const;
    // The glyph of the character at `i` and its length in bytes.
    const Placed &glyph_at(const std::string &text, size_t i, size_t &len) const;
    // The glyph for a byte: typographic quotes and dashes the font lacks
    // fall back to plain ones, a carriage return to nothing, the rest to '?'.
    const Placed &glyph(unsigned char c) const;
    struct Source {
        uint8_t code;
        int8_t x, y;
        uint8_t w, h, advance;
        const uint8_t *pixels;   // w * h alpha bytes
    };
    void build(const std::vector<Source> &glyphs);
    Image atlas_;   // white, alpha = coverage
    Placed glyphs_[256];
    int ascent_ = 0, descent_ = 0;
    std::vector<uint8_t> file_;   // a loaded font file's bytes
    uint8_t language_ = 0;          // a .fon's language (0: one byte a character)
    FonLayout fon_{};
    std::vector<uint8_t> fon_bytes_;
    mutable std::unordered_map<uint32_t, Placed> big_;   // (stable: an unordered_map's nodes don't move)
    mutable std::deque<Image> big_images_;
};

// The character at `i`'s length in bytes in the shown language (files/chunks.h text_language()).
size_t char_len(const std::string &text, size_t i);
// A paragraph (no line breaks) broken into lines no wider than `width(line number)`: at spaces, and a
// word too long for a line (Japanese, Chinese and Thai write sentences without spaces) between its
// characters, never inside one or before a Thai mark. At least one line (empty for empty text).
std::vector<std::string> wrap_words(const Font &font, const std::string &para, const std::function<int(size_t)> &width);
std::vector<std::string> wrap_words(const Font &font, const std::string &para, int width);
// `text` cut to fit `width` with "..." when cut (never inside a character).
std::string fit_text(const Font &font, const std::string &text, int width);

// The one font, made on first use: the font file named here (before the first
// use), if it loads, else the embedded one.
void set_ui_font_file(const std::string &path);
// The install, to read the game's own fonts from (UIGraphics.far), preferred over the font file.
void set_ui_font_game(const std::string &game_dir);
const Font &ui_font();
// The fonts of a language (the original's code), whatever the language shown: its name and its
// first-start words drawn in it. `which`: 0 the normal, 1 the small, 2 the large. ui_font(),
// ui_font_small() and ui_font_large() are the shown language's.
const Font &ui_font_for(uint8_t language, int which = 0);
// Two languages written with the same letters (the code page): Western European's share theirs.
bool same_letters(uint8_t a, uint8_t b);
// The rows of a button picture its body covers (opaque, down its middle), for centring what goes
// on it (Font::centred_y_on; pictures on buttons likewise). Without a picture, the whole frame.
void art_body_rows(const Image *art, int frame_h, int &top, int &height);
// A large one (titles such as "Pause"): "<font file>_large.bin" beside the font file,
// else the normal font.
const Font &ui_font_large();
// A small one (the needs' names): "<font file>_small.bin", else the normal font.
const Font &ui_font_small();

} // namespace ts
