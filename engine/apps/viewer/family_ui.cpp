#include "family_ui.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "lot_ui.h"
#include "ui/buttons.h"
#include "ui/text.h"

namespace ts {

namespace {

// The controls (ids) of the three screens.
enum : int {
    // SELECT A FAMILY: its rows are kRow + the row shown.
    kRow = 100, kRowsShown = 6,
    kAddFamily = 10, kDeleteFamily, kMoveIn, kPickCancel,
    // CREATE A FAMILY: its Sims are kMember + their place.
    kLastName = 20, kAddSim, kEditSim, kDeleteSim, kFamilyCancel, kFamilyDone,
    kMember = 30, kMaxFamily = 8,
    // CREATE A SIM: the personality rows are kTrait + the trait.
    kFirstName = 40, kChild, kAdult, kLight, kMedium, kDark, kMale, kFemale, kBio, kSimCancel,
    kTrait = 50,
    kHeadPrev = 60, kHeadNext, kBodyPrev, kBodyNext, kPreview, kSimDone = 70,
};

// Done and Cancel as the original's (game units, 800 x 600; its captures of 2026-10-30): lozenges
// 58 high from y 533; SELECT A FAMILY's Cancel 118 wide from x 143; on the other two Done on the
// left, 106 wide from x 149, and Cancel on the right, 118 from x 543. (Ours were 140 x 40, Cancel
// left and Done right everywhere: "make it the same as the original", the user, 2026-11-11.)
constexpr int kWordY = 533, kWordH = 58, kCancelW = 118, kDoneW = 106, kPickCancelX = 143, kDoneX = 149, kCancelX = 543;
// SELECT A FAMILY's rows, as the original's: 690 x 68 from (42, 77), one under the other.
constexpr int kRowX = 42, kRowY = 77, kRowPitch = 68, kRowW = 690, kRowH = 68;
// The preview's Sim: its feet's place and an adult's height. The original's figures measure 195
// from the top of the head to the soles at y 356, in the window 118 to 382 (three captures: the
// 2026-10-30 one and the user's two of 2026-11-11, a bald man, a woman, a man in a suit of armour).
// Ours filled the window at 245; at 190 from 354 it came out 189 on the Vita, a little small.
constexpr int kSimX = 664, kSimFeet = 357, kSimAdult = 196, kSimChild = 136;

constexpr uint32_t kWhite = 0xffffffffu, kPale = 0xffe0e0e0u, kGrey = 0xff909090u;
constexpr uint32_t kFocus = 0xffffff40u;   // the pad's pointed control: the game's cyan

// The LED bars: ten to a 59-pixel picture.
constexpr float kLedPitch = 59.0f / 10.0f;

std::string wrap_line(const Font &font, const std::string &text, int width, std::vector<std::string> &out)
{
    std::vector<std::string> lines = wrap_words(font, text, width);   // (ui/text.h)
    for (size_t k = 0; k + 1 < lines.size(); k++)
        out.push_back(lines[k]);
    return lines.back();
}

std::vector<std::string> wrap(const Font &font, const std::string &text, int width)
{
    std::vector<std::string> out;
    size_t at = 0;
    while (at <= text.size()) {
        const size_t nl = std::min(text.find('\n', at), text.size());
        std::string rest = wrap_line(font, text.substr(at, nl - at), width, out);
        out.push_back(rest);
        at = nl + 1;
    }
    return out;
}

} // namespace

void FamilyUi::open_pick(std::vector<Row> families)
{
    set_families(std::move(families));
    stop_typing(), screen_ = Screen::Pick;
    focus_ = rows_.empty() ? kAddFamily : kRow;
    row_ = rows_.empty() ? -1 : 0;
    event_ = Event::None;
}

void FamilyUi::set_families(std::vector<Row> families)
{
    rows_ = std::move(families);
    row_ = std::min(row_, int(rows_.size()) - 1);
    row_scroll_ = std::clamp(row_scroll_, 0, std::max(0, int(rows_.size()) - kRowsShown));
}

FamilyUi::Event FamilyUi::take_event()
{
    const Event e = event_;
    event_ = Event::None;
    return e;
}

// ---------------------------------------------------------------- layout

std::vector<FamilyUi::Control> FamilyUi::controls() const
{
    std::vector<Control> out;
    switch (screen_) {
    case Screen::Pick:
        for (int k = 0; k < kRowsShown && row_scroll_ + k < int(rows_.size()); k++)
            out.push_back({ kRow + k, kRowX, kRowY + kRowPitch * k, kRowW, kRowH });
        out.push_back({ kAddFamily, 321, 530, 92, 62 });
        out.push_back({ kDeleteFamily, 414, 530, 92, 62 });
        out.push_back({ kMoveIn, 506, 530, 164, 62 });
        out.push_back({ kPickCancel, kPickCancelX, kWordY, kCancelW, kWordH });
        break;
    case Screen::Family:
        out.push_back({ kLastName, 263, 45, 277, 37 });
        for (int i = 0; i < int(sims_.size()); i++)   // portraits in rows of four, the name under each
            out.push_back({ kMember + i, 118 + (i % 4) * 120, 126 + (i / 4) * 95, 64, 84 });
        // Add, Delete, Edit down the half-circle (the game's order; their shapes fit so).
        out.push_back({ kAddSim, 597, 100, 134, 106 });
        out.push_back({ kDeleteSim, 597, 207, 141, 99 });
        out.push_back({ kEditSim, 597, 307, 135, 101 });
        out.push_back({ kFamilyDone, kDoneX, kWordY, kDoneW, kWordH });
        out.push_back({ kFamilyCancel, kCancelX, kWordY, kCancelW, kWordH });
        break;
    case Screen::Sim:
        out.push_back({ kFirstName, 263, 45, 277, 37 });
        for (int t = 0; t < kCasTraits; t++)
            out.push_back({ kTrait + t, 85, 128 + 32 * t, 205, 30 });
        out.push_back({ kChild, 403, 107, 92, 90 });
        out.push_back({ kAdult, 497, 97, 57, 100 });
        out.push_back({ kLight, 392, 199, 55, 71 });
        out.push_back({ kMedium, 449, 199, 46, 71 });
        out.push_back({ kDark, 497, 199, 57, 71 });
        out.push_back({ kMale, 397, 271, 98, 111 });
        out.push_back({ kFemale, 497, 271, 57, 121 });
        // The arrows where the original has them: the head's beside the head, 116 apart (their
        // lit parts from x 600 and 716, y 162), the body's beside the legs, 148 apart (x 583 and 731,
        // y 293). Ours were all four by the window's sides, the head's 25 higher and the body's 16
        // (the user, 2026-11-11: "arrows are in the wrong places"). Before the window in this list:
        // a touch on an arrow is the arrow's, not the turning's.
        out.push_back({ kHeadPrev, 597, 160, 18, 34 });
        out.push_back({ kHeadNext, 714, 160, 18, 34 });
        out.push_back({ kBodyPrev, 580, 291, 18, 34 });
        out.push_back({ kBodyNext, 729, 291, 18, 34 });
        out.push_back({ kPreview, 600, 120, 130, 255 });
        out.push_back({ kBio, 15, 420, 770, 102 });
        out.push_back({ kSimDone, kDoneX, kWordY, kDoneW, kWordH });
        out.push_back({ kSimCancel, kCancelX, kWordY, kCancelW, kWordH });
        break;
    case Screen::None:
        break;
    }
    return out;
}

void FamilyUi::to_screen(float x, float y, float &sx, float &sy) const
{
    sx = left_ + x * scale_;
    sy = top_ + y * scale_;
}

void FamilyUi::to_game(float sx, float sy, float &x, float &y) const
{
    x = (sx - left_) / scale_;
    y = (sy - top_) / scale_;
}

int FamilyUi::control_at(float sx, float sy) const
{
    float x, y;
    to_game(sx, sy, x, y);
    // A little more than the picture: fingers are wider than its edge (the arrows most).
    for (const Control &c : controls()) {
        const int pad = c.w < 40 ? 10 : 3;
        if (x >= c.x - pad && x < c.x + c.w + pad && y >= c.y - pad && y < c.y + c.h + pad)
            return c.id;
    }
    return -1;
}

// ---------------------------------------------------------------- the family and its Sims

void FamilyUi::start_family()
{
    if (busy)
        busy();
    last_name_.clear();
    sims_.clear();
    member_ = -1;
    stop_typing(), screen_ = Screen::Family;
    focus_ = kAddSim;
}

void FamilyUi::start_sim(int edit)
{
    if (busy)
        busy();
    editing_ = edit;
    if (edit >= 0 && edit < int(sims_.size())) {
        sim_ = sims_[size_t(edit)];
    } else {
        sim_ = SimChoice();
        sim_.female = (sims_.size() % 2) == 0;   // a woman first, then a man, ...
    }
    head_ = body_ = 0;
    refresh_parts();
    if (edit >= 0) {   // where the chosen head and body are in the lists
        for (size_t i = 0; i < parts_.heads.size(); i++)
            if (parts_.heads[i].suit == sim_.head.suit)
                head_ = int(i);
        for (size_t i = 0; i < parts_.bodies.size(); i++)
            if (parts_.bodies[i].suit == sim_.body.suit)
                body_ = int(i);
    }
    facing_ = 3;
    swivel_ = 0;
    turn_offset_ = 0;
    stop_typing(), screen_ = Screen::Sim;
    focus_ = kFirstName;
}

void FamilyUi::refresh_parts()
{
    parts_ = parts ? parts(sim_.child, sim_.female, sim_.skin) : CasParts();
    auto wrapped = [](int i, size_t n) { return n ? int((i % int(n) + int(n)) % int(n)) : 0; };
    head_ = wrapped(head_, parts_.heads.size());
    body_ = wrapped(body_, parts_.bodies.size());
    if (const char *want = std::getenv("TS_CAS_BODY"))   // debug: the first body whose suit has this in its name
        for (size_t i = 0; i < parts_.bodies.size(); i++)
            if (parts_.bodies[i].suit.find(want) != std::string::npos) {
                body_ = int(i);
                break;
            }
    if (!parts_.heads.empty())
        sim_.head = parts_.heads[size_t(head_)];
    if (!parts_.bodies.empty())
        sim_.body = parts_.bodies[size_t(body_)];
}

int FamilyUi::points_left() const
{
    int used = 0;
    for (int t = 0; t < kCasTraits; t++)
        used += sim_.traits[t];
    return kCasPoints - used;
}

void FamilyUi::finish_sim()
{
    auto keep = [this] {
        if (editing_ >= 0 && editing_ < int(sims_.size())) {
            sims_[size_t(editing_)] = sim_;
            member_ = editing_;
        } else {
            sims_.push_back(sim_);
            member_ = int(sims_.size()) - 1;
        }
        stop_typing(), screen_ = Screen::Family;
        focus_ = kFamilyDone;
    };
    if (sim_.first_name.empty()) {   // a name first
        if (sound)
            sound("ui_nhood_error");
        start_typing(Field::FirstName);
        return;
    }
    if (points_left() > 0) {
        question(text(130, 13, "More Personality!"),
                 text(130, 14, "You haven't used all the personality points. Are you really done?"), keep);
        return;
    }
    keep();
}

void FamilyUi::finish_family()
{
    if (sims_.empty()) {
        if (sound)
            sound("ui_nhood_error");
        focus_ = kAddSim;
        return;
    }
    if (last_name_.empty()) {
        if (sound)
            sound("ui_nhood_error");
        start_typing(Field::LastName);
        return;
    }
    question(text(129, 13, "Finished?"),
             text(129, 14, "Are you sure you are finished?  You cannot return to the Create A Family screen to edit this family again."),
             [this] {
                 new_name = last_name_;
                 new_sims = sims_;
                 event_ = Event::Create;
                 stop_typing(), screen_ = Screen::Pick;
                 focus_ = kMoveIn;
             });
}

void FamilyUi::delete_sim()
{
    if (member_ < 0 || member_ >= int(sims_.size()))
        return;
    question(text(129, 5, "Delete Sim?"), text(129, 6, "Are you sure you would like to delete this Sim?"), [this] {
        sims_.erase(sims_.begin() + member_);
        member_ = std::min(member_, int(sims_.size()) - 1);
    });
}

// ---------------------------------------------------------------- questions

void FamilyUi::question(const std::string &title, const std::string &message, std::function<void()> yes, bool yes_no,
                         std::function<void()> no)
{
    ask_.shown = true;
    ask_.title = tr(title);   // (the engine's own words in the shown language: ui/lang.h)
    ask_.message = tr(message);
    ask_.yes = std::move(yes);
    ask_.no = std::move(no);
    ask_.yes_no = yes_no;
    ask_.pointed = 0;
    ask_.labels[0].clear();
    ask_.labels[1].clear();
    ask_.choice = false;
    ask_.radio.clear();
    ask_.selected = 0;
    ask_.picked = nullptr;
}

void FamilyUi::answer(int which)
{
    ask_.shown = false;
    std::function<void()> then = which == 0 ? std::move(ask_.yes) : which == 1 ? std::move(ask_.no) : nullptr;
    ask_.yes = nullptr;
    ask_.no = nullptr;
    if (!ask_.radio.empty()) {   // OK: the row picked
        std::function<void(int)> picked = std::move(ask_.picked);
        const int row = ask_.selected;
        ask_.radio.clear();
        ask_.picked = nullptr;
        if (which == 0 && picked)
            picked(row);
        return;
    }
    if (then)
        then();
}

void FamilyUi::ask_radio_rows(int &x0, int &y0, int &row_h) const
{
    int bx, by, bw, bh, btn_w, btn_h, btn_y, btn_x0;
    ask_boxes(bx, by, bw, bh, btn_w, btn_h, btn_y, btn_x0);
    const Font &font = ui_font();
    const int line = font.line_height();
    row_h = std::max(line, 20) + 6;
    int widest = 0;
    for (const std::string &r : ask_.radio)
        widest = std::max(widest, font.width(r));
    x0 = bx + (bw - (20 + 8 + widest)) / 2;   // the rows centred as a block: the button, 8, the words
    y0 = btn_y - 14 - int(ask_.radio.size()) * row_h;
}

int FamilyUi::ask_radio_at(float sx, float sy) const
{
    if (ask_.radio.empty())
        return -1;
    int x0, y0, row_h, bx, by, bw, bh, btn_w, btn_h, btn_y, btn_x0;
    ask_radio_rows(x0, y0, row_h);
    ask_boxes(bx, by, bw, bh, btn_w, btn_h, btn_y, btn_x0);
    if (sx < float(bx) || sx >= float(bx + bw) || sy < float(y0) || sy >= float(y0 + int(ask_.radio.size()) * row_h))
        return -1;
    return int((sy - float(y0)) / float(row_h));
}

void FamilyUi::ask_boxes(int &bx, int &by, int &bw, int &bh, int &btn_w, int &btn_h, int &btn_y, int &btn_x0) const
{
    // As the lot's dialogs (LotUi::dialog_layout): the box 16 above the title, the words 2 apart,
    // 14 to the buttons, which are as wide as their words and 40, 12 apart, line + 12 tall, 16
    // above the bottom.
    const Font &font = ui_font();
    const int line = font.line_height();
    bw = std::min(screen_w_ - 40, 460);
    const int lines = int(wrap(font, ask_.message, bw - 40).size());
    const int n = ask_.yes_no ? 2 : 1;
    btn_w = 0;
    for (int i = 0; i < n; i++) {
        const std::string label = !ask_.labels[i].empty() ? ask_.labels[i] : std::string(tr(!ask_.yes_no ? "OK" : i == 0 ? "Yes" : "No"));
        btn_w = std::max(btn_w, font.width(label) + 40);
    }
    btn_h = line + 12;
    bh = 16 + (ask_.title.empty() ? 0 : line + 10) + lines * (line + 2) + 14 + btn_h + 16;
    if (!ask_.radio.empty())   // the rows between the words and the buttons
        bh += 10 + int(ask_.radio.size()) * (std::max(line, 20) + 6);
    bx = (screen_w_ - bw) / 2;
    by = (screen_h_ - bh) / 2;
    btn_y = by + bh - 16 - btn_h;
    btn_x0 = bx + (bw - (n * btn_w + (n - 1) * 12)) / 2;
}

int FamilyUi::ask_button_at(float sx, float sy) const
{
    int bx, by, bw, bh, btn_w, btn_h, btn_y, btn_x0;
    ask_boxes(bx, by, bw, bh, btn_w, btn_h, btn_y, btn_x0);
    for (int i = 0; i < (ask_.yes_no ? 2 : 1); i++) {
        const int x = btn_x0 + i * (btn_w + 12);
        if (sx >= x - 6 && sx < x + btn_w + 6 && sy >= btn_y - 6 && sy < btn_y + btn_h + 6)
            return i;
    }
    return -1;
}

// ---------------------------------------------------------------- typing

std::string &FamilyUi::field_text()
{
    static std::string none;
    switch (field_) {
    case Field::LastName: return last_name_;
    case Field::FirstName: return sim_.first_name;
    case Field::Bio: return sim_.bio;
    case Field::None: break;
    }
    return none;
}

void FamilyUi::start_typing(Field f)
{
    field_ = f;
    focus_ = f == Field::LastName ? kLastName : f == Field::FirstName ? kFirstName : kBio;
    if (text_input)
        text_input(true);
}

void FamilyUi::stop_typing()
{
    if (field_ == Field::None)
        return;
    field_ = Field::None;
    if (text_input)
        text_input(false);
}

void FamilyUi::typed(const std::string &t)
{
    if (field_ == Field::None)
        return;
    const size_t most = field_ == Field::Bio ? 250 : 15;
    std::string &s = field_text();
    if (replace_typed) {   // the Vita's keyboard: the whole text, once it closes
        s = t.substr(0, most);
        stop_typing();
        cross_block_ = 0.4f;   // (its confirming press, arriving next, isn't a tap on the field)
        return;
    }
    for (char c : t)
        if (s.size() < most && uint8_t(c) >= 32)
            s += c;
}

void FamilyUi::backspace()
{
    if (field_ != Field::None && !field_text().empty())
        field_text().pop_back();
}

void FamilyUi::enter_key()
{
    stop_typing();
}

// ---------------------------------------------------------------- input

void FamilyUi::activate(int id)
{
    auto click = [this] {
        if (sound)
            sound("ui_click");
    };
    switch (screen_) {
    case Screen::Pick:
        if (id >= kRow && id < kRow + kRowsShown) {
            row_ = row_scroll_ + id - kRow;
            click();
        } else if (id == kAddFamily) {
            click();
            start_family();
        } else if (id == kDeleteFamily && row_ >= 0 && row_ < int(rows_.size())) {
            click();
            std::string msg = text(128, 7, "Are you sure you want to delete the \"%s\" family?");
            if (const size_t at = msg.find("%s"); at != std::string::npos)
                msg.replace(at, 2, rows_[size_t(row_)].name);
            const int16_t id_to_go = rows_[size_t(row_)].id;
            question(text(128, 6, "Delete Family?"), msg, [this, id_to_go] {
                event_family = id_to_go;
                event_ = Event::Delete;
            });
        } else if (id == kMoveIn && row_ >= 0 && row_ < int(rows_.size())) {
            click();
            event_family = rows_[size_t(row_)].id;
            event_ = Event::MoveIn;
            stop_typing(), screen_ = Screen::None;
        } else if (id == kPickCancel) {
            click();
            event_ = Event::Closed;
            stop_typing(), screen_ = Screen::None;
        } else if (sound) {
            sound("ui_nhood_error");
        }
        break;
    case Screen::Family:
        if (id == kLastName) {
            start_typing(Field::LastName);
        } else if (id >= kMember && id < kMember + kMaxFamily) {
            if (member_ == id - kMember) {   // the chosen one again: edit it
                click();
                start_sim(member_);
            } else {
                member_ = id - kMember;
                click();
            }
        } else if (id == kAddSim) {
            if (sims_.size() >= size_t(kMaxFamily)) {
                if (sound)
                    sound("ui_nhood_error");
            } else {
                click();
                start_sim(-1);
            }
        } else if (id == kEditSim && member_ >= 0) {
            click();
            start_sim(member_);
        } else if (id == kDeleteSim && member_ >= 0) {
            click();
            delete_sim();
        } else if (id == kFamilyDone) {
            click();
            finish_family();
        } else if (id == kFamilyCancel) {
            click();
            auto leave = [this] {
                stop_typing(), screen_ = Screen::Pick;
                focus_ = kAddFamily;
            };
            if (sims_.empty())
                leave();
            else
                question(text(129, 7, "Cancel?"), text(129, 8, "Are you sure you want to cancel and lose this family?"), leave);
        } else if (sound) {
            sound("ui_nhood_error");
        }
        break;
    case Screen::Sim:
        switch (id) {
        case kFirstName: start_typing(Field::FirstName); return;
        case kBio: start_typing(Field::Bio); return;
        case kChild: case kAdult:
            sim_.child = id == kChild;
            refresh_parts();
            click();
            return;
        case kMale: case kFemale:
            sim_.female = id == kFemale;
            refresh_parts();
            click();
            return;
        case kLight: case kMedium: case kDark:
            sim_.skin = id - kLight;
            refresh_parts();
            click();
            return;
        case kHeadPrev: case kHeadNext:
            head_ += id == kHeadNext ? 1 : -1;
            refresh_parts();
            click();
            return;
        case kBodyPrev: case kBodyNext:
            body_ += id == kBodyNext ? 1 : -1;
            refresh_parts();
            click();
            return;
        case kSimDone: click(); finish_sim(); return;
        case kSimCancel:
            click();
            stop_typing(), screen_ = Screen::Family;
            focus_ = kAddSim;
            return;
        default: return;
        }
    case Screen::None:
        break;
    }
}

void FamilyUi::move_focus(int dx, int dy)
{
    const std::vector<Control> cs = controls();
    if (cs.empty())
        return;
    const Control *from = nullptr;
    for (const Control &c : cs)
        if (c.id == focus_)
            from = &c;
    if (!from) {
        focus_ = cs.front().id;
        return;
    }
    const float fx = from->x + from->w / 2.0f, fy = from->y + from->h / 2.0f;
    int best = -1;
    float best_d = 1e30f;
    for (const Control &c : cs) {
        if (c.id == focus_)
            continue;
        const float cx = c.x + c.w / 2.0f, cy = c.y + c.h / 2.0f;
        const float along = dx ? (cx - fx) * float(dx) : (cy - fy) * float(dy);
        const float across = dx ? std::fabs(cy - fy) : std::fabs(cx - fx);
        if (along <= 4)
            continue;   // not that way
        const float d = along + 2.0f * across;
        if (d < best_d) {
            best_d = d;
            best = c.id;
        }
    }
    if (best >= 0) {
        focus_ = best;
        if (sound)
            sound("ui_piemenu_highlight");
    }
    // The family list scrolls with the pointed row.
    if (screen_ == Screen::Pick && focus_ >= kRow && focus_ < kRow + kRowsShown)
        row_ = row_scroll_ + focus_ - kRow;
}

void FamilyUi::pointer_move(float x, float y)
{
    if (ask_.shown) {
        const int b = ask_button_at(x, y);
        if (b >= 0)
            ask_.pointed = b;
        return;
    }
    hovered_ = control_at(x, y);
}

void FamilyUi::pointer_down(float x, float y)
{
    press_x_ = x;
    press_y_ = y;
    if (ask_.shown)
        return;
    pressed_ = control_at(x, y);
    dragging_sim_ = pressed_ == kPreview;
}

void FamilyUi::pointer_drag(float dx, float dy)
{
    if (dragging_sim_) {   // a finger or the mouse turns the Sim
        turn_offset_ -= dx * 0.03f;
        return;
    }
    if (screen_ == Screen::Pick && pressed_ >= kRow && pressed_ < kRow + kRowsShown) {   // the list scrolls
        turn_ += dy;
        const float row_h = 72 * scale_;
        while (turn_ > row_h && row_scroll_ > 0) {
            row_scroll_--;
            turn_ -= row_h;
        }
        while (turn_ < -row_h && row_scroll_ + kRowsShown < int(rows_.size())) {
            row_scroll_++;
            turn_ += row_h;
        }
    }
}

void FamilyUi::pointer_up(float x, float y, bool tap)
{
    dragging_sim_ = false;
    turn_ = 0;
    if (ask_.shown) {
        if (const int row = ask_radio_at(x, y); row >= 0) {
            ask_.selected = row;
            return;
        }
        const int b = ask_button_at(x, y);
        if (b == 0 || b == 1)
            answer(b);
        return;
    }
    const int id = control_at(x, y);
    if (!tap || id < 0 || id != pressed_) {
        pressed_ = -1;
        return;
    }
    pressed_ = -1;
    if (field_ != Field::None)
        stop_typing();
    focus_ = id;
    if (screen_ == Screen::Sim && id >= kTrait && id < kTrait + kCasTraits) {
        // A tap on the bars sets the points to the bar tapped (as far as the points left go).
        float gx, gy;
        to_game(x, y, gx, gy);
        if (gx >= 226) {
            int &v = sim_.traits[id - kTrait];
            const int want = std::clamp(int(std::ceil((gx - 229) / kLedPitch)), 0, 10);
            const int now = want == v ? want - 1 : want;   // the lit end again: one less
            v = std::clamp(now, 0, v + points_left());
            if (sound)
                sound("ui_cac_personpts");   // the original's, a personality point
        }
        return;
    }
    activate(id);
}

void FamilyUi::pad(Pad b)
{
    if (ask_.shown) {
        switch (b) {
        case Pad::Up:
            if (!ask_.radio.empty())
                ask_.selected = std::max(0, ask_.selected - 1);
            else
                ask_.pointed = 0;
            break;
        case Pad::Down:
            if (!ask_.radio.empty())
                ask_.selected = std::min(int(ask_.radio.size()) - 1, ask_.selected + 1);
            else
                ask_.pointed = ask_.yes_no ? 1 : 0;
            break;
        case Pad::Left: ask_.pointed = 0; break;
        case Pad::Right: ask_.pointed = ask_.yes_no ? 1 : 0; break;
        case Pad::Cross: answer(ask_.pointed == 0 ? 0 : 1); break;
        case Pad::Circle: answer(ask_.choice ? 2 : 1); break;
        default: break;
        }
        return;
    }
    if (field_ != Field::None) {   // typing: the pad's buttons end it
        if (b == Pad::Cross || b == Pad::Circle || b == Pad::Start)
            stop_typing();
        return;
    }
    if (cross_block_ > 0 && (b == Pad::Cross || b == Pad::Start))
        return;   // the keyboard's own confirming press
    const bool on_trait = screen_ == Screen::Sim && focus_ >= kTrait && focus_ < kTrait + kCasTraits;
    switch (b) {
    case Pad::Up: move_focus(0, -1); break;
    case Pad::Down: move_focus(0, 1); break;
    case Pad::Left:
    case Pad::Right:
        if (on_trait) {   // left and right take points off and put them on
            int &v = sim_.traits[focus_ - kTrait];
            const int was = v;
            v = std::clamp(v + (b == Pad::Right ? 1 : -1), 0, std::min(10, v + points_left()));
            if (sound)
                sound(v != was ? "ui_cac_personpts" : "ui_nhood_error");   // (the original's)
        } else {
            move_focus(b == Pad::Right ? 1 : -1, 0);
        }
        break;
    case Pad::Cross:
        // On the family list, Cross moves the boxed family in (the box is the one Move In and
        // Delete act on; with the pad, getting to those buttons was the only way: the user,
        // 2026-11-03). On the buttons below, Cross presses the button.
        if (screen_ == Screen::Pick && focus_ >= kRow && focus_ < kRow + kRowsShown)
            activate(kMoveIn);
        else if (focus_ >= 0)
            activate(focus_);
        break;
    case Pad::Circle:
        if (screen_ == Screen::Sim)
            activate(kSimCancel);
        else if (screen_ == Screen::Family)
            activate(kFamilyCancel);
        else if (screen_ == Screen::Pick)
            activate(kPickCancel);
        break;
    case Pad::L: case Pad::R:
        if (screen_ == Screen::Sim)
            activate(b == Pad::R ? kHeadNext : kHeadPrev);
        break;
    case Pad::Square: case Pad::Triangle:
        if (screen_ == Screen::Sim)
            activate(b == Pad::Triangle ? kBodyNext : kBodyPrev);
        else if (screen_ == Screen::Pick)   // the boxed family deleted; a new family
            activate(b == Pad::Square ? kDeleteFamily : kAddFamily);
        break;
    case Pad::Start:
        if (screen_ == Screen::Sim)
            activate(kSimDone);
        else if (screen_ == Screen::Family)
            activate(kFamilyDone);
        else if (screen_ == Screen::Pick)
            activate(kMoveIn);
        break;
    }
}

void FamilyUi::stick(float rx, float dt)
{
    if (screen_ == Screen::Sim && std::fabs(rx) > 0.2f)
        turn_offset_ += rx * dt * 4.0f;
}

void FamilyUi::update(float dt)
{
    cross_block_ = std::max(0.0f, cross_block_ - dt);
    blink_ += dt;
    if (screen_ == Screen::Sim) {
        // The Sim shown swivels slowly left and right (the original's show-off turn, about 45
        // degrees each way over eight seconds); the right stick or a drag turns it further.
        swivel_ += dt;
        facing_ = 3.0f + turn_offset_ + std::sin(swivel_ * 6.2831853f / 8.0f);
    }
    if (screen_ == Screen::Pick && row_ >= 0) {   // the chosen row kept in view
        if (row_ < row_scroll_)
            row_scroll_ = row_;
        if (row_ >= row_scroll_ + kRowsShown)
            row_scroll_ = row_ - kRowsShown + 1;
    }
}

void FamilyUi::tap(int id)
{
    for (const Control &c : controls())
        if (c.id == id) {
            float sx, sy;
            to_screen(float(c.x + c.w / 2), float(c.y + c.h / 2), sx, sy);
            pointer_down(sx, sy);
            pointer_up(sx, sy, true);
            return;
        }
}

std::string FamilyUi::hints() const
{
    return tr(hint_words());
}

const char *FamilyUi::hint_words() const
{
    if (ask_.shown)
        return !ask_.radio.empty() ? "{updown} choose   {leftright} OK or Cancel   {cross} select   {circle} cancel"
                                   : "{leftright} choose   {cross} select   {circle} no";
    if (field_ != Field::None)
        return "Type, then {cross} or Enter";
    switch (screen_) {
    case Screen::Pick:
        return rows_.empty() ? "{triangle} new family   {circle} back"
                             : "{updown} choose   {cross} move in   {square} delete   {triangle} new family   {circle} back";
    case Screen::Family: return "{dpad} choose   {cross} select   {start} done   {circle} cancel";
    case Screen::Sim:
        return "{dpad} choose   {cross} select   {l}{r} head   {square}{triangle} body   {start} done   {circle} cancel";
    case Screen::None: break;
    }
    return "";
}

// ---------------------------------------------------------------- drawing

void FamilyUi::draw(DrawList &out, int w, int h, bool pad_focus)
{
    if (screen_ == Screen::None && !ask_.shown)
        return;
    screen_w_ = w;
    screen_h_ = h;
    scale_ = std::min(float(w) / 800.0f, float(h) / 600.0f);
    left_ = (float(w) - 800.0f * scale_) / 2;
    top_ = (float(h) - 600.0f * scale_) / 2;
    const Font &font = ui_font(), &small = ui_font_small();
    const int line = font.line_height();
    auto S = [this](int v) { return std::max(1, int(std::lround(float(v) * scale_))); };
    auto at = [this](int x, int y, int &sx, int &sy) {
        float fx, fy;
        to_screen(float(x), float(y), fx, fy);
        sx = int(std::lround(fx));
        sy = int(std::lround(fy));
    };
    // A picture of the game's at game (x, y), w x h, frame `state` of `states`.
    auto pic = [&](const char *name, int state, int states, int x, int y, int pw, int ph, bool vertical = false) {
        if (!art)
            return;
        if (const Image *img = art(name, state, states, vertical, S(pw), S(ph))) {
            int sx, sy;
            at(x, y, sx, sy);
            out.sprite(*img, sx, sy);
        }
    };
    auto rect_of = [&](int id, Control &c) {
        for (const Control &k : controls())
            if (k.id == id) {
                c = k;
                return true;
            }
        return false;
    };
    // A button's state: pressed (or chosen) 2, pointed 1, else 0; `off` disabled.
    // (Pointed before chosen: the pad on the chosen button still shows the blue highlight, white
    // once it moves off, the user asked, 2026-10-30.)
    auto state_of = [&](int id, bool chosen = false, bool off = false, int disabled = 3) {
        if (off)
            return disabled;
        if (pressed_ == id)
            return 2;
        if (hovered_ == id || (pad_focus && focus_ == id))
            return 1;
        return chosen ? 2 : 0;
    };
    auto button = [&](int id, const char *name, int states, bool chosen = false, bool off = false) {
        Control c;
        if (rect_of(id, c))
            pic(name, state_of(id, chosen, off, states == 6 ? 4 : 3), states, c.x, c.y, c.w, c.h);
    };
    // Done and Cancel: the word buttons of the message boxes (the lozenge, white words, gold when
    // pointed), at the original's places and sizes (kWordY and the rest, above).
    auto word = [&](int id, const char *label, bool off = false) {
        Control c;
        if (!rect_of(id, c))
            return;
        int sx, sy;
        at(c.x, c.y, sx, sy);
        const int bw = S(c.w), bh = S(c.h);
        const bool lit = !off && (pressed_ == id || hovered_ == id || (pad_focus && focus_ == id));
        const Image *b = button_art ? button_art(lit ? 1 : 0, bw, bh) : nullptr;
        if (b)
            out.sprite(*b, sx, sy);
        else
            out.sprite(rounded_box(bw, bh, lit ? 0xffb43c08u : 0xff8c2a00u, lit ? 0xffe0e0e0u : 0xff6e2000u), sx, sy);
        const int push = lit && b && pressed_ == id ? 1 : 0;
        font.draw(out, sx + (bw - font.width(label)) / 2 + push, font.centred_y_on(b, sy, bh) + push, label,
                  off ? kGrey : lit ? kFocus : kWhite);
    };
    auto text_in = [&](int id, const std::string &value, const std::string &prompt, bool typing) {
        Control c;
        if (!rect_of(id, c))
            return;
        int sx, sy;
        at(c.x + 10, c.y, sx, sy);
        const int ty = font.centred_y(sy, S(c.h));
        const std::string shown = value.empty() && !typing ? prompt : value;
        font.draw(out, sx, ty, shown, value.empty() && !typing ? kGrey : kWhite);
        if (typing && std::fmod(blink_, 1.0f) < 0.6f)   // the caret
            out.rect(sx + font.width(value) + 1, ty, 2, line, kWhite);
    };

    if (screen_ != Screen::None) {
        out.rect(0, 0, w, h, 0xff400a00u);   // round the picture: the game's navy
        const char *back = screen_ == Screen::Pick ? (magic ? "nbhd/pickbkgmagic.bmp" : "nbhd/pickbkg.bmp")
                           : screen_ == Screen::Family ? "nbhd/dsgnfambkg.bmp"
                                                                                                     : "nbhd/createacharback.bmp";
        pic(back, 0, 1, 0, 0, 800, 600);
    }

    if (screen_ == Screen::Pick) {
        int sx, sy;
        at(35, 30, sx, sy);   // (the original centres its titles; ours sit left of the pad's hint bar at the top)
        font.draw(out, sx, sy, text(128, 8, "SELECT A FAMILY"), kWhite);
        for (int k = 0; k < kRowsShown; k++)   // six slots, the empty ones framed too (the original's screen)
            if (row_scroll_ + k >= int(rows_.size()))
                pic("nbhd/familypickitembkg.bmp", 0, 3, kRowX, kRowY + kRowPitch * k, kRowW, kRowH, true);
        for (int k = 0; k < kRowsShown && row_scroll_ + k < int(rows_.size()); k++) {
            const Row &r = rows_[size_t(row_scroll_ + k)];
            const int id = kRow + k;
            // The chosen family lit wherever the pad is (the user lost track of which was chosen with
            // the pad on the buttons below, 2026-10-30); the pointed row has the lighter frame.
            const bool chosen = row_scroll_ + k == row_;
            const int row_y = kRowY + kRowPitch * k;
            pic("nbhd/familypickitembkg.bmp", chosen ? 2 : (hovered_ == id || (pad_focus && focus_ == id)) ? 1 : 0, 3, kRowX,
                row_y, kRowW, kRowH, true);
            // (The box round the chosen family went, 2026-11-03: the face buttons act on the lit
            // row, so the original's highlight alone shows which it is.)
            int rx, ry;
            at(kRowX + 19, row_y + 4, rx, ry);
            font.draw(out, rx, ry, r.name, kWhite);
            // The members' faces in their frames, beside the name as the original's (44 x 44 from
            // x 152, 19 down the row, 48 apart; ours were 36 under the name).
            int face_x = 152;
            for (uint32_t guid : r.members) {
                int fx, fy;
                at(face_x, row_y + 19, fx, fy);
                // The original's frame here: a pale line round the face, its corners rounded off.
                const int fs = S(44);
                out.rect(fx + 1, fy + 1, fs - 2, fs - 2, 0xff500000u);
                if (face)
                    if (const Image *f = face(guid, S(40)))
                        out.sprite(*f, fx + (fs - f->width) / 2, fy + (fs - f->height) / 2);
                const uint32_t line_col = 0xffc0a4a0u, corner = 0xff885050u;
                out.rect(fx + 2, fy, fs - 4, 1, line_col);
                out.rect(fx + 2, fy + fs - 1, fs - 4, 1, line_col);
                out.rect(fx, fy + 2, 1, fs - 4, line_col);
                out.rect(fx + fs - 1, fy + 2, 1, fs - 4, line_col);
                for (int c = 0; c < 4; c++)
                    out.rect(fx + (c & 1 ? fs - 2 : 1), fy + (c & 2 ? fs - 2 : 1), 1, 1, corner);
                face_x += 48;
            }
            // Net worth and friends, under the picture's simoleon and smiley.
            std::string digits = std::to_string(std::abs(r.funds)), money = money_sign();
            for (size_t i = 0; i < digits.size(); i++) {
                if (i && (digits.size() - i) % 3 == 0)
                    money += ',';
                money += digits[i];
            }
            const std::string friends = std::to_string(r.friends);
            int mx, my, gx, gy;
            at(magic ? 609 : 642, row_y + 22, mx, my);   // (the original's ends there, clear of the friends' count)
            at(magic ? 657 : 673, row_y + 22, gx, gy);
            font.draw(out, mx - font.width(money), my, money, kPale);
            font.draw(out, gx - font.width(friends) / 2, gy, friends, kPale);
            if (magic) {   // the MagiCoins, under the hat
                const std::string coins = std::to_string(r.coins);
                int cx, cy;
                at(697, row_y + 22, cx, cy);
                font.draw(out, cx - font.width(coins) / 2, cy, coins, kPale);
            }
        }
        if (rows_.empty()) {   // the game's own hint
            int hx, hy;
            at(60, 200, hx, hy);
            for (const std::string &l : wrap(font, text(128, 14, "You can create a new family by clicking on the Create a Family button at the bottom of the screen"),
                                             S(640))) {
                font.draw(out, hx, hy, l, kPale);
                hy += line;
            }
        }
        const bool any = row_ >= 0 && row_ < int(rows_.size());
        button(kAddFamily, "nbhd/pafaddfamily.bmp", 4);
        button(kDeleteFamily, "nbhd/pafdeletefamily.bmp", 4, false, !any);
        button(kMoveIn, "nbhd/pafmovein.bmp", 4, false, !any);
        word(kPickCancel, text(128, 9, "Cancel").c_str());
    } else if (screen_ == Screen::Family) {
        // As the original's screen: "Enter Last Name:" beside its field, the family as framed
        // portraits with their names, in rows of four. The title on the left, as the other two
        // screens' (left of the pad's hint bar, which covered it centred: the user, 2026-11-03).
        int sx, sy;
        at(35, 12, sx, sy);
        font.draw(out, sx, sy, text(129, 9, "CREATE A FAMILY"), kWhite);
        {
            const std::string prompt = text(129, 12, "Enter Last Name:");
            int px, py;
            at(255, 45, px, py);
            font.draw(out, px - font.width(prompt), font.centred_y(py, S(37)), prompt, kWhite);
        }
        text_in(kLastName, last_name_, "", field_ == Field::LastName);
        for (int i = 0; i < int(sims_.size()); i++) {
            Control c;
            if (!rect_of(kMember + i, c))
                continue;
            const bool chosen = i == member_;
            const bool lit = hovered_ == kMember + i || (pad_focus && focus_ == kMember + i);
            const int fx_g = c.x + (c.w - 40) / 2, fy_g = c.y + 6;   // the frame, 40 x 40 in the game's screen
            pic("nbhd/personinfobkg.bmp", 0, 1, fx_g, fy_g, 40, 40);
            int fx, fy;
            at(fx_g, fy_g, fx, fy);
            if (choice_face)
                if (const Image *f = choice_face(sims_[size_t(i)], S(36)))
                    out.sprite(*f, fx + (S(40) - f->width) / 2, fy + (S(40) - f->height) / 2);
            if (chosen || lit) {   // the chosen one's frame outlined (lighter when only pointed)
                const uint32_t col = chosen ? kFocus : kPale;
                const int x0 = fx - 2, y0 = fy - 2, x1 = fx + S(40) + 2, y1 = fy + S(40) + 2;
                out.rect(x0, y0, x1 - x0, 2, col);
                out.rect(x0, y1 - 2, x1 - x0, 2, col);
                out.rect(x0, y0, 2, y1 - y0, col);
                out.rect(x1 - 2, y0, 2, y1 - y0, col);
            }
            int nx, ny;
            at(c.x + c.w / 2, fy_g + 54, nx, ny);
            const std::string &name = sims_[size_t(i)].first_name;
            small.draw(out, nx - small.width(name) / 2, ny, name, chosen ? kWhite : kPale);
        }
        const bool one = member_ >= 0;
        button(kAddSim, "nbhd/addpersonbtn.bmp", 4, false, sims_.size() >= size_t(kMaxFamily));
        button(kEditSim, "nbhd/editpersonbtn.bmp", 4, false, !one);
        button(kDeleteSim, "nbhd/deletepersonbtn.bmp", 4, false, !one);
        word(kFamilyCancel, text(129, 11, "Cancel").c_str());
        word(kFamilyDone, text(129, 10, "Done").c_str(), sims_.empty());
    } else if (screen_ == Screen::Sim) {
        int sx, sy;
        at(35, 12, sx, sy);   // (left of the pad's hint bar; the original centres it)
        font.draw(out, sx, sy, text(130, 15, "CREATE A SIM"), kWhite);
        {   // "Enter First Name:" beside its field, as the original's (and as the family's last name)
            const std::string prompt = text(130, 26, "Enter First Name:");
            int px, py;
            at(255, 45, px, py);
            font.draw(out, px - font.width(prompt), font.centred_y(py, S(37)), prompt, kWhite);
        }
        text_in(kFirstName, sim_.first_name, "", field_ == Field::FirstName);
        // PERSONALITY (over its box, in the screen's own letters as the original's): each trait's
        // name and its lit bars.
        at(130, 93, sx, sy);
        font.draw(out, sx, sy, text(130, 16, "PERSONALITY"), kPale);
        static const char *const kNames[kCasTraits] = { "Neat", "Outgoing", "Active", "Playful", "Nice" };
        for (int t = 0; t < kCasTraits; t++) {
            int nx, ny;
            const std::string name = text(130, 17 + t, kNames[t]);
            at(222, 131 + 32 * t, nx, ny);
            const bool lit = hovered_ == kTrait + t || (pad_focus && focus_ == kTrait + t);
            font.draw(out, nx - font.width(name), font.centred_y(ny, S(25)), name, lit ? kFocus : kWhite);
            if (art && sim_.traits[t] > 0)
                if (const Image *led = art("nbhd/designcharpersled.bmp", 0, 1, false, S(59), S(25))) {
                    int lx, ly;
                    at(229, 131 + 32 * t, lx, ly);
                    const int lw = std::min(led->width, int(std::lround(float(sim_.traits[t]) * kLedPitch * scale_)));
                    out.sprite_part(*led, lx, ly, 0, 0, lw, led->height, false, false);
                }
        }
        // The points left, on the strip under it (25 bars), and the sign they make.
        if (art)
            if (const Image *led = art("nbhd/designcharpersled.bmp", 0, 1, false, S(59), S(25))) {
                int lx, ly;
                at(118, 341, lx, ly);
                int left = points_left();
                for (int k = 0; left > 0; k++) {
                    const int n = std::min(left, 10);
                    const int lw = std::min(led->width, int(std::lround(float(n) * kLedPitch * scale_)));
                    out.sprite_part(*led, lx + int(std::lround(float(k) * 59 * scale_)), ly, 0, 0, lw, led->height, false, false);
                    left -= n;
                }
            }
        if (points_left() < kCasPoints) {   // the sign, "(Aries)", under the bars once a point is spent (the original's screen, 2026-10-30)
            static const char *const kSigns[12] = { "Aries", "Taurus", "Gemini", "Cancer", "Leo", "Virgo", "Libra",
                                                    "Scorpio", "Sagittarius", "Capricorn", "Aquarius", "Pisces" };
            const int sign = zodiac_of(sim_.traits);
            const std::string s = "(" + text(164, sign, kSigns[sign]) + ")";
            at(190, 131 + 32 * kCasTraits, sx, sy);
            font.draw(out, sx - font.width(s) / 2, sy, s, kWhite);
        }
        button(kChild, "nbhd/designcharchildbtn.bmp", 4, sim_.child);
        button(kAdult, "nbhd/designcharadultbtn.bmp", 4, !sim_.child);
        button(kLight, "nbhd/designcharlightbtn.bmp", 4, sim_.skin == 0);
        button(kMedium, "nbhd/designcharmediumbtn.bmp", 4, sim_.skin == 1);
        button(kDark, "nbhd/designchardarkbtn.bmp", 4, sim_.skin == 2);
        button(kMale, "nbhd/designcharmalebtn.bmp", 4, !sim_.female);
        button(kFemale, "nbhd/designcharfemalebtn.bmp", 4, sim_.female);
        // The Sim, turning as it's turned, in its window.
        if (draw_sim) {
            int cx, feet;
            at(kSimX, kSimFeet, cx, feet);
            draw_sim(out, sim_, float(cx), float(feet), float(S(sim_.child ? kSimChild : kSimAdult)), facing_);
        }
        button(kHeadPrev, "nbhd/designcharskinsleftbtn.bmp", 4);
        button(kHeadNext, "nbhd/designcharskinsrightbtn.bmp", 4);
        button(kBodyPrev, "nbhd/designcharskinsleftbtn.bmp", 4);
        button(kBodyNext, "nbhd/designcharskinsrightbtn.bmp", 4);
        // BIO
        {
            Control c;
            if (rect_of(kBio, c)) {
                // "BIO" over the box's left end, as the original's (ours had "Bio for <name>" inside it).
                int bx, by;
                at(25, 392, bx, by);
                small.draw(out, bx, by, text(130, 24, "BIO"), (hovered_ == kBio || (pad_focus && focus_ == kBio)) ? kFocus : kPale);
                at(c.x + 12, c.y + 6, bx, by);
                const auto lines = wrap(font, sim_.bio, S(c.w - 24));
                for (size_t i = 0; i < lines.size() && by + line <= int(top_ + float(c.y + c.h) * scale_); i++) {
                    font.draw(out, bx, by, lines[i], kWhite);
                    if (field_ == Field::Bio && i + 1 == lines.size() && std::fmod(blink_, 1.0f) < 0.6f)
                        out.rect(bx + font.width(lines[i]) + 1, by, 2, line, kWhite);
                    by += line;
                }
            }
        }
        word(kSimCancel, text(130, 12, "Cancel").c_str());
        word(kSimDone, text(130, 11, "Done").c_str());
    }

    // The pad's pointed control, outlined: only the name fields, which don't light up themselves
    // (the buttons and rows do; the user found the square round them unneeded, 2026-10-26).
    if (pad_focus && !ask_.shown && screen_ != Screen::None && (focus_ == kLastName || focus_ == kFirstName)) {
        Control c;
        if (rect_of(focus_, c)) {
            int x0, y0, x1, y1;
            at(c.x - 3, c.y - 3, x0, y0);
            at(c.x + c.w + 3, c.y + c.h + 3, x1, y1);
            out.rect(x0, y0, x1 - x0, 2, kFocus);
            out.rect(x0, y1 - 2, x1 - x0, 2, kFocus);
            out.rect(x0, y0, 2, y1 - y0, kFocus);
            out.rect(x1 - 2, y0, 2, y1 - y0, kFocus);
        }
    }

    // A question over it all.
    if (ask_.shown) {
        int bx, by, bw, bh, btn_w, btn_h, btn_y, btn_x0;
        ask_boxes(bx, by, bw, bh, btn_w, btn_h, btn_y, btn_x0);
        out.rect(0, 0, w, h, 0x60000000u);
        draw_dialog_box(out, bx, by, bw, bh);   // the game's message box, as the lot's dialogs
        // As the original's neighbourhood boxes (its Rezone and Bulldoze questions, the user's
        // captures of 2026-11-11): the title at the box's left, the words a block in its middle,
        // their lines starting together. (Ours centred the title and each line.)
        int ty = by + 16;
        if (!ask_.title.empty()) {
            font.draw(out, bx + 20, ty, ask_.title, kWhite);
            ty += line + 10;
        }
        {
            const auto lines = wrap(font, ask_.message, bw - 40);
            int widest = 0;
            for (const std::string &l : lines)
                widest = std::max(widest, font.width(l));
            for (const std::string &l : lines) {
                font.draw(out, bx + (bw - widest) / 2, ty, l, kWhite);
                ty += line + 2;
            }
        }
        if (!ask_.radio.empty()) {   // the rows: the game's radio button (20 x 20, four states), the words
            int x0, y0, row_h;
            ask_radio_rows(x0, y0, row_h);
            for (int i = 0; i < int(ask_.radio.size()); i++) {
                const bool on = i == ask_.selected;
                const int ry = y0 + i * row_h;
                const Image *dot = art ? art(on ? "cpanel/buttons/newradioselected.bmp" : "cpanel/buttons/newradio.bmp", 0, 4, false, 20, 20)
                                       : nullptr;
                if (dot)
                    out.sprite(*dot, x0, ry + (row_h - dot->height) / 2);
                else   // without the game's picture: a ring, filled when chosen
                    out.sprite(rounded_box(16, 16, on ? 0xffe0e0e0u : 0xff400a00u, 0xffe0e0e0u), x0 + 2, ry + (row_h - 16) / 2);
                font.draw(out, x0 + 28, font.centred_y(ry, row_h), ask_.radio[size_t(i)], on ? kWhite : kPale);
            }
        }
        for (int i = 0; i < (ask_.yes_no ? 2 : 1); i++) {   // as the lot dialogs' buttons
            const int x = btn_x0 + i * (btn_w + 12);
            const bool lit = ask_.pointed == i;
            const Image *b = button_art ? button_art(lit ? 1 : 0, btn_w, btn_h) : nullptr;
            if (b)
                out.sprite(*b, x, btn_y);
            else   // without the game's picture: the lot dialogs' blue lozenge
                out.sprite(rounded_box(btn_w, btn_h, lit ? 0xffb43c08u : 0xff8c2a00u, lit ? 0xffe0e0e0u : 0xff6e2000u), x, btn_y);
            const std::string label = !ask_.labels[i].empty() ? ask_.labels[i] : std::string(tr(!ask_.yes_no ? "OK" : i == 0 ? "Yes" : "No"));
            const int push = lit && b ? 1 : 0;   // the pointed one pressed in, its words a pixel down and right
            font.draw(out, x + (btn_w - font.width(label)) / 2 + push, font.centred_y_on(b, btn_y, btn_h) + push, label,
                      lit ? kFocus : kWhite);
        }
    }
}

} // namespace ts
