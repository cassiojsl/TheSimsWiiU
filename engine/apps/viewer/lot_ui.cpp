#include "lot_ui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "core/console.h"
#include "ui/buttons.h"
#include "ui/text.h"

namespace ts {

namespace {

constexpr float kPi = 3.14159265f;
constexpr uint32_t kWhite = 0xffffffffu, kPanel = 0xb0201810u, kPointed = 0xe0c08030u, kDim = 0xffc8c8c8u;
constexpr int kDialogIcon = 56;   // a dialog's picture's frame
constexpr int kFaceGlow = 22;     // a face's glow: the room it takes either side of the 45-pixel thumbnail

// The glow behind a face in a box (the original's, measured on Lana's welcome, 2026-11-29: over the box's (0, 0, 80)
// it reads (0, 40, 128) at the thumbnail's edge, 22 from its middle, (0, 24, 112) at 32, (0, 8, 92) at 42, gone
// by 49).
static const Image &face_glow()
{
    static const Image glow = [] {
        Image g;
        g.width = g.height = 98;
        g.rgba.assign(size_t(98) * 98, 0u);
        for (int y = 0; y < 98; y++)
            for (int x = 0; x < 98; x++) {
                const float dx = float(x) - 48.5f, dy = float(y) - 48.5f;
                const float lit = std::clamp((78.4f - 1.6f * std::sqrt(dx * dx + dy * dy)) / 60.0f, 0.0f, 1.0f);
                g.rgba[size_t(y) * 98 + size_t(x)] = (uint32_t(lit * 255.0f + 0.5f) << 24) | (152u << 16) | (60u << 8);
            }
        return g;
    }();
    return glow;
}

// The fame panel's rows down from its top, as the original's (captured 2026-11-29, Mortimer just signed with the
// agency: "Fame" in the large lettering, as "Job" is, the stars 23 under its top, the level's name 41, the friends'
// star power 71). Ours had the heading in the small lettering and the rows closer: TS_FAME_HEADING_OLD=1.
// The inventory tab's heading and what stands under it, as the original's (captured 2026-11-30, the same on five
// pictures): the word "Inventory" in the small lettering at the body's top, 5 right of the sort buttons' edge; the
// items' boxes 25 under the heading's capitals, the sort buttons 27 under. Ours had no heading and drew the boxes and
// the buttons 8 under the body's top, in the heading's place. The word is the game's own (Live.iff STR# 141, its one
// entry, in the game's language: SimPanel::inventory_heading). TS_INVENTORY_HEADING_OLD=1: none, and all 8 down.
static bool inventory_heading_old()
{
    static const bool old = std::getenv("TS_INVENTORY_HEADING_OLD") != nullptr;
    return old;
}
static int inventory_row_dy() { return inventory_heading_old() ? 8 : 25; }
// A tab with nothing to show says nothing, as the original's: its inventory tab with a sort chosen that holds
// nothing is the heading, the sort buttons and an empty body (captured from the original,
// 2026-11-30). Ours wrote "Nothing here" there, and "Nobody" or "Nobody yet" in the relationships tab (the
// owner's word, the same day: both go; the relationships tab's own empty state has not been captured).
// TS_EMPTY_WORDS_OLD=1: the words, as before.
static bool empty_words_old()
{
    static const bool old = std::getenv("TS_EMPTY_WORDS_OLD") != nullptr;
    return old;
}
static int inventory_sort_dy() { return inventory_heading_old() ? 8 : 27; }
// The interests and the relationships tabs' headings, as the original's (captured 2026-11-30,
// with two Sims): the words "Interests" and "Relationships" in the small lettering at the
// inventory heading's place (capitals' top at the body's top, 5 right of the sort column's edge), and what stands
// under them lower for it: the interests' rows begin 21 under the heading's capitals and are 27 apart (the bars'
// tops 22, 49 and 76 under); the relationships' faces 12 under, their four sort buttons 8 under and 21 apart.
// Ours had neither heading: the interests' rows from 1 under the body's top and 28 apart, the faces at the top,
// the sort buttons 4 under and 22 apart. The words are the game's own, in its language (Live.iff STR# 140 and
// STR# 132, the first entry of each: SimPanel::interests_heading, relationships_heading).
// TS_TAB_HEADINGS_OLD=1: neither heading, all where it was.
static bool tab_headings_old()
{
    static const bool old = std::getenv("TS_TAB_HEADINGS_OLD") != nullptr;
    return old;
}
static int interests_dy() { return tab_headings_old() ? 1 : 21; }
static int interests_pitch() { return tab_headings_old() ? 28 : 27; }
static int relations_dy() { return tab_headings_old() ? 0 : 12; }
static int relations_sort_dy() { return tab_headings_old() ? 4 : 8; }
static int relations_sort_pitch() { return tab_headings_old() ? 22 : 21; }

struct FameRows {
    int stars, title, power;
    bool large;
};
static FameRows fame_rows(int top, int sl)
{
    static const bool old = std::getenv("TS_FAME_HEADING_OLD") != nullptr;
    return old ? FameRows{ top + sl + 2, top + sl + 2 + 18, top + 4 * sl + 2, false } : FameRows{ top + 23, top + 41, top + 69, true };
}

// The thumbnail's frame (the original's, the same capture: 45 x 45, corners of about 4, a two-pixel edge, (80, 80,
// 136) outside and (160, 164, 192) inside, on the box's (0, 0, 80)).
static const Image &face_frame()
{
    static const Image frame = [] {
        Image f;
        f.width = f.height = 45;
        f.rgba.assign(size_t(45) * 45, 0u);
        const float half = 22.5f, r = 4.0f;
        for (int y = 0; y < 45; y++)
            for (int x = 0; x < 45; x++) {
                const float qx = std::fabs(float(x) + 0.5f - half) - (half - r), qy = std::fabs(float(y) + 0.5f - half) - (half - r);
                const float out = std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - r;   // (past the edge: above 0)
                f.rgba[size_t(y) * 45 + size_t(x)] = out > 0.0f ? 0u : out > -1.0f ? 0xff885050u : out > -2.0f ? 0xffc0a4a0u : 0xff500000u;
            }
        return f;
    }();
    return frame;
}
constexpr int kTableColumn = 110;   // a table's figure column's width (the Budget window)
constexpr int kRingMax = 12;   // more items than this make a list (the game's pie has eight places; this engine adds Control)
constexpr float kRingRadius = 72;   // the game's 60 at 800 x 600, seen at the Vita's size

int text_x(const std::string &s, float centre)
{
    return int(centre) - ui_font().width(s) / 2;
}

} // namespace

void LotUi::set_hover(uint16_t id, uint32_t guid)
{
    if (id == hover_id_ && guid == hover_guid_)
        return;
    hover_id_ = id;
    hover_guid_ = guid;
    touch();
    hover_name_.clear();
    if (guid)
        hover_name_ = object_menu(content_, guid).object_name;
}

// One level of the menu: the interactions under `prefix` ("" for the top),
// with "Play/Chess" style names folded into submenus.
void LotUi::build_level(const std::string &prefix, const std::string &title)
{
    Level level;
    level.title = title;
    for (const Interaction &it : object_.items) {
        if (it.name.compare(0, prefix.size(), prefix) != 0)
            continue;
        const std::string rest = it.name.substr(prefix.size());
        const size_t slash = rest.find('/');
        const std::string label = slash == std::string::npos ? rest : rest.substr(0, slash);
        if (label.empty())
            continue;
        auto same = std::find_if(level.items.begin(), level.items.end(), [&](const Item &i) { return i.label == label; });
        if (same != level.items.end()) {
            same->submenu = same->submenu || slash != std::string::npos;
            continue;
        }
        level.items.push_back({ label, it.name, slash != std::string::npos });
    }
    if (int(level.items.size()) > kRingMax)
        level.pointed = 0;   // a list starts at its top
    menu_.push_back(std::move(level));
    pad_dx_ = pad_dy_ = 0;   // a new ring: the D-pad starts afresh
}

void LotUi::refresh_hover_actions()
{
    if (!hover_guid_)
        return;
    if (actions_for_ != hover_id_ || ++actions_age_ > 60) {
        actions_for_ = hover_id_;
        actions_age_ = 0;
        touch();
        ObjectMenu m;
        m.object_name = hover_name_;
        probing_ = true;
        actions_ = source_.build ? source_.build(hover_id_, m) && !m.items.empty() : !object_menu(content_, hover_guid_).items.empty();
        probing_ = false;
        ground_only_ = false;
        // An object whose every choice is the ground's own (the Destination object's "Go Here": the
        // rugs of Rugs.iff carry it so a click on one walks the Sim there) has nothing of its own to
        // do: not lit and not the "something to do" cursor, as the floor beside it. By the exe's
        // rule as read (the hover's list not empty) it would light, and did; "the
        // item doesnt have a specific action for me to play out. So it shouldnt highlight on hover"
        // (the user, 2026-11-10 and again 2026-11-11). The click still opens Go Here.
        // TS_RUG_GLOW_OLD=1: lit, as before.
        static const bool rug_old = std::getenv("TS_RUG_GLOW_OLD") != nullptr;
        if (actions_ && source_.build && !rug_old && hover_guid_ != 0x000007C4u) {
            static const std::vector<std::string> ground = [this] {
                std::vector<std::string> names;
                for (const Interaction &i : object_menu(content_, 0x000007C4u).items)
                    names.push_back(i.name);
                return names;
            }();
            bool own = ground.empty();
            for (const Interaction &i : m.items)
                own = own || std::find(ground.begin(), ground.end(), i.name) == ground.end();
            actions_ = own;
            ground_only_ = !own;
        }
    }
}

bool LotUi::open_menu(float x, float y)
{
    touch();
    if (!hover_guid_)
        return false;
    menu_.clear();
    menu_id_ = hover_id_;
    if (source_.build) {
        object_ = ObjectMenu();
        object_.object_name = hover_name_;
        if (!source_.build(hover_id_, object_))
            return false;
    } else {
        object_ = object_menu(content_, hover_guid_);
    }
    if (object_.items.empty()) {
        message(object_.object_name.empty() ? std::string(tr("Nothing to do here")) : trf("%s: nothing to do", object_.object_name.c_str()));
        return false;
    }
    menu_x_ = x;
    menu_y_ = y;
    build_level("", object_.object_name);
    return true;
}

bool LotUi::menu_is_list() const
{
    return !menu_.empty() && int(menu_.back().items.size()) > kRingMax;
}

void LotUi::ring_middle(float &x, float &y) const
{
    x = std::clamp(menu_x_, kRingRadius + 170, float(screen_w_) - kRingRadius - 170);
    const int n = menu_.empty() ? 0 : int(menu_.back().items.size());
    const float row = float(ui_font().line_height() + 4);   // (a stacked choice's room)
    y = std::clamp(menu_y_, kRingRadius + 70 + row * float(ring_stacked(n, true)),
                   float(screen_h_) - kRingRadius - 50 - row * float(ring_stacked(n, false)));
}

void LotUi::ring_position(int index, int count, float &x, float &y) const
{
    // As the game (FreeSO UIPieMenu): the directions clockwise from the top at a fixed
    // radius; the top button sits above its point, the bottom one below, the others
    // reach out sideways from it.
    float cx, cy;
    ring_middle(cx, cy);
    const int dirs = ring_directions(count);
    const float dir = 2 * kPi * float(index) / float(dirs);
    const float px = cx + std::sin(dir) * kRingRadius, py = cy - std::cos(dir) * kRingRadius;
    const Font &font = ui_font();
    float w = 40;
    if (!menu_.empty() && size_t(index) < menu_.back().items.size()) {
        const Item &item = menu_.back().items[size_t(index)];
        w = float(font.width(item.label) + 16);
    }
    const float h = float(font.line_height() + 4);
    if (index >= dirs) {   // after the eighth: stacked over the top one and under the bottom one in turn
        const int k = (index - dirs) / 2;
        x = cx;
        y = (index - dirs) % 2 == 0 ? cy - kRingRadius - h * (float(k) + 1.5f) : cy + kRingRadius + h * (float(k) + 1.5f);
        return;
    }
    if (index == 0) {
        x = px;
        y = py - h / 2;
    } else if (index == dirs / 2) {
        x = px;
        y = py + h / 2;
    } else if (index < dirs / 2) {
        x = px + w / 2;
        y = py;
    } else {
        x = px - w / 2;
        y = py;
    }
}

void LotUi::list_box(const Level &level, int &x, int &y, int &w, int &row, int &rows) const
{
    const Font &font = ui_font();
    row = font.line_height() + 8;
    w = font.width(level.title) + 24;
    for (const Item &i : level.items)
        w = std::max(w, font.width(i.label) + 44);
    const int title_h = row + 4;
    rows = std::max(1, std::min(int(level.items.size()), (screen_h_ - 120 - title_h) / row));
    // Beside the cursor, on whichever side has room.
    x = int(menu_x_) + 24;
    if (x + w > screen_w_ - 8)
        x = std::max(8, int(menu_x_) - 24 - w);
    y = std::clamp(int(menu_y_) - (rows * row) / 2, 40, std::max(40, screen_h_ - 48 - rows * row - title_h)) + title_h;
}

void LotUi::aim(float dx, float dy)
{
    if (menu_.empty() || menu_is_list() || dx * dx + dy * dy < 0.25f) {
        if (stick_out_) {
            stick_out_ = false;
            touch();
        }
        return;
    }
    touch();
    Level &level = menu_.back();
    const int n = int(level.items.size());
    // The item whose direction is nearest the stick's. Past the eighth they are stacked over the top
    // one and under the bottom one, in the same direction: the stick let go and pushed that way again
    // steps to the next of them, round to the first ("Invite to Old Town" over "Brag..." couldn't be
    // reached with the stick: the user's report, 2026-11-10; the pad already did this, aim_pad).
    // TS_RING_STICK_OLD=1: the ring's own only, as before.
    static const bool stick_old = std::getenv("TS_RING_STICK_OLD") != nullptr;
    const float want = std::atan2(dy, dx);
    float best_diff = 1e9f, best_angle = 0;
    int best = -1;
    for (int i = 0; i < n; i++) {
        const float at = ring_angle(i, n);
        const float diff = std::fabs(std::remainder(at - want, 2 * kPi));
        if (diff < best_diff) {
            best_diff = diff;
            best_angle = at;
            best = i;
        }
    }
    const bool fresh = !stick_out_;
    stick_out_ = true;
    if (best < 0)
        return;
    if (stick_old) {
        level.pointed = best;
        return;
    }
    std::vector<int> same;   // that direction's choices, the ring's first
    for (int i = 0; i < n; i++)
        if (std::fabs(std::remainder(ring_angle(i, n) - best_angle, 2 * kPi)) < 0.01f)
            same.push_back(i);
    const auto at = std::find(same.begin(), same.end(), level.pointed);
    if (at == same.end())
        level.pointed = best;
    else if (fresh)
        level.pointed = same[size_t(at - same.begin() + 1) % same.size()];
}

void LotUi::aim_pad(int dx, int dy)
{
    touch();
    if (menu_.empty() || menu_is_list() || (!dx && !dy))
        return;
    Level &level = menu_.back();
    const int n = int(level.items.size());
    // Items within 70 degrees of the direction, nearest first (by angle).
    const float want = std::atan2(float(dy), float(dx));
    std::vector<std::pair<float, int>> near;
    for (int i = 0; i < n; i++) {
        const float at = ring_angle(i, n);   // as ring_position places them
        float diff = std::fabs(std::remainder(at - want, 2 * kPi));
        if (diff <= kPi * 70 / 180)
            near.emplace_back(diff, i);
    }
    if (near.empty())
        return;
    std::sort(near.begin(), near.end());
    // The same direction again, on one of them: the next one along (round to the first).
    const bool again = dx == pad_dx_ && dy == pad_dy_;
    pad_dx_ = dx;
    pad_dy_ = dy;
    if (again)
        for (size_t k = 0; k < near.size(); k++)
            if (near[k].second == level.pointed) {
                level.pointed = near[(k + 1) % near.size()].second;
                return;
            }
    level.pointed = near[0].second;
}

bool LotUi::ring_centre(float &x, float &y, float &radius) const
{
    if (menu_.empty() || menu_is_list())
        return false;
    const int n = int(menu_.back().items.size());
    (void)n;
    ring_middle(x, y);
    radius = kRingRadius;
    return true;
}

bool LotUi::ring_pointed_angle(float &angle) const
{
    if (menu_.empty() || menu_is_list() || menu_.back().pointed < 0)
        return false;
    const int n = int(menu_.back().items.size());
    angle = ring_angle(menu_.back().pointed, n);   // as ring_position places them
    return true;
}

void LotUi::step(int delta)
{
    touch();
    if (menu_.empty())
        return;
    Level &level = menu_.back();
    const int n = int(level.items.size());
    level.pointed = level.pointed < 0 ? 0 : ((level.pointed + delta) % n + n) % n;
}

bool LotUi::aim_at(float x, float y)
{
    touch();
    if (menu_.empty())
        return false;
    Level &level = menu_.back();
    const int n = int(level.items.size());
    if (menu_is_list()) {
        int bx, by, bw, row, rows;
        list_box(level, bx, by, bw, row, rows);
        if (x < bx || x >= bx + bw || y < by || y >= by + rows * row)
            return false;
        const int i = level.scroll + int(y - float(by)) / row;
        if (i < 0 || i >= n)
            return false;
        level.pointed = i;
        return true;
    }
    // The choice whose words are under the point; else the nearest within 48 pixels of its words
    // (the 2026-10-27 Vita test: hard to hit with a thumb), the words' middle settling a tie.
    // Further away, nothing: a tap out there closes the menu. (Ours took the first choice in ring
    // order within 12 pixels of its words: with a TV's six choices the side ones sit closer than
    // that, and "Turn Off" pressed on its words queued "Switch to Horror", the user's report
    // 2026-11-06.)
    int best = -1;
    float best_d = 48, best_centre = 1e9f;
    for (int i = 0; i < n; i++) {
        float ix, iy;
        ring_position(i, n, ix, iy);
        const Item &it = level.items[size_t(i)];
        const float half_w = float(ui_font().width(it.label) / 2 + 8), half_h = float(ui_font().line_height() / 2 + 2);
        const float dx = std::max(0.0f, std::fabs(x - ix) - half_w), dy = std::max(0.0f, std::fabs(y - iy) - half_h);
        const float d = std::sqrt(dx * dx + dy * dy);
        const float centre = (x - ix) * (x - ix) + (y - iy) * (y - iy);
        if (d < best_d || (d == best_d && best >= 0 && centre < best_centre)) {
            best_d = d;
            best_centre = centre;
            best = i;
        }
    }
    if (best >= 0) {
        level.pointed = best;
        return true;
    }
    return false;
}

void LotUi::choose()
{
    touch();
    if (menu_.empty() || menu_.back().pointed < 0)
        return;
    const Level &level = menu_.back();
    const Item item = level.items[size_t(level.pointed)];
    if (item.submenu) {
        std::string prefix;
        for (size_t i = 1; i < menu_.size(); i++)
            prefix += menu_[i].title + "/";
        build_level(prefix + item.label + "/", item.label);
        return;
    }
    if (source_.chosen) {
        for (const Interaction &it : object_.items)
            if (it.name == item.full) {
                source_.chosen(menu_id_, it);
                break;
            }
        close_menu();
        return;
    }
    // Without the SimAntics VM there is nobody to do it yet.
    message(object_.object_name + ": \"" + item.full + "\" - runs once the game's code (SimAntics) runs", 4);
    close_menu();
}

void LotUi::back()
{
    touch();
    if (!menu_.empty())
        menu_.pop_back();
}

void LotUi::close_menu()
{
    touch();
    menu_.clear();
}

void LotUi::show_dialog(DialogView d)
{
    d.title = tr(d.title);
    d.message = tr(d.message);
    if (!d.footer_as_is)
        d.footer = tr(d.footer);
    for (std::string &b : d.buttons)
        b = tr(b);
    for (DialogView::TableRow &r : d.table)
        r.label = tr(r.label);
    for (DialogView::LineControl &c : d.controls)
        c.text = tr(c.text);
    dialog_ = std::move(d);
    // (Opened pointing at a line that can't be chosen: the next that can.)
    for (size_t k = 0; k < dialog_.buttons.size() && dialog_disabled(dialog_.pointed); k++)
        dialog_.pointed = (dialog_.pointed + 1) % int(dialog_.buttons.size());
    touch();
}

void LotUi::message(const std::string &text, float seconds, bool as_is)
{
    touch();
    message_ = as_is ? text : std::string(tr(text));
    message_left_ = seconds;
}

void LotUi::update(float dt)
{
    if (message_left_ > 0) {
        message_left_ = std::max(0.0f, message_left_ - dt);
        if (message_left_ == 0)   // (gone: the one visible change here)
            touch();
    }
}

bool LotUi::same_panel(const SimPanel &a, const SimPanel &b)
{
    auto same_cmd = [](const DrawCmd &x, const DrawCmd &y) {
        if (x.kind != y.kind || x.image != y.image || x.x != y.x || x.y != y.y || x.src_x != y.src_x || x.src_y != y.src_y ||
            x.src_w != y.src_w || x.src_h != y.src_h || x.flip_h != y.flip_h || x.flip_v != y.flip_v || x.half_w != y.half_w ||
            x.half_h != y.half_h || x.color != y.color)
            return false;
        for (int k = 0; k < 3; k++)
            if (x.px[k] != y.px[k] || x.py[k] != y.py[k])
                return false;
        return true;
    };
    if (a.pet != b.pet)
        return false;
    for (int i = 0; i < 3; i++)
        if (a.pet_skills[i] != b.pet_skills[i] || a.pet_skill_names[i] != b.pet_skill_names[i])
            return false;
    for (int i = 0; i < 5; i++)
        if (a.pet_traits[i] != b.pet_traits[i])
            return false;
    if (a.shown != b.shown || a.name != b.name || a.doing != b.doing || a.zodiac != b.zodiac || a.zodiac_index != b.zodiac_index ||
        a.job != b.job || a.career != b.career || a.career_id != b.career_id || a.salary != b.salary || a.performance != b.performance ||
        a.job_level != b.job_level || a.job_levels != b.job_levels || a.work_start != b.work_start || a.work_end != b.work_end ||
        a.fame != b.fame || a.fame_level != b.fame_level || a.fame_title != b.fame_title || a.fame_heading != b.fame_heading ||
        a.friends_star_power != b.friends_star_power || a.funds != b.funds || a.net_worth != b.net_worth ||
        a.friends != b.friends || a.family != b.family || a.mood != b.mood || a.child != b.child ||
        a.sqft != b.sqft || a.bedrooms != b.bedrooms || a.bathrooms != b.bathrooms || a.lot_word != b.lot_word ||
        !std::equal(std::begin(a.house_bars), std::end(a.house_bars), std::begin(b.house_bars)))
        return false;
    for (int i = 0; i < 8; i++)
        if (a.needs[i] != b.needs[i] || a.trends[i] != b.trends[i])
            return false;
    for (int i = 0; i < 5; i++)
        if (a.personality[i] != b.personality[i])
            return false;
    for (int i = 0; i < 6; i++)
        if (a.skills[i] != b.skills[i] || a.fame_need[i] != b.fame_need[i])
            return false;
    for (int i = 0; i < 7; i++)
        if (a.next_need[i] != b.next_need[i])
            return false;
    for (int i = 0; i < 15; i++)
        if (a.interests[i] != b.interests[i])
            return false;
    if (a.queue != b.queue || a.queue_cancelled != b.queue_cancelled || a.queue_icons.size() != b.queue_icons.size())
        return false;
    for (size_t i = 0; i < a.queue_icons.size(); i++) {
        if (a.queue_icons[i].size() != b.queue_icons[i].size())
            return false;
        for (size_t k = 0; k < a.queue_icons[i].size(); k++)
            if (!same_cmd(a.queue_icons[i][k], b.queue_icons[i][k]))
                return false;
    }
    if (a.relations.size() != b.relations.size() || a.members.size() != b.members.size() || a.items.size() != b.items.size())
        return false;
    for (size_t i = 0; i < a.relations.size(); i++) {
        const SimPanel::Relation &x = a.relations[i], &y = b.relations[i];
        if (x.name != y.name || x.daily != y.daily || x.love != y.love || x.deep_love != y.deep_love || x.lifetime != y.lifetime || x.family != y.family ||
            x.mutual_friend != y.mutual_friend || x.famous != y.famous || x.face != y.face)
            return false;
    }
    for (size_t i = 0; i < a.members.size(); i++) {
        const SimPanel::Member &x = a.members[i], &y = b.members[i];
        if (x.id != y.id || x.name != y.name || x.selected != y.selected || x.away != y.away || x.pet != y.pet)
            return false;
    }
    for (size_t i = 0; i < a.items.size(); i++) {
        const SimPanel::Item &x = a.items[i], &y = b.items[i];
        if (x.kind != y.kind || x.name != y.name || x.count != y.count || x.picture != y.picture)
            return false;
    }
    return true;
}

// Bottom left: the Sim's name and needs as bars (green above the middle, red
// below); top left: what they are doing and what is queued after it.
LotUi::PanelLayout LotUi::panel_layout() const
{
    const int line = ui_font().line_height();
    PanelLayout l;
    l.face = 45;   // the game's face pictures are 35 x 41, shown at their own size
    l.tab = 28;
    // Expanded: the selected Sim's name and face on the left, the tab buttons in a row
    // along the top, what the tab shows underneath. Collapsed: the family's faces in a
    // row, their names over them.
    const int body_h = 4 * 23 + 4;   // the needs: four rows of a name over a bar (the game's spacing)
    const int bottom = show_hints ? line + 8 + 6 : 8;   // above the controls bar, or the screen's edge
    l.x = 8;
    if (panel_collapsed) {
        const int n = std::max<int>(1, int(sim_.members.size()));
        l.h = 8 + l.face + 8;   // just the faces (no box, no names: cleaner)
        l.w = 8 + n * (l.face + 8);
        l.y = screen_h_ - bottom - l.h;
        l.face_x = l.x + 8;
        l.face_y = l.y + 8;
        l.tabs_x = l.tabs_y = l.body_x = l.body_y = l.body_w = 0;
        return l;
    }
    // This UI's compact panel (the user's design, 2026-11-01: the original's row of every
    // face is not wanted open): the selected Sim's name and face on the left, then the tab
    // cluster (the mood meter with the Mood button, and the other tabs' buttons in two
    // columns), then what the tab shows. The whole family shows when that face is pressed
    // (the panel collapsed to the row of faces).
    l.h = 6 + body_h + 6;   // no tab titles: the buttons say which it is
    l.y = screen_h_ - bottom - l.h;   // above the controls bar
    l.face_x = l.x + 8;
    l.face_y = l.y + (l.h - l.face) / 2;   // the face centred in the height, the name under it
    l.tabs_x = l.face_x + l.face + 10;
    // The face's frame (3 wider than the face all round) with the same space each side of it: to the panel's
    // left edge, and to the tab cluster's capsule. The capsule's edge is a curve, nearest the frame at its
    // middle and 5 further at its corners: the space taken as its mean beside the frame (1.5: by eye the gap
    // is the whole crescent, not its narrowest). It stood 5 from the panel's edge and 7 from the capsule's
    // nearest: "the space of the ui on the left is smaller to the space on the right" (the user, 2026-11-26).
    // Now 7 and 6 at the nearest, 11 at the corners. TS_PANEL_FACE_OLD=1: as before.
    static const bool face_old = std::getenv("TS_PANEL_FACE_OLD") != nullptr;
    if (!face_old) {
        const int frame = l.face + 6;
        if (const Image *g = panel_art_.gadget; g && g != gadget_inset_of_ && g->has_pixels()) {
            // (kept: a trim may let the picture's pixels go)
            int sum = 0, rows = 0;
            const int top = std::max(0, (g->height - frame) / 2), end = std::min(g->height, top + frame);
            for (int y = top; y < end; y++)
                for (int x = 0; x < g->width; x++)
                    if ((g->rgba[size_t(y) * size_t(g->width) + size_t(x)] >> 24) > 128) {
                        sum += x;
                        rows++;
                        break;
                    }
            gadget_inset_ = rows ? (sum + rows / 2) / rows : 0;
            gadget_inset_of_ = g;
        }
        const int gap = (5 + 7 + gadget_inset_ + 1) / 2;
        l.face_x = l.x + gap + 3;
        l.tabs_x = l.x + 2 * gap + frame - gadget_inset_;
    }
    l.tabs_y = l.y + (l.h - 100) / 2;
    l.body_x = l.tabs_x + 108 + 10;
    l.body_y = l.y + 8;
    l.body_w = 2 * 120 + 16;   // two columns of needs
    if (panel_tab == kTabInterests)   // five columns of icons and bars: as wide as the screen allows (at the panel's size)
        l.body_w = std::max(l.body_w, l.x + int(float(screen_w_ - l.x) / std::max(1.0f, panel_scale)) - l.body_x - 16);
    l.w = l.body_x + l.body_w + 8 - l.x;
    return l;
}

void LotUi::panel_unscale(float &x, float &y) const
{
    if (panel_scale == 1.0f)
        return;
    const PanelLayout l = panel_layout();
    const float ox = float(l.x), oy = float(l.y + l.h);
    x = ox + (x - ox) / panel_scale;
    y = oy + (y - oy) / panel_scale;
}

// A picture enlarged by `s`, smoothly: each new pixel the four nearest of the picture's mixed by how near (bilinear),
// their colours weighted by how opaque (no dark rim where an edge meets the clear: the lettering's, the frames').
const Image *LotUi::scaled_copy(const Image &src, float s) const
{
    if (!src.has_pixels())
        return nullptr;
    uint32_t sample = 2166136261u;   // (a few pixels: a picture let go and another made at its address is told apart)
    const size_t n = src.rgba.size();
    for (size_t k = 0; k < 16; k++)
        sample = (sample ^ src.rgba[(k * 2654435761u) % n]) * 16777619u;
    const ScaledKey key{ &src, src.width, src.height, sample, int(s * 100 + 0.5f) };
    if (auto it = scaled_.find(key); it != scaled_.end())
        return &it->second;
    if (scaled_.size() > 400) {   // (pictures come and go: faces, a tab's items) all let go, made again as drawn
        std::vector<const Image *> gone;
        for (const auto &[k, img] : scaled_)
            gone.push_back(&img);
        if (forget_images)
            forget_images(gone);
        scaled_.clear();
    }
    Image out;
    out.width = std::max(1, int(float(src.width) * s + 0.5f));
    out.height = std::max(1, int(float(src.height) * s + 0.5f));
    out.rgba.resize(size_t(out.width) * size_t(out.height));
    const float kx = float(src.width) / float(out.width), ky = float(src.height) / float(out.height);
    for (int y = 0; y < out.height; y++) {
        const float fy = std::clamp((float(y) + 0.5f) * ky - 0.5f, 0.0f, float(src.height - 1));
        const int y0 = int(fy), y1 = std::min(y0 + 1, src.height - 1);
        const float wy = fy - float(y0);
        for (int x = 0; x < out.width; x++) {
            const float fx = std::clamp((float(x) + 0.5f) * kx - 0.5f, 0.0f, float(src.width - 1));
            const int x0 = int(fx), x1 = std::min(x0 + 1, src.width - 1);
            const float wx = fx - float(x0);
            const uint32_t p[4] = { src.rgba[size_t(y0) * size_t(src.width) + size_t(x0)], src.rgba[size_t(y0) * size_t(src.width) + size_t(x1)],
                                    src.rgba[size_t(y1) * size_t(src.width) + size_t(x0)], src.rgba[size_t(y1) * size_t(src.width) + size_t(x1)] };
            const float w[4] = { (1 - wx) * (1 - wy), wx * (1 - wy), (1 - wx) * wy, wx * wy };
            float a = 0, r = 0, g = 0, b = 0;
            for (int k = 0; k < 4; k++) {
                const float pa = float(p[k] >> 24) * w[k];
                a += pa;
                r += float(p[k] & 0xff) * pa;
                g += float((p[k] >> 8) & 0xff) * pa;
                b += float((p[k] >> 16) & 0xff) * pa;
            }
            uint32_t px = 0;
            if (a > 0.5f)
                px = uint32_t(std::min(255.0f, a + 0.5f)) << 24 | uint32_t(std::min(255.0f, b / a + 0.5f)) << 16 |
                     uint32_t(std::min(255.0f, g / a + 0.5f)) << 8 | uint32_t(std::min(255.0f, r / a + 0.5f));
            out.rgba[size_t(y) * size_t(out.width) + size_t(x)] = px;
        }
    }
    return &scaled_.emplace(key, std::move(out)).first->second;
}

void LotUi::scale_panel_draws(DrawList &out, size_t from, size_t to) const
{
    if (panel_scale == 1.0f || from >= to)
        return;
    const float s = panel_scale;
    const PanelLayout l = panel_layout();
    const float ox = float(l.x), oy = float(l.y + l.h);
    auto X = [&](float x) { return ox + (x - ox) * s; };
    auto Y = [&](float y) { return oy + (y - oy) * s; };
    auto R = [](float v) { return int(std::floor(v + 0.5f)); };
    to = std::min(to, out.cmds.size());
    // The lettering: each text moved whole by where its anchor goes, kept at its own size (TS_PANEL_TEXT_SCALED=1:
    // enlarged with the rest).
    std::vector<int> text_of(to - from, -1);
    if (&out == text_blocks_of_ && !std::getenv("TS_PANEL_TEXT_SCALED"))
        for (size_t b = 0; b < text_blocks_.size(); b++)
            for (size_t i = std::max(from, text_blocks_[b].from); i < std::min(to, text_blocks_[b].to); i++)
                text_of[i - from] = int(b);
    for (size_t i = from; i < to; i++) {
        DrawCmd &c = out.cmds[i];
        if (const int b = text_of[i - from]; b >= 0) {
            const TextBlock &t = text_blocks_[size_t(b)];
            c.x += R(X(float(t.anchor_x))) - t.anchor_x;
            c.y += R(Y(float(t.mid_y))) - t.mid_y;
            continue;
        }
        switch (c.kind) {
        case DrawKind::Sprite: {
            if (!c.image)
                break;
            const Image &small = *c.image;
            const Image *big = scaled_copy(small, s);
            // Where the part drawn begins on screen (x, y are the whole picture's corner, mirrored as drawn).
            const int left = c.flip_h ? c.x + (small.width - c.src_x - c.src_w) : c.x + c.src_x;
            const int top = c.flip_v ? c.y + (small.height - c.src_y - c.src_h) : c.y + c.src_y;
            const int nl = R(X(float(left))), nt = R(Y(float(top)));
            const int nr = R(X(float(left + c.src_w))), nb = R(Y(float(top + c.src_h)));
            if (!big) {   // (its pixels let go: drawn at its own size where the enlarged one would begin)
                c.x = nl - (c.flip_h ? small.width - c.src_x - c.src_w : c.src_x);
                c.y = nt - (c.flip_v ? small.height - c.src_y - c.src_h : c.src_y);
                break;
            }
            const float kx = float(big->width) / float(std::max(1, small.width)), ky = float(big->height) / float(std::max(1, small.height));
            const int sx = std::clamp(R(float(c.src_x) * kx), 0, big->width), sy = std::clamp(R(float(c.src_y) * ky), 0, big->height);
            const int sw = std::clamp(nr - nl, 0, big->width - sx), sh = std::clamp(nb - nt, 0, big->height - sy);
            c.image = big;
            c.src_x = sx, c.src_y = sy, c.src_w = sw, c.src_h = sh;
            c.x = nl - (c.flip_h ? big->width - sx - sw : sx);
            c.y = nt - (c.flip_v ? big->height - sy - sh : sy);
            break;
        }
        case DrawKind::Rect: {
            const int nx = R(X(float(c.x))), ny = R(Y(float(c.y)));
            c.half_w = std::max(1, R(X(float(c.x + c.half_w))) - nx);
            c.half_h = std::max(1, R(Y(float(c.y + c.half_h))) - ny);
            c.x = nx, c.y = ny;
            break;
        }
        case DrawKind::Diamond:
            c.x = R(X(float(c.x))), c.y = R(Y(float(c.y)));
            c.half_w = R(float(c.half_w) * s), c.half_h = R(float(c.half_h) * s);
            break;
        case DrawKind::Triangle:
            for (int k = 0; k < 3; k++)
                c.px[k] = X(c.px[k]), c.py[k] = Y(c.py[k]);
            break;
        default:
            break;
        }
    }
}

std::vector<LotUi::FaceBox> LotUi::face_boxes() const
{
    std::vector<FaceBox> out(sim_.members.size());
    if (!sim_.shown)
        return out;
    const PanelLayout l = panel_layout();
    for (size_t i = 0; i < sim_.members.size(); i++) {
        if (panel_collapsed)   // the row of the whole family
            out[i] = { l.face_x + int(i) * (l.face + 8), l.face_y, l.face };
        else if (sim_.members[i].selected)   // open: the selected Sim alone
            out[i] = { l.face_x, l.face_y, l.face };
    }
    return out;
}

int LotUi::panel_button_at(float x, float y) const
{
    if (!sim_.shown)
        return -1;
    {   // the action queue along the top (as drawn in draw_sim_panel): touching one cancels it
        const Font &font = ui_font();
        const int line = font.line_height(), qy = line + 14;
        int qx = 8;
        // A margin round each (a finger a little off still cancels it), and a touch in the strip's
        // band that misses them all is the strip's, not the lot's behind (the 2026-11-01 report:
        // cancelling by touch opened a pie menu on something behind).
        constexpr int kSlack = 8;
        int band_h = 0;
        for (size_t i = 0; i < sim_.queue.size() && i < 6; i++) {
            const bool icon = !queue_words && i < sim_.queue_icons.size() && !sim_.queue_icons[i].empty();
            const int w = icon ? kQueueIcon + 6 : font.width(sim_.queue[i]) + 16, h = icon ? kQueueIcon + 6 : line + 8;
            if (x >= qx - kSlack && x < qx + w + kSlack && y >= qy - kSlack && y < qy + h + kSlack)
                return kPanelQueue + int(i);
            qx += icon ? kQueueIcon + 12 : w + 6;
            band_h = std::max(band_h, h);
        }
        if (band_h && x >= 0 && x < qx + kSlack && y >= qy - kSlack && y < qy + band_h + kSlack)
            return kPanelNothing;
    }
    panel_unscale(x, y);   // (the panel at its size: the touch taken back to the panel's own)
    // A face with half the gap round it (4 of the 8 pixels between faces), so a finger a little
    // off one still takes it (the 2026-10-27 Vita test: touches there went through to the lot).
    const auto boxes = face_boxes();
    constexpr int kAround = 4;
    for (size_t i = 0; i < boxes.size(); i++)
        if (boxes[i].size && x >= boxes[i].x - kAround && x < boxes[i].x + boxes[i].size + kAround &&
            y >= boxes[i].y - kAround && y < boxes[i].y + boxes[i].size + kAround)
            return kPanelFace + int(i);
    if (panel_collapsed)
        return -1;
    const PanelLayout l = panel_layout();
    if (panel_tab == kTabInventory)   // the sort buttons in a column by the tab cluster
        for (int i = 0; i < 3; i++)
            if (x >= l.tabs_x + kSortX - 2 && x < l.tabs_x + kSortX + kSortW + 2 && y >= l.body_y + inventory_sort_dy() + 22 * i &&
                y < l.body_y + inventory_sort_dy() + 24 + 22 * i)
                return kPanelSort + i;
    if (panel_tab == kTabRelationships)   // the four sort buttons in a column by the tab cluster, as the inventory's
        for (int i = 0; i < 4; i++)
            if (x >= l.tabs_x + kSortX - 2 && x < l.tabs_x + kSortX + kSortW + 2 && y >= l.body_y + relations_sort_dy() + relations_sort_pitch() * i &&
                y < l.body_y + relations_sort_dy() + relations_sort_pitch() * (i + 1))
                return kRelSort + i;
    // The pager: more than five in the row, four shown and the last place the page number with the
    // two arrows under it, each half of that place a finger's target (the whole height of the row).
    if ((panel_tab == kTabRelationships && relations_shown().size() > 5) ||
        (panel_tab == kTabInventory && inventory_items().size() > 5)) {
        const RowPlaces r = panel_tab == kTabRelationships ? row_places(l, 46, 40, true) : row_places(l, 42, 38, true);
        const int row_top = l.body_y + (panel_tab == kTabRelationships ? relations_dy() : 0);
        if (y >= row_top && y < row_top + 70) {
            if (x >= r.left_arrow - 8 && x < r.left_arrow + kArrowW + 3)
                return kRelationPrev;
            if (x >= r.right_arrow - 3 && x < r.right_arrow + kArrowW + 8)
                return kRelationNext;
        }
    }
    if (panel_tab == kTabInventory && y >= l.body_y + inventory_row_dy() - 4 && y < l.body_y + inventory_row_dy() + 38 + 18) {   // an item of the row (as drawn below)
        const RowPlaces r = row_places(l, 42, 38, inventory_items().size() > 5);
        for (int slot = 0; slot < 5; slot++)
            if (x >= r.first + slot * 42 - 2 && x < r.first + slot * 42 + 40 && item_at(slot))
                return kPanelItem + slot;
    }
    if (panel_tab == kTabRelationships && y >= l.body_y + relations_dy() && y < l.body_y + relations_dy() + 70) {   // a face of the row (as drawn below)
        const int pages = relations_shown().size() > 5 ? 2 : 1;
        const RowPlaces r = row_places(l, 46, 40, pages > 1);
        for (int slot = 0; slot < 5; slot++)
            if (x >= r.first + slot * 46 - 3 && x < r.first + slot * 46 + 43 && relation_at(slot) >= 0)
                return kPanelRelation + slot;
    }
    // The fame panel's parts explained, as the original's (in the exe every
    // skill's name, the fame title and the star power's smiley open the popup; the Superstar audit,
    // 2026-11-18): the title's part 0, the star power 3, the skills 4-9 (as the job tab's numbers).
    if (panel_tab == kTabJob && sim_.fame && !std::getenv("TS_FAME_INFO_OLD")) {
        const Font &small = ui_font_small();
        const int sl = small.line_height(), bx = l.body_x, top = l.body_y;
        const int skills_w = 66 + 4 + 10 * 4, skills_x = bx + l.body_w - skills_w, pitch = std::max(sl, 15);
        if (x >= skills_x - 2 && x < bx + l.body_w + 4 && y >= top && y < top + 6 * pitch)
            return kPanelJobInfo + 4 + std::clamp(int((y - float(top)) / float(pitch)), 0, 5);
        if (x >= bx - 2 && x < skills_x - 6) {
            const int fy = fame_rows(top, sl).power;
            if (y >= top - 2 && y < fy - 2)
                return kPanelJobInfo;       // the heading, the stars, the level's name
            if (y >= fy - 2 && y < fy + 24)
                return kPanelJobInfo + 3;   // the friends' star power
        }
    }
    if (panel_tab == kTabJob && !sim_.fame && !std::getenv("TS_JOB_PANEL_OLD")) {   // the job tab's parts explained (as drawn below)
        const Font &small = ui_font_small();
        const int sl = small.line_height(), bx = l.body_x, top = l.body_y, y1 = top + 22 + 2;
        const int skills_w = 66 + 4 + 10 * 4, skills_x = bx + l.body_w - skills_w, pitch = std::max(sl, 15);
        if (x >= skills_x - 2 && x < bx + l.body_w + 4 && y >= top && y < top + 6 * pitch)
            return kPanelJobInfo + 4 + std::clamp(int((y - float(top)) / float(pitch)), 0, 5);
        if (x >= bx - 2 && x < skills_x - 6) {
            if (y >= top - 2 && y < y1 + sl + 1)
                return kPanelJobInfo;   // the picture, "Job" and the title
            for (int k = 1; k <= 3; k++)
                if (y >= y1 + k * (sl + 2) - 1 && y < y1 + (k + 1) * (sl + 2) - 1)
                    return kPanelJobInfo + k;
        }
    }
    if (panel_tab == kTabPersonality && !sim_.zodiac.empty()) {   // the sign line: a touch opens the game's About <sign>
        const int row = ui_font().line_height(), cy = personality_sign_y(l.body_y);
        if (std::getenv("TS_PERSONALITY_OLD")) {
            const Font &small = ui_font_small();
            const int srow = small.line_height() + 1, sy = l.body_y + 5 * (srow + 1) + 2;
            if (x >= l.body_x && x < l.body_x + 200 && y >= sy - 2 && y < sy + srow + 2)
                return kPanelSign;
        } else if (x >= l.body_x && x < l.body_x + 160 && y >= cy - 2 && y < cy + row + 2)
            return kPanelSign;
    }
    if (panel_tab == kTabHouse && std::getenv("TS_HOUSE_PANEL_OLD")) {   // the Friends row: a touch asks what the count is (the game's About box)
        const Font &small = ui_font_small();
        const int row = small.line_height() + 1, cy = l.body_y + 2 * (row + 4);
        if (x >= l.body_x && x < l.body_x + 220 && y >= cy - 2 && y < cy + row + 2)
            return kPanelFriends;
    }
    for (int i = 0; i < kTabs; i++) {
        int cx, cy;
        tab_cell(i, cx, cy);
        if (std::abs(x - float(l.tabs_x + cx)) < 15 && std::abs(y - float(l.tabs_y + cy)) < 15)
            return i;
    }
    return -1;
}

bool LotUi::panel_contains(float x, float y) const
{
    if (!sim_.shown)
        return false;
    if (panel_button_at(x, y) >= 0)
        return true;
    panel_unscale(x, y);
    const PanelLayout l = panel_layout();
    if (x >= l.x && x < l.x + l.w && y >= l.y && y < l.y + l.h)
        return true;
    return !panel_collapsed && x >= l.tabs_x && x < l.tabs_x + 108 && y >= l.tabs_y && y < l.tabs_y + 100;
}

int LotUi::personality_sign_y(int top) const
{
    return top + 4 * kPersonalityPitch + 16 - ui_font().line_height();
}

void LotUi::tab_cell(int tab, int &cx, int &cy)
{
    // Centres in LiveGadget (108 x 100): the mood button in the capsule's middle, the
    // others in the slots as the game has them.
    switch (tab) {
    case kTabMood: cx = 23; cy = 50; break;
    case kTabInterests: cx = 57; cy = 20; break;
    case kTabRelationships: cx = 89; cy = 20; break;
    case kTabPersonality: cx = 57; cy = 50; break;
    case kTabJob: cx = 89; cy = 50; break;
    case kTabInventory: cx = 57; cy = 82; break;
    default: cx = 89; cy = 82; break;   // house
    }
}

// The panel's pager in a row's last place (x, y, w wide): the page number, then the game's scroll
// arrows (the catalogue's) side by side under it, each dimmed at its end. Ours were a small "<" and
// ">" at the panel's top corner, which the user couldn't find (2026-11-04).
void LotUi::draw_pager(DrawList &out, int left_x, int right_x, int y, int h, int page, int pages) const
{
    // Either side of the row (row_places: as far from the pictures as they are from each other; the tap target the row's height): a clean
    // drawn arrow centred on the pictures, dimmed when there's no page that way; the page number
    // under the right one. (The game's catalogue scroll arrows were thin, fringed blue by their
    // colour key and side by side, hard to touch: the user, 2026-11-04.)
    const Font &small = ui_font_small();
    constexpr uint32_t kLit = 0xfff0e8e0u, kOff = 0xff806860u, kEdge = 0xff401000u;
    const int ah = std::min(h, 34), ay = y + (h - ah) / 2;
    out.sprite(page_arrow(kArrowW, ah, false, page > 0 ? kLit : kOff, kEdge), left_x, ay);
    out.sprite(page_arrow(kArrowW, ah, true, page + 1 < pages ? kLit : kOff, kEdge), right_x, ay);
    const std::string pn = std::to_string(page + 1) + "/" + std::to_string(pages);
    const size_t pn_from = out.cmds.size();
    small.draw(out, right_x + (kArrowW - small.width(pn)) / 2, y + h + 4, pn, kWhite);
    note_text(out, pn_from, right_x + (kArrowW - small.width(pn)) / 2, y + h + 4, small.width(pn), small.line_height(), kAlignCentre);
}

LotUi::RowPlaces LotUi::row_places(const PanelLayout &l, int pitch, int w, bool paged) const
{
    RowPlaces r;
    const int start = l.tabs_x + kSortX + kSortW + 8;   // (the breathing room past the sort column)
    const int gap = pitch - w;   // between pictures; an arrow keeps the same from its own
    if (!paged) {
        r.first = start;
        return r;
    }
    r.left_arrow = start;
    r.first = start + kArrowW + gap;
    r.right_arrow = r.first + 3 * pitch + w + gap;   // (four pictures a page when paged)
    return r;
}

std::vector<size_t> LotUi::relations_shown() const
{
    std::vector<size_t> out;
    for (size_t i = 0; i < sim_.relations.size(); i++) {
        const SimPanel::Relation &r = sim_.relations[i];
        if (relation_sort == 3 || (relation_sort == 0 && r.family) || (relation_sort == 1 && r.mutual_friend) ||
            (relation_sort == 2 && r.famous))
            out.push_back(i);
    }
    return out;
}

int LotUi::relation_at(int slot) const
{
    const std::vector<size_t> shown = relations_shown();   // (the page as draw_sim_panel has it)
    const int per_page = shown.size() > 5 ? 4 : 5;
    const int pages = std::max(1, (int(shown.size()) + per_page - 1) / per_page);
    const size_t i = size_t(std::clamp(relation_page, 0, pages - 1) * per_page + slot);
    return slot >= 0 && slot < per_page && i < shown.size() ? int(shown[i]) : -1;
}

const LotUi::SimPanel::Item *LotUi::item_at(int slot, int *index) const
{
    const auto shown = inventory_items();   // (the page as draw_sim_panel has it)
    const int per_page = shown.size() > 5 ? 4 : 5;
    const int pages = std::max(1, (int(shown.size()) + per_page - 1) / per_page);
    const size_t i = size_t(std::clamp(inventory_page, 0, pages - 1) * per_page + slot);
    if (slot < 0 || slot >= per_page || i >= shown.size())
        return nullptr;
    if (index)
        *index = int(i);
    return shown[i];
}

int LotUi::item_info() const
{
    if (panel_tab != kTabInventory || panel_info_ < kItemInfo)
        return -1;
    const auto shown = inventory_items();
    const int i = panel_info_ - kItemInfo;
    return size_t(i) < shown.size() && shown[size_t(i)]->name == panel_info_name_ ? i : -1;
}

int LotUi::inventory_sort_of(int kind)
{
    // The game's three sorts, by their tooltips in the original (captured 2026-11-28): Magic Items (kind 7: the
    // MagiCoins, the wand), Ingredients (8), Other Items (0 gifts, the Hotel Key; 4 purchases, 5 souvenirs: Vacation's
    // Prize Tokens show there, beside the key). Ours had 4 and 5 among the ingredients. TS_INVENTORY_SORT_OLD=1: as
    // before. The rest (6: a pet's tricks, a sale's receipt) don't show.
    if (std::getenv("TS_INVENTORY_SORT_OLD"))
        return kind == 7 ? 0 : kind == 8 || kind == 4 || kind == 5 ? 1 : kind == 0 ? 2 : -1;
    return kind == 7 ? 0 : kind == 8 ? 1 : kind == 0 || kind == 4 || kind == 5 ? 2 : -1;
}

std::vector<const LotUi::SimPanel::Item *> LotUi::inventory_items() const
{
    std::vector<const SimPanel::Item *> out;
    for (const SimPanel::Item &it : sim_.items)
        if (inventory_sort_of(it.kind) == inventory_sort)
            out.push_back(&it);
    return out;
}

void LotUi::tiled_bar(DrawList &out, int x, int y, int w, int h, float fill, bool good) const
{
    out.rect(x, y, w, h, 0xc0000000u);
    const int fw = int(float(w) * std::clamp(fill, 0.0f, 1.0f) + 0.5f);
    const Image *tile = good ? panel_art_.green : panel_art_.red;
    if (!tile || tile->width <= 0) {   // no game art: plain colour
        out.rect(x, y, std::max(fw, 1), h, good ? 0xff30c040u : 0xff3030d0u);
        return;
    }
    for (int tx = 0; tx < fw; tx += tile->width)   // the game's striped fill, cut at the end
        out.sprite_part(*tile, x + tx, y, 0, 0, std::min(tile->width, fw - tx), std::min(tile->height, h), false,
                        false);
}

void LotUi::draw_sim_panel(DrawList &out, int w, int h) const
{
    panel_draws_end_ = out.cmds.size();
    text_blocks_.clear();
    text_blocks_of_ = &out;
    if (!sim_.shown)
        return;
    (void)w;
    (void)h;
    const Font &font = ui_font();
    const Font &small = ui_font_small();
    const int line = font.line_height();
    const PanelLayout l = panel_layout();
    if (!panel_collapsed)
        out.sprite(rounded_box(l.w, l.h, kPanel, kPanel), l.x, l.y);   // rounded corners
    // Small white lettering with a dark outline, as the game's panel.
    // `align`: how the caller placed it (left at x, centred, right-aligned): an enlarged panel keeps it so.
    // Enlarged (Display > Live panel size), in the interface's normal font, as the controls bar's and the boxes'
    // (the user's, 2026-11-27), at the small one's anchor. TS_PANEL_SMALL_TEXT=1: the small font still.
    static const bool keep_small = std::getenv("TS_PANEL_SMALL_TEXT") != nullptr;
    const Font &label_font = panel_scale > 1.0f && !keep_small ? font : small;
    auto label = [&](int x, int y, const std::string &shown, uint32_t colour = kWhite, int align = kAlignLeft) {
        const std::string text = tr(shown);   // (the engine's words: ui/lang.h)
        const size_t from = out.cmds.size();
        const int sw = small.width(text), lw = label_font.width(text);
        const int anchor = align == kAlignCentre ? x + sw / 2 : align == kAlignRight ? x + sw : x;
        const int mid = y + small.line_height() / 2;
        x = align == kAlignCentre ? anchor - lw / 2 : align == kAlignRight ? anchor - lw : x;
        y = mid - label_font.line_height() / 2;
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++)
                if (dx || dy)
                    label_font.draw(out, x + dx, y + dy, text, 0xc0000000u, false);
        label_font.draw(out, x, y, text, colour, false);
        note_text(out, from, x, y, lw, label_font.line_height(), align);
    };
    // The panel's large lettering (the tabs' headings: "Personality", "Job", "House"), outlined.
    auto heading = [&](int x, int y, const std::string &shown) {
        const std::string text = tr(shown);
        const size_t from = out.cmds.size();
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++)
                if (dx || dy)
                    font.draw(out, x + dx, y + dy, text, 0xc0000000u, false);
        font.draw(out, x, y, text, kWhite, false);
        note_text(out, from, x, y, font.width(text), font.line_height(), kAlignLeft);
    };
    // A small filled triangle (the needs' trend arrows).
    static const Image white = [] {
        Image i;
        i.width = i.height = 1;
        i.rgba = { 0xffffffffu };
        return i;
    }();
    auto arrow = [&](const float px[3], const float py[3], uint32_t colour) {
        const float uv[3] = { 0, 0, 0 };
        const uint32_t tint[3] = { colour, colour, colour };
        out.triangle(white, px, py, uv, uv, tint);
    };
    // A thin bar as the game's skills: green from the left for the value, the rest slate.
    auto bar = [&](int x, int y, int bw, int value) {
        const int v = std::clamp(value, -100, 100), len = std::abs(v) * bw / 100;
        out.rect(x, y, bw, 5, 0xff876c5fu);   // (95, 108, 135)
        if (v >= 0)
            out.rect(x, y, len, 5, 0xff68e61cu);   // (28, 230, 104)
        else
            out.rect(x + bw - len, y, len, 5, 0xff1e0ae6u);   // (230, 10, 30)
    };
    // The needs' bar as the original's: green for how full (-100 none, 100 all), the rest red
    // (the user's 2026-10-27 screenshot of the Legacy's Room bar, part green, part red).
    // As the exe's need bar: the full part
    // from the left, (v + 100) / 200 of the bar, the rest after it, a black pixel column at the
    // join; their colours by t = (v + 50) / 100 held to 0..1: the full part from a dull
    // blue-grey (64, 93, 95) at t 0 to green (0, 202, 57) at t 1, the rest from the same grey to
    // red (209, 0, 0) as t falls. So a need above 50 is bright green, and the green dulls as it
    // falls (the user, 2026-11-13). TS_NEED_BARS_OLD=1: our flat green and red as before.
    static const bool old_bars = std::getenv("TS_NEED_BARS_OLD") != nullptr;
    auto blend = [](uint32_t a, uint32_t b, float t) {   // 0xRRGGBB, as the exe's blend
        const float q = float(int(t * 255.0f + 0.5f) & 0xff) / 255.0f;
        uint32_t abgr = 0xff000000u;
        for (int sh = 0; sh < 24; sh += 8) {
            const int ca = int(a >> sh & 0xff), cb = int(b >> sh & 0xff);
            const uint32_t c = uint32_t(int(float(cb - ca) * q + float(ca) + 0.5f)) & 0xff;
            abgr |= c << (16 - sh);   // RGB -> the draw list's ABGR
        }
        return abgr;
    };
    auto need_bar = [&](int x, int y, int bw, int value) {
        const int v = std::clamp(value, -100, 100);
        if (old_bars) {
            const int len = (v + 100) * bw / 200;
            out.rect(x, y, bw, 5, 0xff1e0ae6u);   // (230, 10, 30)
            out.rect(x, y, len, 5, 0xff68e61cu);   // (28, 230, 104)
            return;
        }
        const int len = int(float(v + 100) * float(bw) / 200.0f + 0.5f);
        const float t = std::clamp(float(v + 50) / 100.0f, 0.0f, 1.0f);
        out.rect(x, y, len, 5, blend(0x405d5f, 0x00ca39, t));
        out.rect(x + len, y, bw - len, 5, blend(0x405d5f, 0xd10000, 1.0f - t));
        if (bw - len > 1)
            out.rect(x + len - 1, y, 1, 5, 0xff000000u);
    };
    // The faces' frames (the viewer draws the faces in them): navy, the selected Sim's
    // edge cyan, the others lavender (the game's family pictures); open, the selected Sim's
    // face alone with the name under it (collapsed: the whole family's faces, no names).
    const auto boxes = face_boxes();
    for (size_t i = 0; i < boxes.size(); i++) {
        if (!boxes[i].size)
            continue;
        const bool sel = sim_.members[i].selected;
        const Image &frame = rounded_box(boxes[i].size + 6, boxes[i].size + 6, 0xff4e0200u, sel ? 0xffefc53du : 0xffcea5a3u);
        out.sprite(frame, boxes[i].x - 3, boxes[i].y - 3);
        if (!panel_collapsed) {
            const std::string &name = sim_.members[i].name;
            label(boxes[i].x + (boxes[i].size - small.width(name)) / 2, boxes[i].y + boxes[i].size + 4, name, kWhite, kAlignCentre);
        }
    }
    if (!panel_collapsed) {
        // The tab cluster: its frame, the mood meter (green segments up from the Mood
        // button as the mood is good, red down from it as it is bad), the buttons with
        // the open one cyan, and the two not done yet greyed.
        const int gx = l.tabs_x, gy = l.tabs_y;
        if (panel_art_.gadget)
            out.sprite(*panel_art_.gadget, gx, gy);
        // The level as the exe's: round((mood + 100) * 11 / 201 - 5)
        // held to -5..5, about 18 points a bar; at level 0 (mood about -9 to +8) a thin sliver of each,
        // the green's bottom two rows and the red's top two. Ours had a bar each 20 rounded up, so a
        // mood of -5 already showed a red bar. TS_MOOD_METER_OLD=1: as before.
        const int mood = std::clamp(sim_.mood, -100, 100);
        int level;
        if (std::getenv("TS_MOOD_METER_OLD"))
            level = mood > 0 ? (mood + 19) / 20 : mood < 0 ? -((-mood + 19) / 20) : 0;
        else {
            const float f = (float(mood) + 100.0f) * 11.0f / 201.0f - 5.0f;
            level = std::clamp(f >= 0.0f ? int(f + 0.5f) : int(f - 0.5f), -5, 5);
        }
        // Where the exe puts them (its own constants, against the gadget's): the
        // bars' left edge 12 into the gadget, the green's bottom 28 down, the red's top 73 down, clear
        // of the Mood button. Ours had them at 34 and 66, so the button hid the bar next to it each
        // side (a mood a little up or down showed nothing). TS_MOOD_METER_OLD=1: as before.
        const bool old_meter = std::getenv("TS_MOOD_METER_OLD") != nullptr;
        const int mx = old_meter ? 23 - 13 : 12, green_bottom = old_meter ? 34 : 28, red_top = old_meter ? 66 : 73;
        if (const Image *g = panel_art_.mood_green; g && level >= 0) {
            const int step = g->height / 5, rows = level > 0 ? level * step : std::max(1, (2 * step + 2) / 5);
            out.sprite_part(*g, gx + mx, gy + green_bottom - g->height, 0, g->height - rows, g->width, rows, false,
                            false);
        }
        if (const Image *r = panel_art_.mood_red; r && level <= 0) {
            const int step = r->height / 5, rows = level < 0 ? -level * step : std::max(1, (2 * step + 2) / 5);
            out.sprite_part(*r, gx + mx, gy + red_top, 0, 0, r->width, rows, false, false);
        }
        auto button = [&](const Image *img, int cx, int cy) {
            if (img)
                out.sprite(*img, gx + cx - img->width / 2, gy + cy - img->height / 2);
        };
        for (int i = 0; i < kTabs; i++) {
            int cx, cy;
            tab_cell(i, cx, cy);
            if (tab_locked(i)) {   // greyed (a pet's Interests and Inventory)
                const Image *grey = panel_art_.tabs[i][3] ? panel_art_.tabs[i][3] : panel_art_.tabs[i][0];
                button(grey, cx, cy);
                continue;
            }
            button(panel_art_.tabs[i][i == panel_tab ? 1 : 0], cx, cy);   // the open one cyan, as the game
        }
        const int bx = l.body_x, bw = l.body_w, top = l.body_y;
        const int sl = small.line_height(), row = sl + 1;
        switch (panel_tab) {
        case kTabMood: {
            // As the game (measured at 960 wide): each need's name small and centred over
            // a 72 x 5 bar, rows 23 apart.
            const int col_w = 120, bar_w = 72, row_h = 23;
            for (int i = 0; i < 8; i++) {
                const int cx = bx + (i / 4) * (col_w + 16), cy = top + (i % 4) * row_h;
                const std::string name = tr(kNeedNames[i]);
                label(cx + (col_w - small.width(name)) / 2, cy, name, kWhite, kAlignCentre);
                const int bx0 = cx + (col_w - bar_w) / 2, by0 = cy + sl - 1;
                need_bar(bx0, by0, bar_w, sim_.needs[i]);
                // The game's trend arrows: red pointing left before the bar as the need
                // falls, green pointing right after it as it rises, one to four by speed.
                const int t = std::clamp(sim_.trends[i], -4, 4);
                for (int k = 0; k < std::abs(t); k++) {
                    const float ay = float(by0) + 2.5f;
                    if (t < 0) {
                        const float ax = float(bx0 - 3 - k * 5);
                        const float px[3] = { ax - 4, ax, ax }, py[3] = { ay, ay - 3, ay + 3 };
                        arrow(px, py, old_bars ? 0xff1e0ae6u : 0xff0000d1u);   // the exe's settle to (209, 0, 0)
                    } else {
                        const float ax = float(bx0 + bar_w + 3 + k * 5);
                        const float px[3] = { ax + 4, ax, ax }, py[3] = { ay, ay - 3, ay + 3 };
                        arrow(px, py, old_bars ? 0xff68e61cu : 0xff39ca00u);   // and (0, 202, 57)
                    }
                }
            }
            break;
        }
        case kTabPersonality: {
            // As the original's (the user's screenshot, 2026-11-10): "Personality" at the body's top left
            // and the sign at its bottom left, both in the panel's large lettering; on the right the five
            // traits, each its name right-aligned before the game's ten-segment bar (InterestBars over
            // InterestBarsBackground, 40 x 16, four pixels a point). Ours had green squares under the
            // names and the sign in brackets. TS_PERSONALITY_OLD=1: as before.
            if (std::getenv("TS_PERSONALITY_OLD")) {
                for (int i = 0; i < 5; i++) {
                    const int cy = top + i * (row + 1);
                    label(bx, cy, kTraitNames[i]);
                    for (int k = 0; k < 10; k++) {
                        const bool on = sim_.personality[i] >= float(k) + 0.5f;
                        out.rect(bx + 80 + k * 12, cy + 4, 9, 9, on ? 0xff68e61cu : 0xff876c5fu);
                    }
                }
                if (!sim_.zodiac.empty())
                    label(bx, top + 5 * (row + 1) + 2, "(" + sim_.zodiac + ")");
                break;
            }
            heading(bx, top, "Personality");
            if (!sim_.zodiac.empty())
                heading(bx, personality_sign_y(top), sim_.zodiac);
            const Image *off = panel_art_.interest_bar_off, *on = panel_art_.interest_bar;
            const int bar_w = off ? off->width : 40, bar_h = off ? off->height : 16;
            const int bar_x = bx + bw - bar_w - 6;
            for (int i = 0; i < 5; i++) {
                const int cy = top + i * kPersonalityPitch;
                const std::string name = sim_.pet && !sim_.pet_traits[i].empty() ? sim_.pet_traits[i] : tr(kTraitNames[i]);
                label(bar_x - 6 - small.width(name), cy + (bar_h - sl) / 2, name, kWhite, kAlignRight);
                // (Whole points, cut down: the original's Tucker, 375 / 984 / 789 / 633 / 299, shows 3, 9, 7, 6, 2
                // segments, captured 2026-11-20. Ours rounded. TS_TRAIT_ROUND_OLD=1: as before.)
                static const bool round_old = std::getenv("TS_TRAIT_ROUND_OLD") != nullptr;
                const int seg = std::clamp(int(sim_.personality[i] + (round_old ? 0.5f : 0.001f)), 0, 10);
                if (off)
                    out.sprite(*off, bar_x, cy);
                else
                    out.rect(bar_x, cy, bar_w, bar_h, 0xff4e0200u);
                if (on && seg > 0)
                    out.sprite_part(*on, bar_x, cy, 0, 0, std::min(on->width, seg * 4), on->height, false, false);
            }
            break;
        }
        case kTabJob: {
            // As the game's job panel (the original, 2026-10-31_magic/job_tab_unemployed.png): the job on
            // the left; on the right each skill by name, right-aligned, and its ten points in the game's
            // own bar, lit up to the Sim's points (cpanel/JobSubBars over Backgrounds/JobSubBarsOff, ten
            // segments of 4 pixels), the point the next promotion asks marked (cpanel/SkillsHilite).
            const int name_w = 66, seg_w = 4, skills_w = name_w + 4 + 10 * seg_w;
            const int skills_x = bx + bw - skills_w, pitch = std::max(sl, 15);
            if (sim_.pet) {   // "Pet Skills": the heading, three skills under it at the right, in the job tab's bars
                heading(bx, top, sim_.pet_skills_title.empty() ? std::string("Pet Skills") : sim_.pet_skills_title);
                for (int i = 0; i < 3; i++) {
                    const int cy = top + (i + 1) * pitch;
                    const std::string &name = sim_.pet_skill_names[i];
                    label(skills_x + name_w - small.width(name), cy, name, kDim, kAlignRight);
                    const int x0 = skills_x + name_w + 4;
                    const Image *off = panel_art_.job_bar_off, *on = panel_art_.job_bar;
                    const int y0 = cy + (sl - (off ? off->height : 11)) / 2;
                    const int points = std::clamp(int(sim_.pet_skills[i] + 0.05f), 0, 10);
                    if (off && on) {
                        out.sprite(*off, x0, y0);
                        if (points > 0)
                            out.sprite_part(*on, x0, y0, 0, 0, points * seg_w, on->height, false, false);
                    } else {
                        bar(x0, y0, 10 * seg_w, int(sim_.pet_skills[i] * 10));
                    }
                }
                break;
            }
            if (sim_.fame) {
                // As the original's fame panel (captured 2026-11-03, Bella at 1.5 stars): the heading, the
                // five stars lit by half stars (cpanel/FameSubBars over Backgrounds/FameSubBarsOff, 16 a
                // star), the level's name, and the friends' star power by its smiley.
                const FameRows rows = fame_rows(top, sl);
                if (rows.large)
                    heading(bx, top + (22 - line) / 2, sim_.fame_heading);
                else
                    label(bx, top, sim_.fame_heading);
                const Image *off = panel_art_.fame_stars_off, *on = panel_art_.fame_stars;
                const int sy = rows.stars;
                if (off && on) {
                    out.sprite(*off, bx, sy);
                    if (sim_.fame_level > 0)
                        out.sprite_part(*on, bx, sy, 0, 0, std::min(on->width, sim_.fame_level * 8), on->height, false, false);
                } else {
                    bar(bx, sy, 80, sim_.fame_level * 10);
                }
                label(bx, rows.title, sim_.fame_title, panel_info() == 0 ? 0xffffff00u : kWhite);   // (cyan: its words are open)
                const int fy = rows.power;
                int tx = bx;
                if (const Image *smiley = panel_art_.fame_smiley) {
                    out.sprite_part(*smiley, bx, fy, 0, 0, std::min(22, smiley->width), smiley->height, false, false);
                    tx = bx + 26;
                }
                char power[16];
                std::snprintf(power, sizeof power, "%.1f", double(sim_.friends_star_power));
                // "%s (Need %d)" while the friends' star power is under what the next level asks (the
                // exe's: fame.iff STR# 4 at the level against the halved
                // sum; from level 4 up: 2, 4, 7, 11, 14, 18). Ours showed the figure alone.
                std::string shown = power;
                if (sim_.fame_power_need > 0 && float(sim_.fame_power_need) > sim_.friends_star_power &&
                    !std::getenv("TS_FAME_INFO_OLD")) {
                    shown = sim_.fame_need_words.empty() ? std::string("%s (Need %d)") : sim_.fame_need_words;
                    if (const size_t at = shown.find("%s"); at != std::string::npos)
                        shown.replace(at, 2, power);
                    if (const size_t at = shown.find("%d"); at != std::string::npos)
                        shown.replace(at, 2, std::to_string(sim_.fame_power_need));
                }
                label(tx, fy + 2, shown, panel_info() == 3 ? 0xffffff00u : kWhite);
            } else if (!std::getenv("TS_JOB_PANEL_OLD")) {
                // As the original's (the user's screenshot, 2026-11-10, a Hacker at Software CEO): the career's
                // icon with "Job" beside it in the large lettering, the job's title, then by the game's own
                // small pictures the pay (coins), the performance's word (scales) and the friends the next
                // promotion needs (smiley). Unemployed: the house icon, "Unemployed", n/a and n/a (the
                // original's capture, job_tab_unemployed.png). TS_JOB_PANEL_OLD=1: as before (level, hours).
                const int icon_w = 28, icon_h = 22;
                const int row_icon = sim_.job.empty() ? 0 : sim_.career_id == -1 ? 18 : std::clamp(sim_.career_id, 0, 21);
                int hx = bx;
                // The part whose description is open (show_panel_info) is lit as the original's (the
                // user, 2026-11-11; the original clicked on the PC):
                // its button in its second state and its words in the same cyan, (0, 255, 255): the
                // career's icon with the job's title ("Job" stays white), the coins with the pay, the
                // scales with the word, the smiley with the friends, a skill's name.
                constexpr uint32_t kOpen = 0xffffff00u;
                const int open = panel_info();
                auto lit = [&](int part, const Image *off, const Image *on) { return open == part && on ? on : off; };
                if (const Image *icon = lit(0, panel_art_.job_icons[row_icon], panel_art_.job_icons_on[row_icon])) {
                    out.sprite(*icon, bx, top);
                    hx = bx + icon_w + 4;
                }
                heading(hx, top + (icon_h - line) / 2, "Job");
                auto thousands = [](int v) {
                    std::string s = std::to_string(std::abs(v));
                    for (int i = int(s.size()) - 3; i > 0; i -= 3)
                        s.insert(size_t(i), ",");
                    return (v < 0 ? "-$" : "$") + s;
                };
                auto with_icon = [&](const Image *icon, int y, const std::string &text, uint32_t colour) {
                    int tx = bx;
                    if (icon) {
                        out.sprite(*icon, bx + 1, y + (sl - icon->height) / 2);
                        tx = bx + icon->width + 6;
                    }
                    label(tx, y, text, colour);
                };
                const int y1 = top + icon_h + 2;
                const bool none = sim_.job.empty();
                label(bx, y1, none ? std::string("Unemployed") : sim_.job, open == 0 ? kOpen : kWhite);
                const int p = sim_.performance;
                const char *word = p < -60 ? "Dismal" : p < -30 ? "Poor" : p < 30 ? "Average" : p < 60 ? "Good" : "Excellent";
                with_icon(lit(1, panel_art_.salary_icon, panel_art_.salary_icon_on), y1 + sl + 2,
                          none ? std::string("n/a") : thousands(sim_.salary), open == 1 ? kOpen : kWhite);
                with_icon(lit(2, panel_art_.performance_icon, panel_art_.performance_icon_on), y1 + 2 * sl + 4,
                          none ? std::string("n/a") : std::string(word), open == 2 ? kOpen : kWhite);
                if (!none && sim_.job_level < sim_.job_levels)
                    with_icon(lit(3, panel_art_.job_smiley, panel_art_.job_smiley_on), y1 + 3 * sl + 6,
                              trf("Need %d", sim_.next_need[0]),
                              open == 3 ? kOpen : sim_.friends < sim_.next_need[0] ? kWhite : kDim);
            } else if (sim_.job.empty()) {
                label(bx, top, "Unemployed");
                label(bx, top + 2 * sl, "Pay: n/a");
                label(bx, top + 3 * sl, "Friends: n/a");
            } else {
                auto hour = [](int h) {
                    h = ((h % 24) + 24) % 24;
                    return std::to_string(h == 0 ? 12 : h > 12 ? h - 12 : h) + (h < 12 ? "am" : "pm");
                };
                const bool more = sim_.job_level < sim_.job_levels;
                label(bx, top, sim_.job);
                if (sim_.job_levels)
                    label(bx, top + sl, trf("Level %d of %d", sim_.job_level, sim_.job_levels));
                label(bx, top + 2 * sl, trf("$%d a day", sim_.salary));
                label(bx, top + 3 * sl, hour(sim_.work_start) + " - " + hour(sim_.work_end));
                label(bx, top + 4 * sl, !more ? std::string("Top of the career")
                                              : trf("Friends: %d of %d", sim_.friends, sim_.next_need[0]),
                      more && sim_.friends < sim_.next_need[0] ? kWhite : kDim);
                // The performance, as the original's job panel (the scales and STR# 4096's word by its
                // buckets: below -60, -30, 30, 60, and the rest; below 0 it's what to worry about).
                const int p = sim_.performance;
                const char *word = p < -60 ? "Dismal" : p < -30 ? "Poor" : p < 30 ? "Average" : p < 60 ? "Good" : "Excellent";
                label(bx, top + 5 * sl, std::string(tr("Performance: ")) + tr(word), p < 0 ? kWhite : kDim);
            }
            for (int i = 0; i < 6; i++) {
                const int cy = top + i * pitch;
                const std::string name = tr(kSkillNames[i]);
                const int need = sim_.fame ? sim_.fame_need[i] : sim_.next_need[i + 1];
                const bool short_of = need > 0 && sim_.skills[i] + 0.05f < float(need);
                // (Fame's: the name underlined, not brightened, and the bar's mark, as the original's.)
                const int name_x = skills_x + name_w - small.width(name);
                // (A skill's name in cyan while its description is open, as the original's.)
                label(name_x, cy, name, panel_info() == 4 + i ? 0xffffff00u : kDim, kAlignRight);
                if (sim_.fame && short_of)
                    out.rect(name_x, cy + sl - 2, small.width(name), 1, kDim);
                const int x0 = skills_x + name_w + 4;
                const Image *off = panel_art_.job_bar_off, *on = panel_art_.job_bar;
                const int y0 = cy + (sl - (off ? off->height : 11)) / 2;
                const int points = std::clamp(int(sim_.skills[i] + 0.05f), 0, 10);
                if (off && on) {
                    out.sprite(*off, x0, y0);
                    if (points > 0)
                        out.sprite_part(*on, x0, y0, 0, 0, points * seg_w, on->height, false, false);
                    if (sim_.fame) {
                        if (need > 0 && panel_art_.job_need)
                            out.sprite(*panel_art_.job_need, x0 + (std::clamp(need, 1, 10) - 1) * seg_w, y0);
                    } else if (short_of && !std::getenv("TS_JOB_MARK_OLD")) {
                        // A job's: as the original's job panel (Mortimer, Lab Assistant, Logic 0 of 2,
                        // og_job_panel_mortimer.png): a line up the gap after the point asked and the
                        // bar's bottom row underlined from the skill's name to it, (192, 204, 200),
                        // the bar's points as they are. Ours drew SkillsHilite, an outlined empty
                        // segment, over the point asked: Linda's second cooking point showed unlit
                        // when she had it (the user, 2026-11-07). TS_JOB_MARK_OLD=1: as before.
                        constexpr uint32_t kMark = 0xffc8ccc0u;
                        const int tick_x = x0 + std::clamp(need, 1, 10) * seg_w - 1;
                        out.rect(tick_x, y0, 1, off->height - 1, kMark);
                        out.rect(name_x, y0 + off->height - 1, tick_x + 1 - name_x, 1, kMark);
                    } else if (std::getenv("TS_JOB_MARK_OLD") && need > 0 && panel_art_.job_need) {
                        out.sprite(*panel_art_.job_need, x0 + (std::clamp(need, 1, 10) - 1) * seg_w, y0);
                    }
                } else {
                    bar(x0, y0, 10 * seg_w, int(sim_.skills[i] * 10));
                }
            }
            break;
        }
        case kTabInterests: {
            // As the game's Interests panel (measured on the original, 2026-10-31): fifteen
            // interests in three rows of five, each its strip of three pictures with a bar of ten
            // segments after it, the columns 127 apart and the rows 28; the strips start 8 in from
            // the body's left. A narrow body (a big family) shows one picture of each instead.
            const bool wide = bw >= 8 + 4 * 127 + 116;
            const int pitch = wide ? 127 : 72, icon_w = wide ? 75 : 25;
            if (!tab_headings_old())   // (as the inventory's: the small lettering's line begins 3 above its capitals)
                label(l.tabs_x + kSortX + 5, top - 3, sim_.interests_heading.empty() ? std::string("Interests") : sim_.interests_heading, 0xffc8d0c8u);
            for (int i = 0; i < 15; i++) {
                const int col = i / 3, row = i % 3;
                const int x = bx + 8 + col * pitch, y = top + interests_dy() + row * interests_pitch();
                const int which = sim_.child && i < 4 ? 15 + i : i;
                if (const Image *strip = panel_art_.interest_icons[which])
                    out.sprite_part(*strip, x, y, 0, 0, std::min(icon_w, strip->width), strip->height, false, false);
                const int v = sim_.interests[i];   // 0..1000 once the game's code has scaled them (0..10 before)
                const int seg = std::clamp(v > 10 ? v / 100 : v, 0, 10);
                if (const Image *off = panel_art_.interest_bar_off)
                    out.sprite(*off, x + icon_w + 1, y + 1);
                if (const Image *on = panel_art_.interest_bar; on && seg > 0)
                    out.sprite_part(*on, x + icon_w + 1, y + 1, 0, 0, std::min(on->width, seg * 4), on->height, false, false);
            }
            break;
        }
        case kTabInventory: {
            // As the game's Inventory panel (measured on the original, 2026-10-31): three sort
            // buttons in a column by the tab cluster (magic: the MagiCoins and the wand; other:
            // the ingredients; gifts), then the items of that sort in a row, each the object's
            // picture in a 38 x 38 box of the catalogue's blue with its count in a dark strip
            // under it, the boxes 42 apart.
            const int sx = l.tabs_x + kSortX, sy = top + inventory_sort_dy(), row_y = top + inventory_row_dy();
            if (!inventory_heading_old())   // (its capitals' top at the body's top: the small lettering's line begins 3 above them)
                label(sx + 5, top - 3, sim_.inventory_heading.empty() ? std::string("Inventory") : sim_.inventory_heading, 0xffc8d0c8u);
            for (int i = 0; i < 3; i++)
                if (const Image *img = panel_art_.sorts[i][i == inventory_sort ? 2 : 0])
                    out.sprite(*img, sx, sy + 22 * i);
            const auto shown = inventory_items();
            const int box = 38, pitch = 42, per_page = shown.size() > 5 ? 4 : 5;
            const int pages = std::max(1, (int(shown.size()) + per_page - 1) / per_page);
            const int page = std::clamp(inventory_page, 0, pages - 1);
            const RowPlaces places = row_places(l, pitch, box, pages > 1);
            const int first_x = places.first;
            if (pages > 1)
                draw_pager(out, places.left_arrow, places.right_arrow, row_y, box, page, pages);
            if (shown.empty() && empty_words_old())
                label(first_x, row_y + 12, "Nothing here", kDim);
            for (int slot = 0; slot < per_page; slot++) {
                const size_t i = size_t(page * per_page + slot);
                if (i >= shown.size())
                    break;
                const SimPanel::Item &it = *shown[i];
                const int x = first_x + slot * pitch, y = row_y;
                out.rect(x, y, box, box, 0xffb8a468u);   // the thumbnails' blue (104, 164, 184)
                if (it.picture)
                    out.sprite(*it.picture, x + (box - it.picture->width) / 2, y + (box - it.picture->height) / 2);
                if (item_info() == int(i)) {   // the one explained beside the panel: framed, as a relationship's face
                    constexpr uint32_t kOpen = 0xffffff00u;
                    out.rect(x - 2, y - 2, box + 4, 2, kOpen);
                    out.rect(x - 2, y + box, box + 4, 2, kOpen);
                    out.rect(x - 2, y, 2, box, kOpen);
                    out.rect(x + box, y, 2, box, kOpen);
                }
                out.rect(x, y + box + 3, box, 12, 0xff480000u);   // the count's strip (0, 0, 72)
                const std::string n = std::to_string(it.count);
                label(x + (box - small.width(n)) / 2, y + box + 3 + (12 - sl) / 2 + 1, n, 0xffbaba3au, kAlignCentre);   // (58, 186, 186)
            }
            break;
        }
        case kTabRelationships: {
            // As the game: the faces of the people they know (the picture's background red
            // to green with the relationship); under each the relationship and its bar, a
            // smiley for a friend (50 or more) and a heart for one loved.
            // The game's four sorts in a column by the tab cluster (UIGraphics Res_CPanel: RelFamilySort,
            // RelFriendSort, RelStarSort, RelAllSort; the original's capture: everyone shown, the
            // infinity lit). Ours had none.
            for (int i = 0; i < 4; i++)
                if (const Image *img = panel_art_.rel_sorts[i][i == relation_sort ? 1 : 0])
                    out.sprite(*img, l.tabs_x + kSortX, l.body_y + relations_sort_dy() + relations_sort_pitch() * i);
            if (!tab_headings_old())
                label(l.tabs_x + kSortX + 5, top - 3, sim_.relationships_heading.empty() ? std::string("Relationships") : sim_.relationships_heading,
                      0xffc8d0c8u);
            const int rtop = top + relations_dy();   // the faces' top: under the heading
            const std::vector<size_t> shown = relations_shown();
            if (shown.empty() && empty_words_old())
                label(row_places(l, 46, 40, false).first, rtop + 8, relation_sort == 3 ? "Nobody yet" : "Nobody", kDim);
            // (The original's bars are 40 wide with a black tick where the fill ends.)
            static const bool rel_old = std::getenv("TS_REL_PANEL_OLD") != nullptr;
            const int cell = 46, face = 40, bar_w = rel_old ? 36 : 40;
            const int per_page = shown.size() > 5 ? 4 : 5;   // (the last place the pager, when it's needed)
            const int pages = std::max(1, (int(shown.size()) + per_page - 1) / per_page);
            const int page = std::clamp(relation_page, 0, pages - 1);
            const RowPlaces places = row_places(l, cell, face, pages > 1);
            const int first_x = places.first;
            if (pages > 1)
                draw_pager(out, places.left_arrow, places.right_arrow, rtop, face, page, pages);
            // The bars' two colours go by the LIFETIME value, as the original's (the place on a
            // ramp of 32, (lifetime + 100) x 255 / 200 >> 3 for the left part and its mirror for the right; the
            // ramps run from a grey to the green and to the red: its capture of 2026-11-28,
            // lifetime 100 (0, 200, 56) with no red left, 0 (32, 144, 72) and (136, 48, 48), -24 (40, 128, 72)
            // and (152, 32, 32), 85's right part a grey (72, 80, 80)). Ours were one bright green and one bright
            // red whatever the value. The black tick only where the right part is 2 wide or more.
            // TS_REL_BAR_OLD=1: as before.
            static const bool bar_old = std::getenv("TS_REL_BAR_OLD") != nullptr;
            auto ramp = [](int place, int r, int g, int b) {   // from the grey (64, 88, 88) to that colour, 0 .. 31
                const int k = std::clamp(place, 0, 31);
                const uint32_t rr = uint32_t(64 + (r - 64) * k / 31), gg = uint32_t(88 + (g - 88) * k / 31), bb = uint32_t(88 + (b - 88) * k / 31);
                return 0xff000000u | bb << 16 | gg << 8 | rr;
            };
            auto thin = [&](int x, int y, int value, int high, int lifetime) {   // a bar, `high` tall
                const int v = std::clamp(value, -100, 100), len = (v + 100) * bar_w / 200;
                const int t = int(float(std::clamp(lifetime, -100, 100) + 100) * 255.0f / 200.0f + 0.5f);
                const uint32_t left = bar_old || rel_old ? 0xff68e61cu : ramp(t >> 3, 0, 200, 56);
                const uint32_t right = bar_old || rel_old ? 0xff1e0ae6u : ramp((255 - t) >> 3, 216, 8, 8);
                out.rect(x, y, bar_w, high, right);
                out.rect(x, y, len, high, left);
                if (!rel_old && len > 0 && (bar_old ? len < bar_w : bar_w - len > 1))
                    out.rect(x + len - 1, y, 1, high, 0xff000000u);
            };
            for (int slot = 0; slot < per_page; slot++) {
                const size_t i = size_t(page * per_page + slot);
                if (i >= shown.size())
                    break;
                const auto &r = sim_.relations[shown[i]];
                const int cx = first_x + slot * cell, mid = cx + face / 2;   // (past the sort column, as the inventory's items)
                if (r.face)
                    out.sprite(*r.face, cx + (face - r.face->width) / 2, rtop);
                else
                    out.rect(cx, rtop, face, face, 0xff4e0200u);
                if (relation_info() == int(shown[i])) {   // the one explained beside the panel: framed, the job tab's cyan
                    // (Two pixels wide: one was "subtle", the user, on the green of a good relationship.)
                    constexpr uint32_t kOpen = 0xffffff00u;
                    out.rect(cx - 2, rtop - 2, face + 4, 2, kOpen);
                    out.rect(cx - 2, rtop + face, face + 4, 2, kOpen);
                    out.rect(cx - 2, rtop, 2, face, kOpen);
                    out.rect(cx + face, rtop, 2, face, kOpen);
                }
                // As the original's (the 2026-11-04 capture): the daily number, its bar 2
                // high, the lifetime bar 4 high right under it, the lifetime number. Ours showed the
                // daily one alone.
                const std::string daily = std::to_string(r.daily), lifetime = std::to_string(r.lifetime);
                // The two numbers each in a band of the same height above and below the bars, their
                // figures centred in it: as far from the top number to the bar under it as from the
                // bottom number to the bar over it, and the top one clear of the face (it sat against
                // the face with the gap all on the bars' side; the user, 2026-11-18). TS_REL_PANEL_OLD=1.
                if (!rel_old) {
                    // (Measured on the figures' own ink, Font::figure_rows: centred on the capitals, the
                    // gaps came out 5 and 3.)
                    int ink0, ink1;
                    small.figure_rows(ink0, ink1);
                    const int band = sl + 1, bars = rtop + face + 2 + band;   // (2: the face's frame, when it is the one explained)
                    const int gap = std::max(2, (band - (ink1 - ink0 + 1)) / 2);
                    label(mid - small.width(daily) / 2, bars - gap - 1 - ink1, daily, kWhite, kAlignCentre);
                    thin(mid - bar_w / 2, bars, r.daily, 2, r.lifetime);
                    thin(mid - bar_w / 2, bars + 3, r.lifetime, 4, r.lifetime);
                    label(mid - small.width(lifetime) / 2, bars + 7 + gap - ink0, lifetime, kWhite, kAlignCentre);
                } else {
                    label(mid - small.width(daily) / 2, rtop + face, daily, kWhite, kAlignCentre);
                    thin(mid - bar_w / 2, rtop + face + sl, r.daily, 2, r.lifetime);
                    thin(mid - bar_w / 2, rtop + face + sl + 3, r.lifetime, 4, r.lifetime);
                    label(mid - small.width(lifetime) / 2, rtop + face + sl + 8, lifetime, kWhite, kAlignCentre);
                }
                // The smiley for a friendship both ways (the exe's: both directions' daily
                // at the threshold); ours took the one way.
                if (!rel_old) {
                    // As the original's: the smiley at the face cell's left edge, the heart in a slot after
                    // the smiley's width and 3 pixels (kept with no smiley), the deep heart (in love for
                    // life, Hot Date's fourth value) in its place.
                    // (Under the lower number's band. With the heading above the faces the row is 12 lower and
                    // these would end 3 past the panel's bottom edge: 3 nearer the number then, one clear row
                    // between its figures and them, which is the original's own gap.)
                    const int iy = rtop + face + 2 * sl + (tab_headings_old() ? 11 : 8);
                    const Image *smiley = panel_art_.friend_icon;
                    if (r.mutual_friend && smiley)
                        out.sprite(*smiley, cx, iy);
                    const Image *heart = r.deep_love && panel_art_.deep_love_icon ? panel_art_.deep_love_icon
                                         : r.love || r.deep_love                ? panel_art_.love_icon
                                                                                : nullptr;
                    if (heart)
                        out.sprite(*heart, cx + (smiley ? smiley->width : 0) + 3, iy);
                    continue;
                }
                const Image *icons[2] = { r.mutual_friend ? panel_art_.friend_icon : nullptr, r.love ? panel_art_.love_icon : nullptr };
                int icons_w = 0;
                for (const Image *ic : icons)
                    if (ic)
                        icons_w += ic->width + (icons_w ? 3 : 0);
                int ix = mid - icons_w / 2;
                for (const Image *ic : icons)
                    if (ic) {
                        out.sprite(*ic, ix, rtop + face + 2 * sl + 9);
                        ix += ic->width + 3;
                    }
            }
            break;
        }
        case kTabHouse: {
            if (!std::getenv("TS_HOUSE_PANEL_OLD")) {
                // As the original's (the user's screenshot, 2026-11-10; Live.iff STR# 133):
                // "House" in the large lettering, Sq. Ft., Bedrooms, Bathrooms and Lot under it; on the
                // right the five bars by name, a segment each 10 (HouseSubBars over HouseSubBarsOff, 4 px a
                // segment). TS_HOUSE_PANEL_OLD=1: as before (funds, worth, friends, family).
                heading(bx, top, "House");
                static const char *const kLotWords[3] = { "Small", "Medium", "Large" };
                const std::string lines[4] = { tr("Sq. Ft.: ") + std::to_string(sim_.sqft),
                                               tr("Bedrooms: ") + std::to_string(sim_.bedrooms),
                                               tr("Bathrooms: ") + std::to_string(sim_.bathrooms),
                                               std::string(tr("Lot: ")) + tr(kLotWords[std::clamp(sim_.lot_word, 0, 2)]) };
                for (int i = 0; i < 4; i++)
                    label(bx, top + line + 2 + i * (sl + 2), lines[i]);
                static const char *const kBars[5] = { "Size", "Furnishings", "Yard", "Upkeep", "Layout" };
                const Image *off = panel_art_.house_bar_off, *on = panel_art_.house_bar;
                const int bar_w = off ? off->width : 40, bar_h = off ? off->height : 16;
                const int bar_x = bx + bw - bar_w - 6;
                for (int i = 0; i < 5; i++) {
                    const int cy = top + i * kPersonalityPitch;
                    label(bar_x - 6 - small.width(tr(kBars[i])), cy + (bar_h - sl) / 2, kBars[i], kWhite, kAlignRight);
                    const int seg = std::clamp(sim_.house_bars[i] / 10, 0, 10);
                    if (off)
                        out.sprite(*off, bar_x, cy);
                    else
                        out.rect(bar_x, cy, bar_w, bar_h, 0xff4e0200u);
                    if (on && seg > 0)
                        out.sprite_part(*on, bar_x, cy, 0, 0, std::min(on->width, seg * 4), on->height, false, false);
                }
                break;
            }
            const std::pair<const char *, int> rows[4] = {
                { "Family funds", sim_.funds }, { "House worth", sim_.net_worth },
                { "Friends", sim_.friends }, { "In the family", sim_.family } };
            for (int i = 0; i < 4; i++) {
                const int cy = top + i * (row + 4);
                label(bx, cy, rows[i].first);
                label(bx + 140, cy, (i < 2 ? "$" : "") + std::to_string(rows[i].second));
            }
            break;
        }
        default: break;
        }
        // The job tab's part explained, in a box to the right of the panel as the original's (its
        // job popup: the title, then the words; the user's capture of 2026-11-11, "Test Subject /
        // Hours: 9:00 am- 3:00 pm. / Carpool arrives: 8:00 am. / While earning a science degree...").
        if ((panel_info() >= 0 || relation_info() >= 0 || item_info() >= 0) && !panel_info_title_.empty()) {
            const int sl2 = small.line_height() + 1;
            const int box_x = l.x + l.w + 6, box_w = std::min(430, screen_w_ - box_x - 8);
            if (box_w > 160) {
                std::vector<std::string> lines;
                size_t at = 0;
                while (at <= panel_info_text_.size()) {   // the words' own line breaks, each wrapped
                    const size_t nl = std::min(panel_info_text_.find('\n', at), panel_info_text_.size());
                    for (std::string &one : wrap_words(small, panel_info_text_.substr(at, nl - at), box_w - 16))
                        lines.push_back(std::move(one));
                    at = nl + 1;
                }
                const int box_h = 8 + sl2 * (1 + int(lines.size())) + 6;
                const int box_y = std::max(4, l.y + l.h - box_h);   // its foot on the panel's
                out.sprite(rounded_box(box_w, box_h, kPanel, kPanel), box_x, box_y);
                label(box_x + 8, box_y + 6, panel_info_title_);
                for (size_t i = 0; i < lines.size(); i++)
                    label(box_x + 8, box_y + 6 + sl2 * int(i + 1), lines[i]);
            }
        }
    }
    // The action queue, as the game: a picture of what each action is with (the object,
    // or the other Sim's face) in a framed square, the one under way ringed yellow.
    panel_draws_end_ = out.cmds.size();   // (the panel's draws end here: the queue keeps its size)
    int qx = 8;
    const int qy = line + 14;
    for (size_t i = 0; i < sim_.queue.size() && i < 6; i++) {
        const bool now = i == 0 && sim_.doing;
        const std::vector<DrawCmd> *icon =
            !queue_words && i < sim_.queue_icons.size() && !sim_.queue_icons[i].empty() ? &sim_.queue_icons[i] : nullptr;
        if (!icon) {   // words (the option), or no picture: its name
            const std::string &label = sim_.queue[i];
            const int tw = font.width(label);
            out.sprite(rounded_box(tw + 16, line + 8, now ? kPointed : kPanel, now ? kPointed : kPanel), qx, qy);
            font.draw(out, qx + 8, qy + 4, label, kWhite);
            qx += tw + 22;
            continue;
        }
        // As the game: light sky blue, (108, 166, 204); the one under way ringed bright
        // yellow, (220, 228, 90), the others a darker blue edge.
        if (const Image *frame = panel_art_.queue_frame[now ? 1 : 0])   // the game's own frame
            out.sprite(*frame, qx + (kQueueIcon + 6 - frame->width) / 2, qy + (kQueueIcon + 6 - frame->height) / 2);
        else
            out.sprite(rounded_box(kQueueIcon + 6, kQueueIcon + 6, 0xffcca66cu, now ? 0xff5ae4dcu : 0xff96643cu), qx, qy);
        for (DrawCmd c : *icon) {
            const int cx = qx + 3 + kQueueIcon / 2, cy = qy + 3 + kQueueIcon / 2;
            if (c.kind == DrawKind::Triangle)
                for (int k = 0; k < 3; k++) {
                    c.px[k] += float(cx);
                    c.py[k] += float(cy);
                }
            else {
                c.x += cx;
                c.y += cy;
            }
            out.cmds.push_back(c);
        }
        if (i < sim_.queue_cancelled.size() && sim_.queue_cancelled[i] && panel_art_.queue_cancel) {
            const Image &x = *panel_art_.queue_cancel;
            out.sprite(x, qx + 3 + (kQueueIcon - x.width) / 2, qy + 3 + (kQueueIcon - x.height) / 2);
        }
        qx += kQueueIcon + 12;
    }
}

namespace {

// The phone book's layout (phone_layout): the background's top left, its rows, the buttons.
constexpr int kPhoneW = 620, kPhoneH = 356, kPhoneRow = 26, kPhoneRowsTop = 66, kPhoneButtonW = 96;
constexpr int kPhoneLeftX = 18, kPhoneRightX = 332, kPhonePaneW = 280;

int phone_rows_shown() { return (kPhoneH - kPhoneRowsTop - 10) / kPhoneRow; }

} // namespace

void LotUi::phone_layout(int &x0, int &y0, int &button_y, int &button_h) const
{
    button_h = std::max(28, ui_font().line_height() + 10);
    const int total_h = kPhoneH + 12 + button_h;
    x0 = (screen_w_ - kPhoneW) / 2;
    y0 = std::max(8, (screen_h_ - total_h) / 2);
    button_y = y0 + kPhoneH + 10;
}

// ---------------------------------------------------------------- the spellbook and the cookbook

namespace {
// The exe's window (its own figures): 600 x 382, here on the game's 620 x 400
// background, so (10, 9) in. The list (49, 54), four rows of 240 x 68; the right page's title (331, 8) and
// words (331, 54)-(571, 234), its picture's box at (420, 232), 130 x 90.
constexpr int kBookW = 620, kBookH = 400, kBookInX = 10, kBookInY = 9;
constexpr int kBookListX = 49, kBookListY = 54, kBookRowW = 240, kBookRowH = 68, kBookRows = 4;
constexpr int kBookRightX = 331, kBookTitleY = 8, kBookWordsY = 54, kBookWordsW = 240, kBookWordsBottom = 234;
constexpr int kBookPicX = 420, kBookPicY = 232;
constexpr int kBookButtonY = 346, kBookButtonH = 26, kBookTurnW = 66, kBookOkW = 84, kBookOkX = 600 - 20 - kBookOkW;
} // namespace

void LotUi::book_layout(int &x0, int &y0) const
{
    x0 = (screen_w_ - kBookW) / 2 + kBookInX;
    y0 = std::max(4, (screen_h_ - kBookH) / 2 - 16) + kBookInY;
}

void LotUi::draw_book(DrawList &out) const
{
    const Font &font = ui_font(), &small = ui_font_small();
    static const bool row_old = std::getenv("TS_BOOK_ROW_OLD") != nullptr;   // (the window as ours drew it before 2026-11-30)
    int x0, y0;
    book_layout(x0, y0);
    if (book_bg)
        out.sprite(*book_bg, x0 - kBookInX, y0 - kBookInY);
    else
        draw_dialog_box(out, x0 - kBookInX, y0 - kBookInY, kBookW, kBookH);
    const int n = int(dialog_.book_rows.size()), pages = std::max(1, (n + kBookRows - 1) / kBookRows);
    const int picked = std::clamp(dialog_.book_row, 0, std::max(0, n - 1)), page = picked / kBookRows;
    // The left page: the book's title (two lines at most), then the page's entries.
    {
        int ty = y0 + kBookTitleY;
        int shown = 0;
        for (const std::string &one : wrap_words(font, dialog_.title, kBookRowW)) {
            if (shown++ == 2)
                break;
            font.draw(out, x0 + kBookListX, ty, one, kWhite);
            ty += font.line_height();
        }
    }
    for (int r = 0; r < kBookRows; r++) {
        const int i = page * kBookRows + r, rx = x0 + kBookListX, ry = y0 + kBookListY + r * kBookRowH;
        // The row's picture: the entry picked is the row in its lit state, as the original's (the user's six pages
        // of the family spellbook captured there, 2026-11-30: the picked row a lighter blue, its three tiles too).
        // The art is one picture of three states one under another, a third of its height each (the exe's list
        // takes the row's height as the picture's over 3): the first as it lies, the
        // second ringed in white, the third lit. Each row is one of the game's ordinary buttons, and picking one
        // puts the last picked back and this one into its chosen state: no palette,
        // no way of drawing, the third state of the picture. Ours drew the first state for every row and a cyan
        // box of its own over the picked one.
        // The second state is the row under the pointer, when it has an entry and is not the one picked (captured
        // in the original, 2026-12-01: the white border, all 1,473 of its bright pixels, on such a row and on no
        // other; the picked row under the pointer stays lit, an empty one stays plain). The pointer is the one
        // drawn over the window, the stick's or the mouse's; not a finger's, which points at nothing until it
        // taps, and the tap picks. The same rows and edges as a tap's test (dialog_phone_tap).
        // TS_BOOK_ROW_OLD=1: the first state and our box, as before (and the window's other two below).
        if (book_rows_art && !row_old) {
            const int state_h = book_rows_art->height / 3;
            const float px = pointer_x_ - float(x0), py = pointer_y_ - float(y0);
            const bool pointed = pointer_input_ != Input::Touch && px >= kBookListX && px < kBookListX + kBookRowW && py >= kBookListY &&
                                 py < kBookListY + kBookRows * kBookRowH && int((py - kBookListY) / kBookRowH) == r;
            const int lit = i >= n || state_h < kBookRowH ? 0 : i == picked ? 2 : pointed ? 1 : 0;
            // (A part is drawn where it lies in the picture, the picture put at the place given: so the picture
            // goes up by the state's own height. That is what the first try at these states missed.)
            out.sprite_part(*book_rows_art, rx, ry - lit * state_h, 0, lit * state_h, kBookRowW, kBookRowH, false, false);
        } else if (book_rows_art) {
            out.sprite_part(*book_rows_art, rx, ry, 0, 0, kBookRowW, kBookRowH, false, false);
            if (i < n && i == picked) {
                constexpr uint32_t kRing = 0xffffff00u;
                out.rect(rx + 6, ry + 3, kBookRowW - 12, 2, kRing);
                out.rect(rx + 6, ry + kBookRowH - 5, kBookRowW - 12, 2, kRing);
                out.rect(rx + 4, ry + 5, 2, kBookRowH - 10, kRing);
                out.rect(rx + kBookRowW - 6, ry + 5, 2, kBookRowH - 10, kRing);
            }
        }
        else
            out.rect(rx, ry + 1, kBookRowW, kBookRowH - 2, i < n && i == picked ? 0xffe09840u : 0xffa05a00u);
        if (i >= n)
            continue;
        const DialogView::BookRow &row = dialog_.book_rows[size_t(i)];
        for (int k = 0; k < 3; k++) {   // its three ingredients, 45 wide at 32 + 68 k
            // Each on a tile, as the original's: the catalogue's thumbnail frame (Catalog/ThumbTemplate.BMP, its
            // first of four), 45 x 45 at 32 + 68 k across and 12 down the row, the same tile in the picked row as
            // in the others (measured on the capture of 2026-11-30: (104, 164, 184) inside in both; it is the row
            // behind that is lighter). Ours drew the pictures bare. With TS_BOOK_ROW_OLD=1: bare, as before.
            if (book_tile_art && !row_old)
                out.sprite_part(*book_tile_art, rx + 32 + 68 * k, ry + 12, 0, 0, 45, 45, false, false);
            if (const Image *pic = row.ingredient[k])
                out.sprite(*pic, rx + 32 + 68 * k + (45 - pic->width) / 2, ry + 6 + (kBookRowH - 12 - pic->height) / 2);
        }
    }
    // The right page: the picked entry's title, its words, the picture of what makes it.
    if (picked < n) {
        const DialogView::BookRow &row = dialog_.book_rows[size_t(picked)];
        int ty = y0 + kBookTitleY, shown = 0;
        for (const std::string &one : wrap_words(font, row.title, kBookWordsW)) {
            if (shown++ == 2)
                break;
            // (White, as the original's: "Unknown Spell" on the six captured pages. Ours drew it in the panel's cyan.)
            font.draw(out, x0 + kBookRightX, ty, one, row_old ? 0xffffff40u : kWhite);
            ty += font.line_height();
        }
        const int sl = small.line_height() + 1;
        int wy = y0 + kBookWordsY;
        size_t at = 0;
        while (at <= row.words.size() && wy + sl <= y0 + kBookWordsBottom) {   // (the words' own breaks, each wrapped)
            const size_t nl = std::min(row.words.find('\n', at), row.words.size());
            for (const std::string &one : wrap_words(small, row.words.substr(at, nl - at), kBookWordsW)) {
                if (wy + sl > y0 + kBookWordsBottom)
                    break;
                small.draw(out, x0 + kBookRightX, wy, one, kWhite);
                wy += sl;
            }
            at = nl + 1;
        }
        if (row.picture)
            out.sprite(*row.picture, x0 + kBookPicX, y0 + kBookPicY);
        // (The ingredients' names under the words' foot, small: the original's are tooltips, which a pad hasn't.)
        std::string names;
        for (int k = 0; k < 3; k++)
            if (!row.ingredient_name[k].empty())
                names += (names.empty() ? "" : ", ") + row.ingredient_name[k];
        int ny = y0 + kBookPicY + 8;
        for (const std::string &one : wrap_words(small, names, kBookPicX - kBookRightX - 8)) {
            small.draw(out, x0 + kBookRightX, ny, one, kDim);
            ny += sl;
        }
    }
    // Under the list "back", "Page n of m", "next" (back greyed on the first page, next on the last); OK at the right.
    auto button = [&](int bx, int w, const std::string &label, bool live) {
        const Image *art = dialog_button_art ? dialog_button_art(0, w, kBookButtonH) : nullptr;
        if (art)
            out.sprite(*art, bx, y0 + kBookButtonY);
        else
            out.sprite(rounded_box(w, kBookButtonH, 0xff8c2a00u, 0xff6e2000u), bx, y0 + kBookButtonY);
        font.draw(out, bx + (w - font.width(label)) / 2, font.centred_y_on(art, y0 + kBookButtonY, kBookButtonH), label,
                  live ? kWhite : 0xff909090u);
    };
    button(x0 + kBookListX, kBookTurnW, dialog_.book_back.empty() ? tr("back") : dialog_.book_back, page > 0);
    button(x0 + kBookListX + kBookRowW - kBookTurnW, kBookTurnW, dialog_.book_next.empty() ? tr("next") : dialog_.book_next, page + 1 < pages);
    {
        char words[96];
        std::snprintf(words, sizeof words, dialog_.book_page.find("%d") != std::string::npos ? dialog_.book_page.c_str() : "Page %d of %d",
                      page + 1, pages);
        small.draw(out, x0 + kBookListX + (kBookRowW - small.width(words)) / 2, small.centred_y(y0 + kBookButtonY, kBookButtonH), words, kWhite);
    }
    // (The one button at the right reads "Cancel" in the original, on every captured page of the spellbook; the
    // cookbook is the same window in the exe, its kind changing only which words are read. Ours
    // said "OK". What it does is the same: the book is closed.)
    button(x0 + kBookOkX, kBookOkW, tr(row_old ? "OK" : "Cancel"), true);
}

void LotUi::dialog_column(int dir)
{
    if (dialog_.book) {   // the book: a page back or on, its first entry picked
        const int n = int(dialog_.book_rows.size()), pages = std::max(1, (n + kBookRows - 1) / kBookRows);
        const int page = std::clamp(dialog_.book_row / kBookRows + dir, 0, pages - 1);
        if (page != dialog_.book_row / kBookRows)
            dialog_.book_row = page * kBookRows;
        touch();
        return;
    }
    if (!dialog_.phone)
        return;
    touch();
    dialog_.column = std::clamp(dialog_.column + dir, 0, 1);
}

bool LotUi::dialog_phone_tap(float x, float y)
{
    if (dialog_.book) {   // the book: an entry of the page, or "back" / "next"
        int x0, y0;
        book_layout(x0, y0);
        const int n = int(dialog_.book_rows.size()), page = std::clamp(dialog_.book_row, 0, std::max(0, n - 1)) / kBookRows;
        const float lx = x - float(x0), ly = y - float(y0);
        if (lx >= kBookListX && lx < kBookListX + kBookRowW && ly >= kBookListY && ly < kBookListY + kBookRows * kBookRowH) {
            const int i = page * kBookRows + int((ly - kBookListY) / kBookRowH);
            if (i < n) {
                dialog_.book_row = i;
                touch();
            }
            return true;
        }
        if (ly >= kBookButtonY - 4 && ly < kBookButtonY + kBookButtonH + 4) {
            if (lx >= kBookListX - 4 && lx < kBookListX + kBookTurnW + 4) {
                dialog_column(-1);
                return true;
            }
            if (lx >= kBookListX + kBookRowW - kBookTurnW - 4 && lx < kBookListX + kBookRowW + 4) {
                dialog_column(1);
                return true;
            }
        }
        return false;
    }
    if (!dialog_.phone)
        return false;
    int x0, y0, button_y, button_h;
    phone_layout(x0, y0, button_y, button_h);
    const int rows = phone_rows_shown();
    const int row = int(std::floor((y - float(y0 + kPhoneRowsTop)) / float(kPhoneRow)));
    if (row < 0 || row >= rows)
        return false;
    auto first = [&](int pick, int count) { return std::clamp(pick - rows + 1, 0, std::max(0, count - rows)); };
    if (x >= float(x0 + kPhoneLeftX - 8) && x < float(x0 + kPhoneLeftX + kPhonePaneW)) {
        const int i = first(dialog_.family, int(dialog_.families.size())) + row;
        if (i < int(dialog_.families.size())) {
            touch();
            if (dialog_.family != i)
                dialog_.member = 0;
            dialog_.family = i;
            dialog_.column = 0;
        }
        return true;
    }
    if (x >= float(x0 + kPhoneRightX - 8) && x < float(x0 + kPhoneRightX + kPhonePaneW) &&
        size_t(dialog_.family) < dialog_.families.size()) {
        const auto &f = dialog_.families[size_t(dialog_.family)];
        const int i = first(dialog_.member, int(f.choices.size())) + row;
        if (i < int(f.choices.size())) {
            touch();
            dialog_.member = i;
            dialog_.column = 1;
        }
        return true;
    }
    return false;
}

void LotUi::draw_phone_book(DrawList &out) const
{
    const Font &font = ui_font();
    const int line = font.line_height();
    int x0, y0, button_y, button_h;
    phone_layout(x0, y0, button_y, button_h);
    // The box round it all, as the game's dialogs, and its two panes (the game's own background).
    draw_dialog_box(out, x0 - 12, y0 - 10, kPhoneW + 24, kPhoneH + 22 + button_h + 12);
    if (phone_book_bg)
        out.sprite(*phone_book_bg, x0, y0);
    else {
        out.rect(x0 + 52, y0 + 4, kPhoneW - 56, 36, 0xff3b0000u);
        out.rect(x0 + 8, y0 + 56, 298, 296, 0xff3b0000u);
        out.rect(x0 + 320, y0 + 56, 297, 296, 0xff3b0000u);
    }
    const DialogView::PhoneFamily *fam =
        size_t(dialog_.family) < dialog_.families.size() ? &dialog_.families[size_t(dialog_.family)] : nullptr;
    // The face by the line is the picked Sim's, as the original's (the user's screenshot of it: Chris
    // Harper's by "Call Chris Harper."; ours showed the caller's, 2026-11-10). TS_PHONE_FACE_OLD=1.
    static const bool face_old = std::getenv("TS_PHONE_FACE_OLD") != nullptr;
    const Image *face = dialog_.face;
    if (!face_old && fam && size_t(dialog_.member) < fam->faces.size() && fam->faces[size_t(dialog_.member)])
        face = fam->faces[size_t(dialog_.member)];
    if (face)
        out.sprite(*face, x0 + 4 + (44 - face->width) / 2, y0 + 2 + (40 - face->height) / 2);
    const int pick = fam && size_t(dialog_.member) < fam->choices.size() ? fam->choices[size_t(dialog_.member)] : -1;
    if (dialog_.families.empty() && !dialog_.phone_empty.empty())
        font.draw(out, x0 + 64, y0 + 4 + (36 - line) / 2, dialog_.phone_empty, 0xffe8e8e8u);
    if (pick >= 0 && size_t(pick) < dialog_.buttons.size()) {   // the full name, as the original's ("Call Chris Harper.")
        std::string who = fam->shown[size_t(dialog_.member)];
        if (!fam->townies && who.find(' ') == std::string::npos)
            who += " " + fam->name;
        font.draw(out, x0 + 64, y0 + 4 + (36 - line) / 2, trf("Call %s.", who.c_str()), 0xffe8e8e8u);
    }
    // The lists: the picked one cyan, the column the D-pad moves in brighter.
    constexpr uint32_t kCyan = 0xffffff40u, kName = 0xffd0d0d0u, kNameLit = kWhite;
    const int rows = phone_rows_shown();
    auto column = [&](int x, const std::vector<std::string> &names, int picked, bool active) {
        const int first = std::clamp(picked - rows + 1, 0, std::max(0, int(names.size()) - rows));
        for (int r = 0; r < rows && first + r < int(names.size()); r++) {
            const int i = first + r;
            const uint32_t c = i == picked ? kCyan : active ? kNameLit : kName;
            font.draw(out, x, y0 + kPhoneRowsTop + r * kPhoneRow, names[size_t(i)], c);
            if (i == picked && active)   // where the D-pad is: underlined
                out.rect(x, y0 + kPhoneRowsTop + r * kPhoneRow + line, font.width(names[size_t(i)]), 1, kCyan);
        }
    };
    std::vector<std::string> fam_names;
    for (const auto &f : dialog_.families)
        fam_names.push_back(f.name);
    column(x0 + kPhoneLeftX, fam_names, dialog_.family, dialog_.column == 0);
    if (fam)
        column(x0 + kPhoneRightX, fam->shown, dialog_.member, dialog_.column == 1);
    // Call at the left, the phone between, Cancel at the right.
    const int cancel_x = x0 + kPhoneW - kPhoneButtonW - 4, call_x = x0 + 4;
    for (int b = 0; b < 2; b++) {
        const int bx = b == 0 ? call_x : cancel_x;
        const std::string label = tr(b == 0 ? "Call" : "Cancel");
        const Image *art = dialog_button_art ? dialog_button_art(0, kPhoneButtonW, button_h) : nullptr;
        if (art)
            out.sprite(*art, bx, button_y);
        else
            out.sprite(rounded_box(kPhoneButtonW, button_h, 0xff8c2a00u, 0xff6e2000u), bx, button_y);
        // (Call greyed with nobody to call, as the original's: Bob Newbie's empty book, 2026-11-20.)
        const bool greyed = b == 0 && pick < 0;
        font.draw(out, bx + (kPhoneButtonW - font.width(label)) / 2, font.centred_y_on(art, button_y, button_h), label,
                  greyed ? 0xff806040u : kWhite);
    }
    if (phone_icon)
        out.sprite(*phone_icon, x0 + (kPhoneW - phone_icon->width) / 2, button_y + (button_h - phone_icon->height) / 2);
}

void LotUi::dialog_step(int delta)
{
    touch();
    if (dialog_.book) {   // the book: up and down its entries, the page following
        dialog_.book_row = std::clamp(dialog_.book_row + delta, 0, std::max(0, int(dialog_.book_rows.size()) - 1));
        return;
    }
    if (dialog_.phone) {   // up and down the column the D-pad is in
        if (dialog_.column == 0 && !dialog_.families.empty()) {
            const int n = int(dialog_.families.size());
            const int was = dialog_.family;
            dialog_.family = std::clamp(dialog_.family + delta, 0, n - 1);
            if (dialog_.family != was)
                dialog_.member = 0;
        } else if (size_t(dialog_.family) < dialog_.families.size()) {
            const int n = int(dialog_.families[size_t(dialog_.family)].choices.size());
            dialog_.member = std::clamp(dialog_.member + delta, 0, std::max(0, n - 1));
        }
        return;
    }
    if (dialog_.buttons.empty())
        return;
    const int n = int(dialog_.buttons.size());
    dialog_.pointed = ((dialog_.pointed + delta) % n + n) % n;
    const int dir = delta < 0 ? -1 : 1;   // past the ones that can't be chosen (all of them: it stays)
    for (int k = 0; k < n && dialog_disabled(dialog_.pointed); k++)
        dialog_.pointed = ((dialog_.pointed + dir) % n + n) % n;
}

void LotUi::dialog_layout(int w, int h, int &bx, int &by, int &bw, int &bh, std::vector<std::string> &lines,
                          std::vector<DialogButton> &buttons, int &button_h) const
{
    const Font &font = ui_font();
    const int line = font.line_height();
    bw = std::min(w - 40, 560);
    if (dialog_.alert) {   // as wide as its widest line
        int widest = font.width(dialog_.title);
        size_t at = 0;
        while (at <= dialog_.message.size()) {
            const size_t nl = std::min(dialog_.message.find('\n', at), dialog_.message.size());
            widest = std::max(widest, font.width(dialog_.message.substr(at, nl - at)));
            at = nl + 1;
        }
        bw = std::clamp(widest + 64, 180, bw);
    }
    // A row of buttons wider than that (Hot Date's "Invite Downtown / Invite On Vacation / Invite to
    // Old Town" ran past the box's edges, the user's 2026-11-04 report): the box as wide as the row,
    // up to the screen; past that the buttons' padding narrows (button_pad, below).
    int button_pad = 40;
    if (!dialog_.list && !dialog_.picker && !dialog_.buttons.empty()) {
        auto row_w = [&](int pad) {
            int t = 0;
            for (const std::string &b : dialog_.buttons)
                t += font.width(b) + pad + 12;
            return t - 12;
        };
        while (button_pad > 12 && row_w(button_pad) + 40 > w - 16)
            button_pad -= 4;
        bw = std::max(bw, std::min(row_w(button_pad) + 40, w - 16));
    }
    if (!dialog_.table.empty()) {   // a table: its widest label beside two columns of figures
        int widest = 0;
        for (const DialogView::TableRow &r : dialog_.table)
            widest = std::max(widest, r.centred ? font.width(r.label) : font.width(r.label) + 24 * r.indent + 2 * kTableColumn);
        bw = std::clamp(widest + 48, 300, w - 24);
    }
    if (dialog_.list) {   // a list (the options, the phone book): as wide as its widest line
        int widest = font.width(dialog_.title);
        for (size_t i = 0; i < dialog_.buttons.size(); i++) {
            const Image *pic = i < dialog_.button_icons.size() ? dialog_.button_icons[i] : nullptr;
            const int cw = i < dialog_.controls.size() ? control_width(dialog_.controls[i]) : 0;
            widest = std::max(widest, font.width(dialog_.buttons[i]) + (pic ? pic->width + 8 : 0) + (cw ? cw + 24 : 0));
        }
        bw = std::clamp(widest + 72, 260, w - 40);
    }
    const int frame_w = dialog_.icon_w > 0 ? dialog_.icon_w : kDialogIcon, frame_h = dialog_.icon_h > 0 ? dialog_.icon_h : kDialogIcon;
    const int face_glow_w = dialog_.icon_face && !dialog_.icon.empty() && !dialog_.picker ? kFaceGlow : 0;
    const int icon_w = dialog_.icon.empty() ? 0 : frame_w + 16 + 2 * face_glow_w;   // the picture's column
    const int text_w = bw - 32 - icon_w;
    // The words in one straight column beside the picture, all the way down (the user, 2026-11-25, of the seed
    // counter's box, its last lines run back to the box's edge under the picture: "the wrap under the image
    // looks tacky. Keep it a straight even paragraph"). The game's own runs them under the picture, the full
    // width, once past it: TS_DIALOG_WRAP_OLD=1.
    // (The picture starts under the title now, level with the words: all its height is beside them.)
    static const bool picture_top = std::getenv("TS_DIALOG_PICTURE_TOP") != nullptr;
    static const bool wrap_old = std::getenv("TS_DIALOG_WRAP_OLD") != nullptr;
    const int title_rows = dialog_.title.empty() || !picture_top ? 0 : line + 10;
    const int beside = wrap_old && icon_w && !dialog_.picker && !dialog_.list && !dialog_.text_entry
                           ? std::max(0, (2 + frame_h + 6 - title_rows + line + 1) / (line + 2))
                           : 1 << 20;
    // Word wrap, keeping the game's own line breaks.
    lines.clear();
    std::string para;
    auto flush = [&](const std::string &p) {   // (ui/text.h wrap_words: the first lines beside the picture)
        const size_t before = lines.size();
        for (std::string &one : wrap_words(font, p, [&](size_t k) { return int(before + k) < beside ? text_w : bw - 32; }))
            lines.push_back(std::move(one));
    };
    for (char c : dialog_.message) {
        if (c == '\n') {
            flush(para);
            para.clear();
        } else if (c != '\r') {
            para += c;
        }
    }
    if (!dialog_.message.empty())
        flush(para);
    button_h = line + 12;
    const int title_h = dialog_.title.empty() ? 0 : line + 10;
    buttons.clear();
    if (dialog_.picker) {
        // As the original's "Please Select Outfit" (captured 2026-10-31): a narrow box, the title,
        // the picture large in the middle with an arrow either side (buttons 0 and 1), a line
        // under it (the price), OK and Cancel (2 and 3) along the bottom.
        const int arrow_w = 28;
        bw = std::clamp(frame_w + 2 * (arrow_w + 14) + 16, 260, w - 40);
        bh = 14 + title_h + frame_h + 6 + int(lines.size()) * (line + 2) + 10 + button_h + 16;
        bx = (w - bw) / 2;
        by = std::max(6, (h - bh) / 2);
        const int picture_y = by + 14 + title_h;
        const int mid_y = picture_y + frame_h / 2 - button_h / 2;
        buttons.push_back({ bx + 10, mid_y, arrow_w, 0 });
        buttons.push_back({ bx + bw - 10 - arrow_w, mid_y, arrow_w, 1 });
        const int button_y = by + bh - 16 - button_h;
        int total = 0;
        for (size_t i = 2; i < dialog_.buttons.size(); i++)
            total += font.width(dialog_.buttons[i]) + 40 + 12;
        int x = bx + (bw - total + 12) / 2;
        for (size_t i = 2; i < dialog_.buttons.size(); i++) {
            const int bwid = font.width(dialog_.buttons[i]) + 40;
            buttons.push_back({ x, button_y, bwid, int(i) });
            x += bwid + 12;
        }
        return;
    }
    const int text_h = std::max(16 + title_h + int(lines.size() + dialog_.table.size()) * (line + 2) + (dialog_.text_entry ? line + 14 : 0) +
                                    (dialog_.second_entry ? 3 * line + 20 : 0) + 14,
                                dialog_.icon.empty() ? 0 : 16 + (picture_top ? 0 : title_h) + frame_h + 14 +
                                                               (title_h && !picture_top ? face_glow_w : 2 * face_glow_w));
    if (dialog_.list) {
        // One choice a row, as many rows as fit, scrolled to keep the pointed one in view.
        const int n = int(dialog_.buttons.size());
        for (const Image *pic : dialog_.button_icons)   // (rows as tall as their pictures: the callers' faces)
            if (pic)
                button_h = std::max(button_h, pic->height + 6);
        const int rows = std::max(1, std::min(n, (h - 40 - text_h - 16) / (button_h + 4)));
        int scroll = std::clamp(dialog_.scroll, std::max(0, dialog_.pointed - rows + 1), std::max(0, dialog_.pointed));
        scroll = std::clamp(scroll, 0, std::max(0, n - rows));
        const_cast<DialogView &>(dialog_).scroll = scroll;
        const bool bar = n > rows;   // a scroll bar down the right (the user, 2026-11-04: no way to see the rest)
        if (bar)
            bw = std::min(bw + kListBarW + 6, w - 16);
        bh = text_h + rows * (button_h + 4) + 12;
        if (!dialog_.footer.empty()) {   // (a small line under the rows: the options' build number)
            bh += ui_font_small().line_height() + 2;
            bw = std::max(bw, std::min(w - 16, ui_font_small().width(dialog_.footer) + 36));   // a long translation
        }
        bx = (w - bw) / 2;
        by = std::max(10, (h - bh) / 2);
        for (int r = 0; r < rows && scroll + r < n; r++)
            buttons.push_back({ bx + 16, by + text_h + r * (button_h + 4), bw - 32 - (bar ? kListBarW + 6 : 0), scroll + r });
        return;
    }
    bh = text_h + button_h + 16;
    bx = (w - bw) / 2;
    by = std::max(10, (h - bh) / 2);
    const int button_y = by + bh - 16 - button_h;
    int total = 0;
    for (const std::string &b : dialog_.buttons)
        total += font.width(b) + button_pad + 12;
    int x = bx + (bw - total + 12) / 2;
    for (size_t i = 0; i < dialog_.buttons.size(); i++) {
        const int bwid = font.width(dialog_.buttons[i]) + button_pad;
        buttons.push_back({ x, button_y, bwid, int(i) });
        x += bwid + 12;
    }
}

int LotUi::dialog_entry_at(float x, float y) const
{
    if (!dialog_open() || !dialog_.text_entry)
        return -1;
    for (int i = 0; i < (dialog_.second_entry ? 2 : 1); i++) {
        const auto &r = field_rects_[i];
        if (x >= float(r[0]) && x < float(r[0] + r[2]) && y >= float(r[1]) && y < float(r[1] + r[3]))
            return i;
    }
    return -1;
}

int LotUi::dialog_button_at(float x, float y) const
{
    if (dialog_.book) {   // OK
        int x0, y0;
        book_layout(x0, y0);
        return x >= float(x0 + kBookOkX - 4) && x < float(x0 + kBookOkX + kBookOkW + 4) && y >= float(y0 + kBookButtonY - 4) &&
                       y < float(y0 + kBookButtonY + kBookButtonH + 4)
                   ? 0
                   : -1;
    }
    if (dialog_.phone) {   // Call (the Sim picked) or Cancel
        int x0, y0, button_y, button_h;
        phone_layout(x0, y0, button_y, button_h);
        if (y >= float(button_y) && y < float(button_y + button_h)) {
            if (x >= float(x0 + 4) && x < float(x0 + 4 + kPhoneButtonW))
                return dialog_choice();
            if (x >= float(x0 + kPhoneW - kPhoneButtonW - 4) && x < float(x0 + kPhoneW - 4))
                return dialog_.cancel_index;
        }
        return -1;
    }
    int bx, by, bw, bh, button_h;
    std::vector<std::string> lines;
    std::vector<DialogButton> buttons;
    dialog_layout(screen_w_, screen_h_, bx, by, bw, bh, lines, buttons, button_h);
    for (const DialogButton &b : buttons)
        if (x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + button_h)
            return b.index;
    return -1;
}

void draw_dialog_box(DrawList &out, int bx, int by, int bw, int bh)
{
    // The game's dialog bevel, as measured from its screens: the navy box, a lavender
    // highlight along the top fading into it, a faint light band down the left, and
    // the right and bottom shading darker towards the edge.
    auto abgr = [](int r, int g, int b) { return 0xff000000u | uint32_t(b) << 16 | uint32_t(g) << 8 | uint32_t(r); };
    constexpr int kNavy = 82;   // the box's blue, (0, 0, 82) as measured
    out.rect(bx, by, bw, bh, abgr(0, 0, kNavy));
    static const int kTop[6][3] = { { 115, 107, 158 }, { 115, 110, 164 }, { 126, 126, 186 },
                                    { 110, 113, 180 }, { 55, 59, 132 }, { 12, 15, 94 } };
    static const int kLeft[7] = { 9, 5, 7, 16, 21, 14, 4 };   // added to the navy's red and green
    for (int i = 0; i < 10; i++) {   // right and bottom: 100% of the navy down to 40% at the edge
        const float k = 1.0f - 0.6f * float(i + 1) / 10.0f;
        const uint32_t c = abgr(0, 0, int(float(kNavy) * k));
        out.rect(bx + bw - 10 + i, by, 1, bh, c);
        out.rect(bx, by + bh - 10 + i, bw - 10 + i, 1, c);
    }
    for (int i = 0; i < 7; i++)
        out.rect(bx + i, by, 1, bh - 10, abgr(kLeft[i], kLeft[i] + 2, kNavy + kLeft[i] / 2));
    for (int i = 0; i < 6; i++)
        out.rect(bx + (i < 4 ? 0 : 1), by + i, bw - 10 - (i < 4 ? 0 : 1), 1, abgr(kTop[i][0], kTop[i][1], kTop[i][2]));
}

void LotUi::draw_dialog(DrawList &out, int w, int h) const
{
    // As the game: a navy box with a light edge, the title centred, the picture in a
    // framed square on the left, white words, the blue lozenge buttons.
    if (dialog_.phone) {
        draw_phone_book(out);
        return;
    }
    if (dialog_.book) {
        draw_book(out);
        return;
    }
    const Font &font = ui_font();
    const int line = font.line_height();
    int bx, by, bw, bh, button_h;
    std::vector<std::string> lines;
    std::vector<DialogButton> buttons;
    dialog_layout(w, h, bx, by, bw, bh, lines, buttons, button_h);
    out.rect(0, 0, w, h, 0x60000000u);   // the game waits
    draw_dialog_box(out, bx, by, bw, bh);
    int y = by + 14;
    // The picture level with the words, under the title's row (the user, 2026-11-14: "in line with the
    // text body not the title"; it stood beside the title). TS_DIALOG_PICTURE_TOP=1: as before.
    static const bool picture_top = std::getenv("TS_DIALOG_PICTURE_TOP") != nullptr;
    const bool beside = !dialog_.icon.empty() && !dialog_.picker;
    const int face_glow_w = dialog_.icon_face && beside ? kFaceGlow : 0;   // (a face's glow: room for it either side, and above with no title's row there)
    const int picture_y = y + (picture_top || dialog_.title.empty() ? face_glow_w : line + 10);
    const int frame_w = dialog_.icon_w > 0 ? dialog_.icon_w : kDialogIcon, frame_h = dialog_.icon_h > 0 ? dialog_.icon_h : kDialogIcon;
    if (!dialog_.title.empty()) {
        // Centred on the box: the picture starts under the title now (the user, 2026-11-14: "the title
        // ... looks a little to the right"; it was centred over the words beside the picture, 50 px
        // right of the box's middle). With TS_DIALOG_PICTURE_TOP=1, over the words, as before.
        const bool over_words = beside && picture_top;
        const int left = over_words ? bx + 16 + frame_w + 16 : bx, wide = over_words ? bw - 32 - frame_w - 16 : bw;
        // A menu (a list of choices under a title and nothing else: the options and their pages): the title's
        // capitals midway between the box's top edge and its first row. It was drawn 14 under the box's top
        // whatever followed: on the Vita 11 rows clear above its capitals and 32 below them, "more space under
        // than above the text for the titles it should be even" (the user, 2026-11-26, a photo of Gameplay
        // Modifiers). TS_MENU_TITLE_OLD=1: as before.
        static const bool title_old = std::getenv("TS_MENU_TITLE_OLD") != nullptr;
        int title_y = y;
        if (!title_old && dialog_.list && lines.empty() && dialog_.icon.empty() && !buttons.empty() && !dialog_.alert) {
            int first = buttons[0].y;
            for (const DialogButton &b : buttons)
                first = std::min(first, b.y);
            if (first > by + 6 + line)
                title_y = font.centred_y(by + 6, first - (by + 6));
        }
        font.draw(out, dialog_.alert ? bx + 20 : left + (wide - font.width(dialog_.title)) / 2, title_y, dialog_.title, kWhite);
        y += line + 10;
    }
    int text_x = bx + 16;
    if (dialog_.picker) {   // the picture in the middle, the words under it, the arrows beside it
        const int fw = dialog_.icon_w > 0 ? dialog_.icon_w : kDialogIcon, fh = dialog_.icon_h > 0 ? dialog_.icon_h : kDialogIcon;
        const int ix = bx + (bw - fw) / 2, iy = y;   // (no frame: the original's Sim stands on the box itself)
        for (DrawCmd c : dialog_.icon) {
            if (c.kind == DrawKind::Triangle)
                for (int k = 0; k < 3; k++) {
                    c.px[k] += float(ix + fw / 2);
                    c.py[k] += float(iy + fh / 2);
                }
            else {
                c.x += ix + fw / 2;
                c.y += iy + fh / 2;
            }
            out.cmds.push_back(c);
        }
        y += fh + 6;
        for (const std::string &l : lines) {
            font.draw(out, bx + (bw - font.width(l)) / 2, y, l, kWhite);
            y += line + 2;
        }
        for (const DialogButton &b : buttons) {
            const bool lit = b.index == dialog_.pointed;
            const std::string &label = dialog_.buttons[size_t(b.index)];
            if (b.index <= 1) {   // an arrow: the original's chevron (14 x 24), cyan when pointed
                const Image &art = chevron(14, 24, 4, b.index == 1, lit ? 0xfffff070u : kWhite);
                out.sprite(art, b.x + (b.w - art.width) / 2, b.y + (button_h - art.height) / 2);
                continue;
            }
            const Image *art = dialog_button_art ? dialog_button_art(lit ? 1 : 0, b.w, button_h) : nullptr;
            if (art)
                out.sprite(*art, b.x, b.y);
            else
                out.sprite(rounded_box(b.w, button_h, lit ? 0xffb43c08u : 0xff8c2a00u, lit ? 0xffe0e0e0u : 0xff6e2000u), b.x, b.y);
            const int push = lit && art ? 1 : 0;
            font.draw(out, b.x + (b.w - font.width(label)) / 2 + push, font.centred_y_on(art, b.y, button_h) + push, label,
                      lit && art ? 0xfffff070u : kWhite);
        }
        return;
    }
    if (!dialog_.icon.empty()) {
        const int fw = dialog_.icon_w > 0 ? dialog_.icon_w : kDialogIcon, fh = dialog_.icon_h > 0 ? dialog_.icon_h : kDialogIcon;
        const int ix = bx + 18 + face_glow_w, iy = picture_y + 2;
        if (dialog_.icon_face) {   // the glow, then the thumbnail's two-pixel edge: (80, 80, 136) outside, (160, 164, 192) inside, on (0, 0, 80)
            const Image &glow = face_glow();
            out.sprite(glow, ix + fw / 2 - glow.width / 2, iy + fh / 2 - glow.height / 2);
            out.sprite(face_frame(), ix + (fw - 45) / 2, iy + (fh - 45) / 2);
        } else if (!dialog_.icon_plain)
            out.sprite(rounded_box(fw, fh, 0xff670500u, 0xffff9b85u), ix, iy);   // edge (133, 155, 255)
        for (DrawCmd c : dialog_.icon) {
            if (c.kind == DrawKind::Triangle)
                for (int k = 0; k < 3; k++) {
                    c.px[k] += float(ix + fw / 2);
                    c.py[k] += float(iy + fh / 2);
                }
            else {
                c.x += ix + fw / 2;
                c.y += iy + fh / 2;
            }
            out.cmds.push_back(c);
        }
        text_x += fw + 16 + 2 * face_glow_w;
    }
    const int picture_foot = picture_y + 2 + frame_h + 6;
    // The words centred up and down in the room they have (between the title and the buttons, the
    // picture's height beside it): a short message sat at the box's top with the picture's height
    // of space under it (the wallet's $100, the user's 2026-11-07 shot). Lists, pickers and typing
    // keep theirs. TS_DIALOG_TEXT_TOP=1: at the top, as before.
    static const bool text_top = std::getenv("TS_DIALOG_TEXT_TOP") != nullptr;
    if (!text_top && !dialog_.list && !dialog_.text_entry && !lines.empty()) {
        const int block = int(lines.size()) * (line + 2) - 2;
        int bottom = by + bh - 14;
        for (const DialogButton &b : buttons)
            bottom = std::min(bottom, b.y - 10);
        if (beside)   // beside the picture: within its height when the words fit there
            bottom = std::max(std::min(bottom, picture_foot - 6), y + block);
        if (bottom - y > block)
            y += (bottom - y - block) / 2;
    }
    static const bool under_picture = std::getenv("TS_DIALOG_WRAP_OLD") != nullptr;   // (the words back at the box's edge once past the picture)
    for (const std::string &l : lines) {
        font.draw(out, dialog_.alert ? bx + (bw - font.width(l)) / 2
                       : under_picture && beside && !dialog_.list && !dialog_.text_entry && y >= picture_foot ? bx + 16 : text_x, y, l, kWhite);
        y += line + 2;
    }
    for (const DialogView::TableRow &r : dialog_.table) {   // the Budget window's rows
        constexpr uint32_t kRed = 0xff3c3cf0u;   // (a negative figure, as the game's)
        if (r.centred) {
            font.draw(out, bx + (bw - font.width(r.label)) / 2, y, r.label, kWhite);
        } else {
            font.draw(out, bx + 20 + 24 * r.indent, y, r.label, kWhite);
            const int right_b = bx + bw - 24, right_a = right_b - kTableColumn;
            if (!r.a.empty())
                font.draw(out, right_a - font.width(r.a), y, r.a, r.red_a ? kRed : kWhite);
            if (!r.b.empty())
                font.draw(out, right_b - font.width(r.b), y, r.b, r.red_b ? kRed : kWhite);
        }
        y += line + 2;
    }
    if (dialog_.text_entry) {   // the name typed so far, in a dark field with a cursor after it
        const int fw = bx + bw - 16 - text_x;
        const bool first = !dialog_.second_entry || dialog_.entry_focus == 0;
        out.rect(text_x, y + 4, fw, line + 6, 0xff401000u);
        if (dialog_.second_entry && first)   // the field taking the typing, outlined
            out.sprite(rounded_box(fw, line + 6, 0x00000000u, kPointed), text_x, y + 4);
        font.draw(out, text_x + 6, y + 7, dialog_.entry + (first ? "_" : ""), kWhite);
        field_rects_[0] = { text_x, y + 4, fw, line + 6 };
        y += line + 14;
        if (dialog_.second_entry) {   // the description: three lines, wrapped
            const bool second = dialog_.entry_focus == 1;
            const int fh = 3 * line + 12;
            out.rect(text_x, y + 4, fw, fh, 0xff401000u);
            if (second)
                out.sprite(rounded_box(fw, fh, 0x00000000u, kPointed), text_x, y + 4);
            const std::string text = dialog_.entry2 + (second ? "_" : "");
            const std::vector<std::string> rows = wrap_words(font, text, fw - 12);   // (ui/text.h)
            const size_t from = rows.size() > 3 ? rows.size() - 3 : 0;   // the end in view while typing
            for (size_t r = from; r < rows.size(); r++)
                font.draw(out, text_x + 6, y + 7 + int(r - from) * line, rows[r], kWhite);
            field_rects_[1] = { text_x, y + 4, fw, fh };
            y += fh + 8;
        }
    }
    for (const DialogButton &b : buttons) {
        const bool off = dialog_disabled(b.index);   // greyed: can't be chosen now
        const bool lit = b.index == dialog_.pointed && !off;
        const std::string &label = dialog_.buttons[size_t(b.index)];
        const Image *art = dialog_button_art && !dialog_.list ? dialog_button_art(off ? 3 : lit ? 1 : 0, b.w, button_h) : nullptr;
        if (art)
            out.sprite(*art, b.x, b.y);
        else
            out.sprite(rounded_box(b.w, button_h, off ? 0xff6a3a28u : lit ? 0xffb43c08u : 0xff8c2a00u,
                                   lit ? 0xffe0e0e0u : 0xff6e2000u),
                       b.x, b.y);
        // The pointed one pressed in (the game's second state), its words a pixel down
        // and right as a pushed button's, and cyan so the pad's choice is plain to see.
        const int push = lit && art ? 1 : 0;
        int tx = (dialog_.list ? b.x + 12 : b.x + (b.w - font.width(label)) / 2) + push;
        if (const Image *pic = size_t(b.index) < dialog_.button_icons.size() ? dialog_.button_icons[size_t(b.index)] : nullptr) {
            int body_top, body_h;
            art_body_rows(art, button_h, body_top, body_h);
            out.sprite(*pic, tx, b.y + body_top + (body_h - pic->height) / 2);
            tx += pic->width + 8;
        }
        font.draw(out, tx, font.centred_y_on(art, b.y, button_h) + push, label, off ? 0xffa09088u : lit && art ? 0xfffff070u : kWhite);
        if (size_t(b.index) < dialog_.controls.size() && dialog_.controls[size_t(b.index)].kind)
            draw_control(out, dialog_.controls[size_t(b.index)], b.x + b.w - 12, b.y, button_h, lit);
    }
    if (dialog_.list && !buttons.empty() && int(buttons.size()) < int(dialog_.buttons.size())) {
        // The scroll bar: a track the rows' height with an arrow at each end, the thumb the shown
        // part's share (tap above or below it for a page, the arrows for a row: dialog_scroll_tap).
        const int n = int(dialog_.buttons.size()), rows = int(buttons.size());
        const int tx = bx + bw - 16 - kListBarW, ty = buttons.front().y, th = buttons.back().y + button_h - ty;
        constexpr uint32_t kTrack = 0xff3a1400u, kThumb = 0xffd8c8b8u, kEdge = 0xff401000u;
        out.sprite(rounded_box(kListBarW, th, kTrack, kEdge), tx, ty);
        const int arrow = kListBarW;   // square arrow cells at the ends
        out.sprite(page_arrow_v(kListBarW - 8, arrow - 10, false, dialog_.scroll > 0 ? kThumb : 0xff806860u, kEdge), tx + 4, ty + 5);
        out.sprite(page_arrow_v(kListBarW - 8, arrow - 10, true, dialog_.scroll + rows < n ? kThumb : 0xff806860u, kEdge), tx + 4,
                   ty + th - arrow + 5);
        const int track_y = ty + arrow, track_h = std::max(8, th - 2 * arrow);
        const int thumb_h = std::max(12, track_h * rows / n);
        const int thumb_y = track_y + (n > rows ? (track_h - thumb_h) * dialog_.scroll / (n - rows) : 0);
        out.sprite(rounded_box(kListBarW - 6, thumb_h, kThumb, kEdge), tx + 3, thumb_y);
    }
    if (!dialog_.footer.empty()) {   // small and dim, at the box's bottom right (or centred: a notice)
        const Font &small = ui_font_small();
        const int fw = small.width(dialog_.footer);
        small.draw(out, dialog_.footer_centred ? bx + (bw - fw) / 2 : bx + bw - 18 - fw, by + bh - small.line_height() - 8,
                   dialog_.footer, 0xffb0a0a0u, false);
    }
}

int LotUi::control_width(const DialogView::LineControl &c) const
{
    const int arrow = kStepperArrowW;
    switch (c.kind) {
    case 1: return opt_tick[0] ? opt_tick[0]->width : 20;
    case 2: return kSliderW + 6;
    case 3: return 2 * arrow + (c.text_language ? ui_font_for(c.text_language) : ui_font()).width(c.text) + 16;
    default: return 0;
    }
}

void LotUi::draw_control(DrawList &out, const DialogView::LineControl &c, int right, int y, int h, bool lit) const
{
    const Font &font = ui_font();
    const int cw = control_width(c);
    const int x = right - cw;
    switch (c.kind) {
    case 1: {   // the game's tick box: off or on, lit when pointed
        const Image *box = opt_tick[(c.value ? 1 : 0) + (lit ? 2 : 0)];
        if (!box)
            box = opt_tick[c.value ? 1 : 0];
        if (box)
            out.sprite(*box, x, y + (h - box->height) / 2);
        else {
            out.rect(x, y + h / 2 - 8, 16, 16, 0xffffff00u);
            out.rect(x + 2, y + h / 2 - 6, 12, 12, c.value ? 0xffffff00u : 0xff400000u);
        }
        break;
    }
    case 2: {   // the track and its thumb at the value
        const Image *track = opt_track[lit ? 1 : 0] ? opt_track[lit ? 1 : 0] : opt_track[0];
        const Image *thumb = opt_thumb[lit ? 1 : 0] ? opt_thumb[lit ? 1 : 0] : opt_thumb[0];
        const int tx = x + 3;
        if (track)
            out.sprite(*track, tx, y + (h - track->height) / 2);
        else
            out.rect(tx, y + h / 2 - 3, kSliderW, 6, 0xffd0c0c0u);
        const int tw = thumb ? thumb->width : 8, th = thumb ? thumb->height : 14;
        const int at = tx + (kSliderW - tw) * std::clamp(c.value, 0, std::max(1, c.max)) / std::max(1, c.max);
        if (thumb)
            out.sprite(*thumb, at, y + (h - th) / 2);
        else
            out.rect(at, y + (h - th) / 2, tw, th, 0xffe0e0e0u);
        break;
    }
    case 3: {   // < value >: the dialogs' chevrons (the original's picker arrows), cyan when pointed
        const int aw = kStepperArrowW, ah = std::max(10, h - 12);
        const uint32_t colour = lit ? 0xfffff070u : 0xffd8d8d8u;
        const Image &left = chevron(aw, ah, 3, false, colour), &rightp = chevron(aw, ah, 3, true, colour);
        out.sprite(left, x, y + (h - left.height) / 2);
        out.sprite(rightp, right - aw, y + (h - rightp.height) / 2);
        const int mid = x + aw + 8;
        const int span = cw - 2 * aw - 16;
        const Font &vf = c.text_language ? ui_font_for(c.text_language) : font;   // (a language's name in its own letters)
        vf.draw(out, mid + (span - vf.width(c.text)) / 2, vf.centred_y_on(nullptr, y, h), c.text, lit ? 0xfffff070u : kWhite);
        break;
    }
    default: break;
    }
}

bool LotUi::dialog_control_tap(float x, float y, int &line, int &dir) const
{
    if (!dialog_open() || !dialog_.list || dialog_.controls.empty())
        return false;
    int bx, by, bw, bh, button_h;
    std::vector<std::string> lines;
    std::vector<DialogButton> buttons;
    dialog_layout(screen_w_, screen_h_, bx, by, bw, bh, lines, buttons, button_h);
    for (const DialogButton &b : buttons) {
        if (y < float(b.y) || y >= float(b.y + button_h) || size_t(b.index) >= dialog_.controls.size())
            continue;
        const DialogView::LineControl &c = dialog_.controls[size_t(b.index)];
        const int right = b.x + b.w - 12, cw = control_width(c), left = right - cw;
        if (c.kind == 3) {
            const int aw = kStepperArrowW;
            if (x >= float(left - 6) && x < float(left + aw + 6)) {
                line = b.index, dir = -1;
                return true;
            }
            if (x >= float(right - aw - 6) && x < float(right + 6)) {
                line = b.index, dir = 1;
                return true;
            }
        } else if (c.kind == 2 && x >= float(left - 6) && x < float(right + 6)) {
            const int at = left + 3 + (kSliderW - 8) * std::clamp(c.value, 0, std::max(1, c.max)) / std::max(1, c.max);
            line = b.index, dir = x < float(at + 4) ? -1 : 1;
            return true;
        }
        return false;
    }
    return false;
}

bool LotUi::dialog_scroll_tap(float x, float y)
{
    touch();
    if (!dialog_open() || !dialog_.list)
        return false;
    int bx, by, bw, bh, button_h;
    std::vector<std::string> lines;
    std::vector<DialogButton> buttons;
    dialog_layout(screen_w_, screen_h_, bx, by, bw, bh, lines, buttons, button_h);
    const int n = int(dialog_.buttons.size()), rows = int(buttons.size());
    if (buttons.empty() || rows >= n)
        return false;
    const int tx = bx + bw - 16 - kListBarW, ty = buttons.front().y, th = buttons.back().y + button_h - ty;
    if (x < float(tx - 6) || x >= float(tx + kListBarW + 6) || y < float(ty) || y >= float(ty + th))
        return false;
    const int arrow = kListBarW;
    int scroll = dialog_.scroll;
    if (y < float(ty + arrow))
        scroll--;                                   // the top arrow: a row up
    else if (y >= float(ty + th - arrow))
        scroll++;                                   // the bottom arrow: a row down
    else {                                          // the track: to where the thumb would be
        const int track_y = ty + arrow, track_h = std::max(8, th - 2 * arrow);
        scroll = int((y - float(track_y)) / float(track_h) * float(n - rows + 1));
    }
    scroll = std::clamp(scroll, 0, n - rows);
    dialog_.scroll = scroll;
    dialog_.pointed = std::clamp(dialog_.pointed, scroll, scroll + rows - 1);   // (the layout keeps the pointed one in view)
    return true;
}

// The pad's or mouse's cursor, last of all the overlay (LotUi::draw's parts, the queue, the mode
// buttons, the catalogue were drawn over it: the user's 2026-11-04 report; the original's is a
// Windows cursor, always on top): the game's picture for what it is on (else a small cross), and
// the name of what it is on. None while a menu is up, nor with touch.
void LotUi::draw_cursor(DrawList &out, float cx, float cy, Input input) const
{
    // Not over a list chosen from with the buttons (the options menu, the phone book): the pointer has
    // nothing to point at there and was drawn on top of it (the user, 2026-11-06).
    // The Wii U's remote is the mouse there, with no system pointer drawn for it: its pointer stays over them
    // (it vanished in the menus, a tester's report, 2026-12-20).
#if defined(__WIIU__)
    const bool pointed = input == Input::Mouse;
#else
    const bool pointed = false;
#endif
    if (input == Input::Touch || (!pointed && (!menu_.empty() || dialog_is_list())))
        return;
    const Font &font = ui_font();
    if (cursor_image) {
        out.sprite(*cursor_image, int(cx) - cursor_hot_x, int(cy) - cursor_hot_y);
    } else {
        out.rect(int(cx) - 9, int(cy) - 1, 19, 3, 0xc0000000u);
        out.rect(int(cx) - 1, int(cy) - 9, 3, 19, 0xc0000000u);
        out.rect(int(cx) - 8, int(cy), 17, 1, kWhite);
        out.rect(int(cx), int(cy) - 8, 1, 17, kWhite);
    }
    if (!hover_name_.empty() && show_hover_name)
        font.draw(out, int(cx) + 14, int(cy) + 10, hover_name_, kWhite);
}

void LotUi::draw(DrawList &out, int w, int h, float cx, float cy, const std::string &status, Input input)
{
    screen_w_ = w;
    screen_h_ = h;
    pointer_x_ = cx;
    pointer_y_ = cy;
    pointer_input_ = input;
    const Font &font = ui_font();
    const int line = font.line_height();

    // The status line.
    out.rect(0, 0, w, line + 8, kPanel);
    status_h_ = line + 8;
    money_x0_ = money_x1_ = -1;
    {   // its colour tags (colour_tag) change the colour of what follows
        int x = 8;
        uint32_t colour = kWhite;
        size_t i = 0;
        while (i < status.size()) {
            if (status[i] == '\x1d' || status[i] == '\x1e') {   // the money's start and end (money_at)
                (status[i] == '\x1d' ? money_x0_ : money_x1_) = x;
                i++;
                continue;
            }
            if (status[i] == '\x1b' && i + 8 < status.size()) {
                colour = uint32_t(std::stoul(status.substr(i + 1, 8), nullptr, 16));
                i += 9;
                continue;
            }
            if (status[i] == '\x1c' && i + 1 < status.size()) {   // a picture, centred on the line
                const size_t k = size_t(status[i + 1] - '0');
                if (k < status_images.size() && status_images[k].first) {
                    const Image &img = *status_images[k].first;
                    // Its visible rows centred in the bar, as the words' capitals are (centred_y): the
                    // speed button's picture has clear rows, and centring its frame put it low against
                    // the clock (the user, 2026-10-28); a clear space either side of it.
                    int top = 0, bottom = img.height - 1;
                    while (top < bottom && [&] {
                        for (int px = 0; px < img.width; px++)
                            if (img.rgba[size_t(top) * size_t(img.width) + size_t(px)] >> 24)
                                return false;
                        return true;
                    }())
                        top++;
                    while (bottom > top && [&] {
                        for (int px = 0; px < img.width; px++)
                            if (img.rgba[size_t(bottom) * size_t(img.width) + size_t(px)] >> 24)
                                return false;
                        return true;
                    }())
                        bottom--;
                    constexpr int kSpace = 7;
                    DrawCmd &c = out.sprite(img, x + kSpace, (line + 8 - (bottom - top + 1)) / 2 - top);
                    c.color = status_images[k].second;
                    x += img.width + 2 * kSpace;
                }
                i += 2;
                continue;
            }
            size_t next = status.find_first_of("\x1b\x1c\x1d\x1e", i);
            const std::string part = status.substr(i, next == std::string::npos ? std::string::npos : next - i);
            (void)next;
            font.draw(out, x, font.centred_y(0, line + 8), part, colour);
            x += font.width(part);
            i = next == std::string::npos ? status.size() : next;
        }
    }

    if (!menu_.empty() && menu_is_list()) {
        Level &level = menu_.back();
        const int n = int(level.items.size());
        int bx, by, bw, row, rows;
        list_box(level, bx, by, bw, row, rows);
        // Keep the pointed row in view.
        if (level.pointed >= 0) {
            level.scroll = std::min(level.scroll, level.pointed);
            level.scroll = std::max(level.scroll, level.pointed - rows + 1);
        }
        level.scroll = std::clamp(level.scroll, 0, std::max(0, n - rows));
        const int shown = std::min(rows, n - level.scroll);
        out.sprite(rounded_box(bw, row + 4 + shown * row + 4, kPanel, kPanel), bx, by - row - 4);
        font.draw(out, bx + 12, by - row, level.title, kDim);
        for (int r = 0; r < rows && level.scroll + r < n; r++) {
            const int i = level.scroll + r;
            const Item &item = level.items[size_t(i)];
            if (i == level.pointed)
                out.sprite(rounded_box(bw - 8, row, kPointed, kPointed), bx + 4, by + r * row);
            font.draw(out, bx + 12, by + r * row + 4, item.label, kWhite);
            if (item.submenu)
                font.draw(out, bx + bw - 20, by + r * row + 4, ">", kDim);
        }
        if (level.scroll > 0)
            font.draw(out, bx + bw / 2 - 4, by - row - 2 - line, "^", kWhite);
        if (level.scroll + rows < n)
            font.draw(out, bx + bw / 2 - 4, by + rows * row + 2, "v", kWhite);
    } else if (!menu_.empty()) {
        const Level &level = menu_.back();
        const int n = int(level.items.size());
        // The choices round the middle, where the viewer draws the Sim's head (as
        // the game does); the object's name above the top choice.
        float cx0, cy0;
        ring_middle(cx0, cy0);
        // As the game: a soft dark circle behind the head, the choices as rounded blue
        // buttons with white lettering and a dark shadow (the pointed one's lettering cyan).
        // Measured against the Legacy Collection (the same spot with and without the menu): 46% of
        // the way to a dark grey (27, 27, 27), even out to about two thirds of its radius, then
        // fading out: greyer than plain darkening.
        const Image &shadow = soft_disc(92, 118, 0x1b1b1bu);   // the original's 92 px (at 1x, as the Vita's)
        out.sprite(shadow, int(cx0) - shadow.width / 2, int(cy0) - shadow.height / 2);
        float mx, my;   // the top choice (the highest stacked one): the object's name goes above it
        const int above = ring_stacked(n, true);
        ring_position(above > 0 ? ring_directions(n) + 2 * (above - 1) : 0, n, mx, my);
        auto outlined = [&](int x, int y, const std::string &text, uint32_t colour) {
            // As the game: white lettering with a dark shadow down and to the right.
            font.draw(out, x + 2, y + 2, text, 0xe0000000u, false);
            font.draw(out, x + 1, y + 1, text, 0xff000000u, false);
            font.draw(out, x, y, text, colour, false);
        };
        if (menu_.size() > 1)   // the original names nothing at the top level (checked: the bookcase's)
            outlined(text_x(level.title, mx), int(my) - line - 12, level.title, kDim);
        for (int i = 0; i < n; i++) {
            const Item &item = level.items[size_t(i)];
            const std::string label = item.label;   // "..." already says there is more (the game adds no arrow)
            float ix, iy;
            ring_position(i, n, ix, iy);
            const int iw = font.width(label) + 16, ih = line + 4;   // the game's tight padding
            const bool lit = i == level.pointed;
            // The game's navy, (0, 42, 140), flat; the pointed one a shade lighter with a thin white edge.
            // The pointed one as the game: the same navy button, its lettering cyan.
            const Image &box = rounded_box(iw, ih, 0xff8c2a00u, 0xff6e2000u);
            out.sprite(box, int(ix) - iw / 2, int(iy) - ih / 2);
            outlined(text_x(label, ix), int(iy) - line / 2, label, lit ? 0xffffff00u : kWhite);
        }
    }
    (void)cx;
    (void)cy;

    if (menu_.empty()) {
        const size_t panel_from = out.cmds.size();
        draw_sim_panel(out, w, h);
        scale_panel_draws(out, panel_from, panel_draws_end_);   // (the panel at its size; the queue after it as it is)
    }
    // The action under the cursor (a mouse or the pad's) named, under its picture: the pictures
    // alone didn't say what each was (the user, 2026-11-03).
    if (menu_.empty() && !dialog_open() && sim_.shown && !queue_words && input != Input::Touch) {
        const int qy = line + 14;
        int qx = 8;
        for (size_t i = 0; i < sim_.queue.size() && i < 6; i++) {
            const bool icon = i < sim_.queue_icons.size() && !sim_.queue_icons[i].empty();
            const int bw = icon ? kQueueIcon + 6 : font.width(sim_.queue[i]) + 16, bh = icon ? kQueueIcon + 6 : line + 8;
            if (icon && cx >= qx && cx < qx + bw && cy >= qy && cy < qy + bh) {
                const std::string &label = sim_.queue[i];
                const int tw = font.width(label) + 16, th = line + 8;
                const int tx = std::clamp(qx + bw / 2 - tw / 2, 4, std::max(4, w - tw - 4)), ty = qy + bh + 4;
                out.sprite(rounded_box(tw, th, kPanel, kPanel), tx, ty);
                font.draw(out, tx + 8, ty + 4, label, kWhite);
                break;
            }
            qx += icon ? kQueueIcon + 12 : bw + 6;
        }
    }
    if (dialog_open())
        draw_dialog(out, w, h);

    // A message, then the hints for the input in use.
    const int hint_y = h - line - 6;
    if (message_left_ > 0) {
        const int mw = font.width(message_);
        const int mx = w / 2;   // centred on the screen in every mode (buy mode's kept clear of the catalogue: the user wants it centred as in live mode, 2026-11-02)
        // At the top, just under the status line (asked for 2026-10-27: it was over the hints).
        const int my = line + 8 + 6;
        out.sprite(rounded_box(mw + 20, line + 10, kPanel, kPanel), mx - mw / 2 - 10, my);
        font.draw(out, mx - mw / 2, my + 5, message_, kWhite);
    }
    std::string hints;
    const bool list = menu_is_list();
#if TS_CONSOLE
    // The console's pointer is the Wii Remote: its buttons, not a PC's keys and wheel.
    const bool remote = input == Input::Mouse;
#else
    const bool remote = false;
#endif
    if (remote)
        hints = menu_.empty() ? "{cross} interact  {circle} held: move  {select} next Sim  {start} options  1 2 rotate  {leftright} zoom  {updown} floor"
                              : "{updown} choose   {cross} select   {circle} back";
    else if (input == Input::Pad)
        hints = menu_.empty() ? "{cross} interact  {square} cancel  {circle} speed  {select} next Sim  {start} options  "
                                "{l}{r} rotate  {leftright} zoom  {updown} floor  {triangle} buy"
                : list        ? "{updown} choose   {cross} select   {circle} back"
                              : "{lstick} {dpad} choose   {cross} select   {circle} back";
    else if (input == Input::Touch)
        hints = menu_.empty() ? "Tap: interact   Drag: move   Pinch: zoom   Twist: rotate   Buy: shop"
                              : "Tap a choice   Tap elsewhere: close";
    else
        hints = menu_.empty() ? "Click: interact   Backspace: cancel   Tab: next Sim   P/1/2/3: speed   Right-drag: move   Wheel: zoom   Q/E: rotate   T: walls   B: buy   [ ]: lot"
                              : "Click: select   Wheel or arrows: scroll   Right click / Esc: back";
    if (!hints_override.empty())
        hints = hints_override;
    if (dialog_open())
        hints = dialog_.list ? (input == Input::Pad || remote ? "{updown} choose   {cross} select   {circle} cancel"
                                : input == Input::Touch ? "Tap a name" : "Click a name   Up/Down + Enter   Esc: cancel")
              : input == Input::Pad || remote ? "{leftright} choose   {cross} answer"
              : input == Input::Touch   ? "Tap an answer"
                                        : "Click an answer   Left/Right + Enter: answer";
    if (show_hints) {
        out.rect(0, h - line - 8, w, line + 8, kPanel);
        draw_rich(out, 8, hint_y, fit_rich(tr(hints), w - 16), kDim);   // {cross} and the like as button pictures
    }
}

} // namespace ts
