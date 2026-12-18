#include "controls_guide.h"
#include "lot_ui.h"

#include <cmath>
#include <map>
#include <vector>

#include "ui/buttons.h"
#include "ui/lang.h"
#include "ui/text.h"

namespace ts {

namespace {

constexpr uint32_t kWhite = 0xffffffffu;
constexpr uint32_t kAction = 0xfffff070u;   // what to do, in the game's light cyan (its lit lettering)
constexpr uint32_t kLine = 0xffcea5a3u;     // the callouts' lines: the game's lavender (its family pictures' frames)

// The parts of the Vita's drawing (ControlsGuide::drawing), as fractions of its width and height, measured on it.
struct VitaParts {
    static constexpr float kLX = 0.121f, kLY = 0.035f, kRX = 0.879f;             // L and R, the top corners
    static constexpr float kPadLeftX = 0.040f, kPadY = 0.335f;                     // the D-pad's left arrow, its left
    static constexpr float kStickLX = 0.079f, kStickY = 0.588f, kStickRX = 0.921f; // the sticks' outer edges
    static constexpr float kFaceRight = 0.975f, kFaceY = 0.335f;                   // the face buttons' right edge
    static constexpr float kSelectX = 0.862f, kStartX = 0.912f, kSmallBottom = 0.825f;
};

// The parts of the Wii U GamePad's drawing (assets/ui_remaster/wiiu_layout.bmp), the same way. Its sticks are above
// the D-pad and the face buttons, and + and - (Start and Select) under the face buttons.
struct WiiUParts {
    static constexpr float kLX = 0.100f, kLY = 0.023f, kRX = 0.900f;
    static constexpr float kPadLeftX = 0.117f, kPadY = 0.439f;
    static constexpr float kStickLX = 0.071f, kStickY = 0.233f, kStickRX = 0.933f;
    static constexpr float kFaceRight = 0.908f, kFaceY = 0.444f;
    static constexpr float kSmallRight = 0.826f, kPlusY = 0.624f, kMinusY = 0.722f;
    static constexpr float kScreenX = 0.234f, kScreenW = 0.534f, kScreenMid = 0.489f;
};

// The parts of the live screen's picture (ControlsGuide::screenshot), as fractions of the screen: measured in pixels
// on the full-size picture (960 x 544) the asset is made from.
struct ScreenParts {
    static constexpr float kClock[4] = { 122 / 960.0f, 4 / 544.0f, 205 / 960.0f, 21 / 544.0f };
    static constexpr float kMoney[4] = { 241 / 960.0f, 4 / 544.0f, 300 / 960.0f, 21 / 544.0f };
    static constexpr float kQueue[4] = { 7 / 960.0f, 33 / 544.0f, 105 / 960.0f, 78 / 544.0f };
    static constexpr float kModes[4] = { 736 / 960.0f, 39 / 544.0f, 950 / 960.0f, 83 / 544.0f };
    static constexpr float kFace[4] = { 16 / 960.0f, 431 / 544.0f, 66 / 960.0f, 481 / 544.0f };
    static constexpr float kLotX = 0.60f, kLotY = 0.45f;   // the lot: where a finger plays
};

// The game's pad hint line (already in every language), split by button: "{cross} interact  {square} cancel ...".
// Tokens in a row share the words after them ("{l}{r} rotate").
std::map<std::string, std::string> pad_words()
{
    const std::string line = tr("{cross} interact  {square} cancel  {circle} speed  {select} next Sim  {start} options  "
                                "{l}{r} rotate  {leftright} zoom  {updown} floor  {triangle} buy");
    std::map<std::string, std::string> out;
    std::vector<std::string> pending;
    size_t at = 0;
    while (at < line.size()) {
        if (line[at] == '{') {
            const size_t end = line.find('}', at);
            if (end == std::string::npos)
                break;
            pending.push_back(line.substr(at, end - at + 1));
            at = end + 1;
            continue;
        }
        const size_t next = std::min(line.find('{', at), line.size());
        std::string words = line.substr(at, next - at);
        while (!words.empty() && words.front() == ' ')
            words.erase(words.begin());
        while (!words.empty() && words.back() == ' ')
            words.pop_back();
        if (!words.empty()) {
            for (const std::string &token : pending)
                out[token] = words;
            pending.clear();
        }
        at = next;
    }
    return out;
}

// The touch hint line ("Tap: interact   Drag: move   Pinch: zoom   Twist: rotate   Buy: shop"), its parts.
std::vector<std::string> touch_parts()
{
    const std::string line = tr("Tap: interact   Drag: move   Pinch: zoom   Twist: rotate   Buy: shop");
    std::vector<std::string> out;
    size_t at = 0;
    while (at < line.size()) {
        size_t end = line.find("  ", at);
        if (end == std::string::npos)
            end = line.size();
        std::string part = line.substr(at, end - at);
        while (!part.empty() && part.front() == ' ')
            part.erase(part.begin());
        if (!part.empty())
            out.push_back(part);
        at = end;
        while (at < line.size() && line[at] == ' ')
            at++;
    }
    return out;
}

std::string capital(std::string s)   // (the first letter up, where it has one: "Rotate", "Speed")
{
    if (!s.empty() && s[0] >= 'a' && s[0] <= 'z')
        s[0] = char(s[0] - 'a' + 'A');
    return s;
}

struct Frame {
    int x, y, w, h;               // the guide's box
    int pages_y;                  // the page line
    int close_x, close_y, close_w, close_h;   // the Close button under it
};

Frame frame_of(int w, int h)
{
    Frame f;
    f.x = 8, f.y = 8, f.w = w - 16, f.h = h - 16;
    const Font &font = ui_font();
    f.close_h = 30;
    f.close_w = std::max(120, font.width(tr("Close")) + 48);
    f.close_x = f.x + (f.w - f.close_w) / 2;
    f.close_y = f.y + f.h - 14 - f.close_h;
    f.pages_y = f.close_y - 10 - font.line_height();
    return f;
}

void hline(DrawList &out, int x0, int x1, int y)
{
    if (x1 < x0)
        std::swap(x0, x1);
    out.rect(x0, y, x1 - x0 + 1, 1, kLine);
}

void vline(DrawList &out, int x, int y0, int y1)
{
    if (y1 < y0)
        std::swap(y0, y1);
    out.rect(x, y0, 1, y1 - y0 + 1, kLine);
}

// The words in their column (left: ending at `edge`; right: starting at it), centred on row `y`, a line from beside
// them along the row to above or below the point, then to it.
void callout(DrawList &out, const std::string &text, bool left, int edge, int y, int ax, int ay)
{
    const Font &font = ui_font();
    const int tw = rich_width(text);
    draw_rich(out, left ? edge - tw : edge, y - font.line_height() / 2, text, kWhite);
    hline(out, left ? edge + 6 : edge - 6, ax, y);
    vline(out, ax, y, ay);
}

// Page 2's callout: what to do (light cyan) over what it does (white), the line from the first row.
void callout2(DrawList &out, const std::string &text, bool left, int edge, int y, int ax, int ay)
{
    const Font &font = ui_font();
    const int line = font.line_height();
    size_t colon = text.find(':');
    std::string what = colon == std::string::npos ? text : text.substr(0, colon);
    std::string does = colon == std::string::npos ? std::string() : text.substr(colon + 1);
    while (!what.empty() && what.back() == ' ')
        what.pop_back();
    while (!does.empty() && does.front() == ' ')
        does.erase(does.begin());
    does = capital(does);
    font.draw(out, left ? edge - font.width(what) : edge, y - line / 2, what, kAction);
    if (!does.empty())
        font.draw(out, left ? edge - font.width(does) : edge, y + line / 2 + 2, does, kWhite);
    hline(out, left ? edge + 6 : edge - 6, ax, y);
    vline(out, ax, y, ay);
}

// A part of the screen outlined (page 2): a light edge, faintly filled.
void outline(DrawList &out, int x, int y, int w, int h)
{
    out.sprite(rounded_box(w + 6, h + 6, 0x30fff070u, kAction), x - 3, y - 3);
}

#if defined(__WIIU__)
// Page 1 on the Wii U: the GamePad's drawing, each button's job lined out to it as on the Vita's.
void draw_gamepad(DrawList &out, const Frame &f, const Image *drawing)
{
    using P = WiiUParts;
    const int line = ui_font().line_height();
    const int vw = drawing ? drawing->width : 470, vh = drawing ? drawing->height : 240;
    const int space_top = f.y + 34, space_bottom = f.pages_y - 8;
    const int vx = f.x + (f.w - vw) / 2, vy = (space_top + space_bottom) / 2 - vh / 2;
    if (drawing)
        out.sprite(*drawing, vx, vy);
    auto at = [&](float fx, float fy, int &x, int &y) {
        x = vx + int(fx * float(vw) + 0.5f);
        y = vy + int(fy * float(vh) + 0.5f);
    };
    const auto words = pad_words();
    auto word = [&](const char *token) {
        auto it = words.find(token);
        return std::string(token) + " " + capital(it != words.end() ? it->second : std::string());
    };
    auto list4 = [&](bool left, int edge, const std::string (&rows)[4], int ax, int ay) {
        const int pitch = line + 3, top = ay - 2 * pitch + pitch / 2;
        int widest = 0;
        for (const std::string &r : rows)
            widest = std::max(widest, rich_width(r));
        for (int k = 0; k < 4; k++)
            draw_rich(out, left ? edge - 10 - widest : edge + 10, top + k * pitch - line / 2, rows[k], kWhite);
        const int bar = left ? edge - 4 : edge + 4;
        vline(out, bar, top - line / 2 + 2, top + 3 * pitch + line / 2 - 2);
        hline(out, bar, left ? ax - 2 : ax + 2, ay);
    };
    const int left_edge = vx - 16, right_edge = vx + vw + 16;
    int ax, ay;
    // Left, top to bottom: L, the left stick, the D-pad's four.
    at(P::kLX, P::kLY, ax, ay);
    callout(out, word("{l}"), true, left_edge, vy - 10, ax, ay);
    at(P::kStickLX, P::kStickY, ax, ay);
    callout(out, std::string("{lstick} ") + tr("Move the cursor"), true, left_edge, ay, ax, ay);
    at(P::kPadLeftX, P::kPadY, ax, ay);
    {
        const std::string rows[4] = { std::string("{up} ") + tr("Floor up"), std::string("{down} ") + tr("Floor down"),
                                      std::string("{left} ") + tr("Zoom out"), std::string("{right} ") + tr("Zoom in") };
        list4(true, left_edge, rows, ax, ay + line / 2);
    }
    // Right: R, the right stick, the face buttons, + and -.
    at(P::kRX, P::kLY, ax, ay);
    callout(out, word("{r}"), false, right_edge, vy - 10, ax, ay);
    at(P::kStickRX, P::kStickY, ax, ay);
    callout(out, std::string("{rstick} ") + tr("Move the view"), false, right_edge, ay, ax, ay);
    at(P::kFaceRight, P::kFaceY, ax, ay);
    {
        const std::string rows[4] = { std::string("{triangle} ") + tr("Select mode"), word("{circle}"), word("{cross}"),
                                      word("{square}") };
        list4(false, right_edge, rows, ax, ay + line / 2);
    }
    at(P::kSmallRight, P::kPlusY, ax, ay);
    callout(out, word("{start}"), false, right_edge, vy + vh + 4, ax, ay);
    at(P::kSmallRight, P::kMinusY, ax, ay);
    callout(out, word("{select}"), false, right_edge, vy + vh + 4 + line + 6, ax, ay);
    // In the drawing's screen, as on the Vita's.
    const int scr_x = vx + int(P::kScreenX * float(vw)), scr_w = int(P::kScreenW * float(vw));
    const int scr_mid = vy + int(P::kScreenMid * float(vh));
    std::vector<std::string> notes = { std::string("{square} {square}  ") + tr("Walls") };
    const std::string follow = tr("Hold {cross} on the portrait: follow the Sim");
    const size_t colon = follow.find(':');
    if (rich_width(follow) > scr_w - 16 && colon != std::string::npos) {
        std::string second = follow.substr(colon + 1);
        while (!second.empty() && second.front() == ' ')
            second.erase(second.begin());
        notes.push_back(follow.substr(0, colon + 1));
        notes.push_back(capital(second));
    } else {
        notes.push_back(follow);
    }
    const int pitch = line + 8, top = scr_mid - (int(notes.size()) * pitch - 8) / 2;
    for (size_t k = 0; k < notes.size(); k++)
        draw_rich(out, scr_x + (scr_w - rich_width(notes[k])) / 2, top + int(k) * pitch, notes[k], kWhite);
}
#endif

} // namespace

void ControlsGuide::tap(float x, float y, int w, int h)
{
    const Frame f = frame_of(w, h);
    if (x >= f.close_x - 6 && x < f.close_x + f.close_w + 6 && y >= f.close_y - 6 && y < f.close_y + f.close_h + 6) {
        close();
        return;
    }
    if (y >= f.pages_y - 8 && y < f.close_y - 6)
        turn(x < float(w) / 2 ? -1 : 1);
}

void ControlsGuide::draw(DrawList &out, int w, int h) const
{
    if (!open)
        return;
    const Font &font = ui_font();
    const int line = font.line_height();
    const Frame f = frame_of(w, h);
    out.rect(0, 0, w, h, 0xa0000000u);   // the game dimmed behind
    draw_dialog_box(out, f.x, f.y, f.w, f.h);   // the game's box, as its messages'
    // The title, as the boxes' titles.
    const std::string title = tr(page == 0 ? "Buttons" : "Touch screen");
    font.draw(out, f.x + (f.w - font.width(title)) / 2, f.y + 10, title, kWhite);
    // Under it all: "Page n / 2" between L and R, and Close.
    const std::string pages = std::string("{l}   ") + tr("Page") + " " + std::to_string(page + 1) + " / " + std::to_string(kPages) + "   {r}";
    draw_rich(out, f.x + (f.w - rich_width(pages)) / 2, f.pages_y, pages, kWhite);
    {
        const Image *art = button_art ? button_art(0, f.close_w, f.close_h) : nullptr;
        if (art)
            out.sprite(*art, f.close_x, f.close_y);
        else
            out.sprite(rounded_box(f.close_w, f.close_h, 0xff8c2a00u, 0xff6e2000u), f.close_x, f.close_y);
        int body_top, body_h;
        art_body_rows(art, f.close_h, body_top, body_h);
        const std::string close = tr("Close");
        font.draw(out, f.close_x + (f.close_w - font.width(close)) / 2, font.centred_y(f.close_y + body_top, body_h), close, kWhite);
    }

#if defined(__WIIU__)
    if (page == 0) {
        draw_gamepad(out, f, drawing);
        return;
    }
#endif
    if (page == 0) {
        using P = VitaParts;
        const int vw = drawing ? drawing->width : 528, vh = drawing ? drawing->height : 239;
        // The drawing itself centred between the title and the page line (the user, 2026-11-27).
        const int space_top = f.y + 34, space_bottom = f.pages_y - 8;
        const int vx = f.x + (f.w - vw) / 2, vy = (space_top + space_bottom) / 2 - vh / 2;
        if (drawing)
            out.sprite(*drawing, vx, vy);
        auto at = [&](float fx, float fy, int &x, int &y) {
            x = vx + int(fx * float(vw) + 0.5f);
            y = vy + int(fy * float(vh) + 0.5f);
        };
        const auto words = pad_words();
        auto word = [&](const char *token) {
            auto it = words.find(token);
            return std::string(token) + " " + capital(it != words.end() ? it->second : std::string());
        };
        // A bracketed list of four in a column, its line to the point (the D-pad's, the face buttons').
        auto list4 = [&](bool left, int edge, const std::string (&rows)[4], int ax, int ay) {
            const int pitch = line + 3, top = ay - 2 * pitch + pitch / 2;
            int widest = 0;
            for (const std::string &r : rows)
                widest = std::max(widest, rich_width(r));
            for (int k = 0; k < 4; k++)
                draw_rich(out, left ? edge - 10 - widest : edge + 10, top + k * pitch - line / 2, rows[k], kWhite);
            const int bar = left ? edge - 4 : edge + 4;
            vline(out, bar, top - line / 2 + 2, top + 3 * pitch + line / 2 - 2);
            hline(out, bar, left ? ax - 2 : ax + 2, ay);
        };
        const int left_edge = vx - 16, right_edge = vx + vw + 16;
        int ax, ay;
        // Left: L, the D-pad's four (bracketed), the left stick.
        at(P::kLX, P::kLY, ax, ay);
        callout(out, word("{l}"), true, left_edge, vy - 10, ax, ay);
        {
            at(P::kPadLeftX, P::kPadY, ax, ay);
            const std::string rows[4] = { std::string("{up} ") + tr("Floor up"), std::string("{down} ") + tr("Floor down"),
                                          std::string("{left} ") + tr("Zoom out"), std::string("{right} ") + tr("Zoom in") };
            list4(true, left_edge, rows, ax, ay);
        }
        at(P::kStickLX, P::kStickY, ax, ay);
        callout(out, std::string("{lstick} ") + tr("Move the cursor"), true, left_edge, ay + 6, ax, ay);
        // Right: R, the four face buttons (bracketed), the right stick, Select and Start.
        at(P::kRX, P::kLY, ax, ay);
        callout(out, word("{r}"), false, right_edge, vy - 10, ax, ay);
        {
            at(P::kFaceRight, P::kFaceY, ax, ay);
            const std::string rows[4] = { std::string("{triangle} ") + tr("Select mode"), word("{circle}"), word("{cross}"),
                                          word("{square}") };
            list4(false, right_edge, rows, ax, ay);
        }
        at(P::kStickRX, P::kStickY, ax, ay);
        callout(out, std::string("{rstick} ") + tr("Move the view"), false, right_edge, ay + 6, ax, ay);
        at(P::kSelectX, P::kSmallBottom, ax, ay);
        callout(out, word("{select}"), false, right_edge, vy + vh + 4, ax, ay);
        at(P::kStartX, P::kSmallBottom, ax, ay);
        callout(out, word("{start}"), false, right_edge, vy + vh + 4 + line + 6, ax, ay);
        // In the drawing's screen: the two held together, and Cross held on the portrait (split after its colon
        // when too wide for the screen).
        {
            const int scr_x = vx + int(0.205f * float(vw)), scr_w = int(0.598f * float(vw));
            const int scr_mid = vy + int(0.452f * float(vh));
            // (Square tapped twice steps the walls: the user's, 2026-11-28.)
            std::vector<std::string> notes = { std::string("{square} {square}  ") + tr("Walls") };
            const std::string follow = tr("Hold {cross} on the portrait: follow the Sim");
            const size_t colon = follow.find(':');
            if (rich_width(follow) > scr_w - 16 && colon != std::string::npos) {
                std::string second = follow.substr(colon + 1);
                while (!second.empty() && second.front() == ' ')
                    second.erase(second.begin());
                notes.push_back(follow.substr(0, colon + 1));
                notes.push_back(capital(second));
            } else {
                notes.push_back(follow);
            }
            const int pitch = line + 8, top = scr_mid - (int(notes.size()) * pitch - 8) / 2;
            for (size_t k = 0; k < notes.size(); k++)
                draw_rich(out, scr_x + (scr_w - rich_width(notes[k])) / 2, top + int(k) * pitch, notes[k], kWhite);
        }
        return;
    }

    // Page 2: the live screen, the parts a finger uses outlined, lines out to what they do.
    using S = ScreenParts;
    const int sw = screenshot ? screenshot->width : 480, sh = screenshot ? screenshot->height : 272;
    // The picture itself centred between the title and the page line.
    const int space_top = f.y + 34, space_bottom = f.pages_y - 8;
    const int sx = f.x + (f.w - sw) / 2, sy = (space_top + space_bottom) / 2 - sh / 2;
#if defined(__WIIU__)
    // The picture's bottom line is the Vita's button hints: left off (the parts above are measured on the whole).
    const int shown_h = int(float(sh) * (255.0f / 272.0f));
#else
    const int shown_h = sh;
#endif
    out.sprite(rounded_box(sw + 6, shown_h + 6, 0xff000000u, kLine), sx - 3, sy - 3);
    if (screenshot)
        out.sprite_part(*screenshot, sx, sy, 0, 0, sw, shown_h, false, false);
    auto box = [&](const float (&r)[4], int &x, int &y, int &bw, int &bh) {
        x = sx + int(r[0] * float(sw)), y = sy + int(r[1] * float(sh));
        bw = int((r[2] - r[0]) * float(sw)), bh = int((r[3] - r[1]) * float(sh));
        outline(out, x, y, bw, bh);
    };
    const int left_edge = sx - 18, right_edge = sx + sw + 18;
    int x, y, bw, bh;
    box(S::kClock, x, y, bw, bh);
    callout2(out, tr("Tap the time: pause"), true, left_edge, sy - 34, x + bw / 2, y - 3);   // (from above: the line clear of the status line's words)
    box(S::kMoney, x, y, bw, bh);
    callout2(out, tr("Tap the money: the budget"), false, right_edge, sy - 34, x + bw / 2, y - 3);
    box(S::kQueue, x, y, bw, bh);
    callout2(out, tr("Tap an action: cancel it"), true, left_edge, y + bh / 2, x - 3, y + bh / 2);
    box(S::kFace, x, y, bw, bh);
    callout2(out, tr("Tap the face: fold the panel"), true, left_edge, y - 20, x, y + bh / 2);
    callout2(out, tr("Hold the face: follow the Sim"), true, left_edge, y + bh + 22, x, y + bh / 2);
    box(S::kModes, x, y, bw, bh);
    callout2(out, tr("Modes: live, buy, build, options"), false, right_edge, y + bh / 2, x + bw, y + bh / 2);
    // The lot: the four gestures in a bracketed column on the right, the line to the middle of the lot.
    {
#if defined(__WIIU__)
        // The GamePad's screen takes one finger: tap and drag; zoom and rotate are the buttons'
        // (the pad hint line's words, the buttons ahead of them).
        std::vector<std::string> parts = touch_parts();
        if (parts.size() > 2)
            parts.resize(2);
        {
            const auto words = pad_words();
            auto said = [&](const char *token) {
                auto it = words.find(token);
                return it != words.end() ? it->second : std::string();
            };
            parts.push_back("{left}{right}:" + said("{leftright}"));
            parts.push_back("{l}{r}:" + said("{l}"));
        }
#else
        const auto parts = touch_parts();
#endif
        const int n = int(std::min<size_t>(parts.size(), 4));
        const int lx = sx + int(S::kLotX * float(sw)), ly = sy + int(S::kLotY * float(sh));
        const int pitch = 2 * line + 6, top = ly + 24;
        for (int k = 0; k < n; k++) {
            const std::string &p = parts[size_t(k)];
            const size_t colon = p.find(':');
            std::string what = colon == std::string::npos ? p : p.substr(0, colon), does = colon == std::string::npos ? "" : p.substr(colon + 1);
            while (!what.empty() && what.back() == ' ')
                what.pop_back();
            while (!does.empty() && does.front() == ' ')
                does.erase(does.begin());
            const int ry = top + k * pitch;
            draw_rich(out, right_edge + 10, ry, what, kAction);
            font.draw(out, right_edge + 10, ry + line + 1, capital(does), kWhite);
        }
        vline(out, right_edge + 4, top + 2, top + (n - 1) * pitch + 2 * line);
        hline(out, lx, right_edge + 4, top + ((n - 1) * pitch + 2 * line) / 2);
        vline(out, lx, ly, top + ((n - 1) * pitch + 2 * line) / 2);
        out.sprite(rounded_box(14, 14, 0x60fff070u, kAction), lx - 7, ly - 7);   // (the finger's place)
    }
}

} // namespace ts
