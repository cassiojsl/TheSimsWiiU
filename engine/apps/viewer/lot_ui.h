// The viewer's on-screen interface, in the style of the console Sims games:
// a cursor that snaps to the object under it, a pie menu with the object's
// interactions (a ring, or a scrolling list when there are many, as for a
// Sim's socials), a status line, button hints and short messages.
#pragma once

#include <cstdint>
#include <cstdlib>
#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <tuple>
#include <string>
#include <vector>

#include "files/content.h"
#include "render/draw_list.h"
#include "ui/lang.h"
#include "world/interactions.h"

namespace ts {

// A colour change inside the status line's text: what follows is drawn in `abgr`.
inline std::string colour_tag(uint32_t abgr)
{
    static const char *hex = "0123456789abcdef";
    std::string s(1, '\x1b');
    for (int i = 7; i >= 0; i--)
        s += hex[(abgr >> (4 * i)) & 15];
    return s;
}
// A picture inside the status line's text: LotUi::status_images[index], tinted.
inline std::string image_tag(int index)
{
    return std::string(1, '\x1c') + char('0' + index);
}
// The text without its colour tags (the window's title).
inline std::string strip_colour_tags(const std::string &text)
{
    std::string out;
    for (size_t i = 0; i < text.size(); i++) {
        if (text[i] == '\x1b') {
            i += 8;
            continue;
        }
        if (text[i] == '\x1c') {
            i += 1;
            continue;
        }
        out += text[i];
    }
    return out;
}

// The game's dialog box (the navy bevelled panel its message boxes sit in), at (bx, by), bw x bh.
void draw_dialog_box(DrawList &out, int bx, int by, int bw, int bh);

class LotUi {
public:
    // How the player is driving it, for the hints shown.
    enum class Input { Mouse, Pad, Touch };

    explicit LotUi(Content &content) : content_(content) {}

    // Where menus come from and where choices go, once the game's code runs:
    // `build` fills the hovered object's menu (false: nothing to show),
    // `chosen` gets the item picked. Without it the menu is the object's table, unchecked.
    struct MenuSource {
        std::function<bool(uint16_t id, ObjectMenu &menu)> build;
        std::function<void(uint16_t id, const Interaction &chosen)> chosen;
    };
    void set_menu_source(MenuSource source) { source_ = std::move(source); touch(); }

    // The object under the cursor (instance id and GUID; 0 when none).
    void set_hover(uint16_t id, uint32_t guid);
    uint16_t hover_id() const { return hover_id_; }
    // The family's money on the status line (marked \x1d ... \x1e there; its place found as it's drawn):
    // a click or a tap on it opens the Budget window, as the original's funds button.
    bool money_at(float x, float y) const
    {
        return money_x1_ > money_x0_ && y >= 0 && y < float(status_h_) && x >= float(money_x0_ - 6) && x < float(money_x1_ + 6);
    }
    // Whether the hovered object has anything to do now (its menu, built once per object pointed
    // at): the game's cursor greys out on one that hasn't.
    // Whether the pointed object has anything to do (the cursor): worked out by
    // refresh_hover_actions(), which runs the game's own checks, so only while the game's
    // thread is idle (the viewer's snapshot phase); hover_has_actions() just answers.
    void refresh_hover_actions();
    bool hover_has_actions() const { return hover_guid_ && actions_for_ == hover_id_ && actions_; }
    // The hovered object offers only the ground's own choice (a rug's Go Here): as the floor to the pointer.
    bool hover_is_ground() const { return hover_guid_ && actions_for_ == hover_id_ && ground_only_; }
    // True while refresh_hover_actions asks the menu source: a check, not a click, so the
    // source says nothing ("nothing Bella can do" came up just from pointing at a window).
    bool probing() const { return probing_; }

    bool menu_open() const { return !menu_.empty(); }
    bool hovering() const { return hover_guid_ != 0; }   // the cursor is on an object or a Sim
    // The game's cursor picture to draw at the cursor (its hot spot there); null: a small cross.
    const Image *cursor_image = nullptr;
    int cursor_hot_x = 0, cursor_hot_y = 0;
    int menu_depth() const { return int(menu_.size()); }   // levels open (submenus count)
    int menu_pointed() const { return menu_.empty() ? -1 : menu_.back().pointed; }
    // Opens the hovered object's menu around (x, y). False if nothing is hovered.
    bool open_menu(float x, float y);
    // A ring menu: points at the item in direction (dx, dy) (a stick); small
    // vectors leave it be. A list ignores this; use step().
    void aim(float dx, float dy);
    // A ring menu from the D-pad (dx, dy each -1, 0, 1; a diagonal from two held):
    // the item nearest that direction; pointing the same way again moves on to the
    // next item near it, so every item can be reached.
    void aim_pad(int dx, int dy);
    // A ring menu's middle (where the Sim's head goes) and its radius; false if
    // no ring is open.
    bool ring_centre(float &x, float &y, float &radius) const;
    // The pointed item's direction from a ring's middle (radians, 0 = right,
    // clockwise: screen y is down); false if none is pointed at.
    bool ring_pointed_angle(float &angle) const;
    // Moves the pointer through the items (a list: down is +1).
    void step(int delta);
    // Points at whatever item is at screen (x, y); false if none.
    bool aim_at(float x, float y);
    // Whether the open menu is a list (step through it) rather than a ring (aim at it).
    bool menu_is_list() const;
    // Confirms the item pointed at: opens a submenu, or reports the choice.
    void choose();
    // Back one menu level, or closes the menu.
    void back();
    void close_menu();

    // (`as_is`: not put into the language shown, ui/lang.h: words already in the one they're for)
    void message(const std::string &text, float seconds = 3, bool as_is = false);
    const std::string &status_message() const { return message_; }   // the one shown (debug shots)
    // Hints shown instead of the usual ones (buy mode); empty for the usual.
    std::string hints_override;
    // Whether to show the name of what the cursor is on beside it.
    bool show_hover_name = true;
    // How far above its usual place messages go (buy mode's buttons are there).
    int message_lift = 0;
    int message_right = 0;   // and how much of the screen's right side to keep clear (buy mode's catalogue)

    // The Sim being played, shown in a panel: needs and what they are doing.
    struct SimPanel {
        bool shown = false;
        std::string name;
        int needs[8] = {};                  // -100..100, in kNeedNames order
        int trends[8] = {};                 // -4..4: arrows, falling (red, left) or rising (green, right)
        std::vector<std::string> queue;     // [0] is what they are doing now
        // Each queued action's picture (its object, or the other Sim's face), centred on
        // (0, 0) to fit kQueueIcon; empty: the name is shown instead.
        std::vector<std::vector<DrawCmd>> queue_icons;
        std::vector<bool> queue_cancelled;   // cancelled, finishing: the game's red cross over it
        bool doing = false;                 // whether queue[0] has started
        // The other tabs (the game's control panel): personality and skills 0..10.
        float personality[5] = {};          // kTraitNames order
        std::string zodiac;                 // the sign the personality makes (the game's panel names it)
        int zodiac_index = -1;              // 0 Aries .. 11 Pisces (UIText 164/165), -1 none
        float skills[6] = {};               // kSkillNames order
        // A pet selected (Unleashed; the original's captures, 2026-11-20): 'd' or 'c', 0 a
        // person. Its Personality tab names the five traits as a pet's (Live.iff STR# 170: Quiet, Friendly,
        // Playful, Smart, Loyal: the same person data, the same order), no sign; its Job tab is "Pet Skills"
        // (STR# 171: a dog's House Breaking, Tricks, Obedience; a cat's Hunting, Tricks, Obedience); Interests
        // and Inventory are greyed and can't be opened.
        char pet = 0;
        std::string pet_traits[5];
        std::string pet_skills_title;
        std::string pet_skill_names[3];
        float pet_skills[3] = {};
        std::string job;                    // the job title, empty without one
        std::string career;                 // the career's name
        int career_id = 0;                  // person data 56 (-1 school): the career icon's row
        int salary = 0, performance = 0;    // performance -100..100
        int job_level = 0, job_levels = 0;  // 1-based level of how many
        int work_start = 0, work_end = 0;   // the hours (0-23)
        int job_at = 0;                     // the level's place in the career, from 0 (its words in work.iff)
        int next_need[7] = {};              // the next level's needs: friends, then skills (kSkillNames order) 0-10; all 0 at the top
        // Superstar's fame, shown on the job tab instead of a job (as the exe's: fame above 0
        // and no career of work.iff's): the level in half stars 0-10 (person data 81), its name
        // (fame.iff STR# 1), the skills the next level asks (STR# 6, underlined), the friends' star power.
        bool fame = false;
        int fame_level = 0;
        std::string fame_title, fame_heading;
        std::string inventory_heading;   // the inventory tab's heading, the game's own word (Live.iff STR# 141)
        std::string interests_heading, relationships_heading;   // those tabs' (Live.iff STR# 140 and 132, the first entry)
        int fame_need[6] = {};              // the skill points fame's next level asks (0: none, or had)
        float friends_star_power = 0;
        // The friends' star power the next level asks (fame.iff STR# 4 at the Sim's level; 0 none) and the
        // game's words for it short (STR# 1 entry 12, "%s (Need %d)"): shown while the friends' is under it.
        int fame_power_need = 0;
        std::string fame_need_words;
        struct Relation {
            std::string name;
            int daily = 0;                  // -100..100
            // The relationship's second value: in this game a flag, 1 for in love (Global.iff's
            // "Do I Love temp 0?" tests it == 1), not a lifetime figure.
            bool love = false;
            bool deep_love = false;         // the fourth value (Hot Date): in love for life, the deep heart
            int lifetime = 0;               // -100..100, drawn under the daily one (the original's panel)
            bool family = false;            // one of the Sim's own family (the family sort)
            bool mutual_friend = false;     // friends both ways at the threshold (the friends sort, the smiley)
            bool famous = false;            // has fame (Superstar: the famous sort)
            const Image *face = nullptr;    // the game's picture, its background coloured by the relationship
            // What the list is sorted by and nothing draws (as the exe's).
            bool household = false;         // in the household playing the lot
            bool here = false;              // has a person object on the lot (at work or at school too)
            int sort_daily = 0;             // the daily figure before it is held to -100..100
            int place = 0;                  // the tie: where the Sim comes among the exe's people, as near as we keep it
        };
        std::vector<Relation> relations;    // in the order they are shown
        int funds = 0, net_worth = 0, friends = 0, family = 0;
        // The House tab, as the original's (Vm::house_stats): square feet, bedrooms, bathrooms, the lot's
        // size (0 small, 1 medium, 2 large) and the five bars 0-100 (size, furnishings, yard, upkeep, layout).
        int sqft = 0, bedrooms = 0, bathrooms = 0, lot_word = 0;
        int house_bars[5] = {};
        int mood = 0;                       // overall, -100..100 (the mood meter)
        // The family members on the lot (their faces), the selected one marked.
        struct Member {
            int16_t id = 0;
            std::string name;
            bool selected = false;
            bool away = false;   // off the lot (at work, at school): their face dimmed
            bool pet = false;    // a family's pet: shown, not played (a tap looks at it)
        };
        std::vector<Member> members;
        // The inventory tab: the Sim's tokens (Token Operations: Makin' Magic's MagiCoins, wand
        // and ingredients, Hot Date's gifts) with a picture each, as the game's panel shows them
        // under its three sort buttons.
        struct Item {
            uint8_t kind = 0;
            std::string name;
            int count = 0;
            const Image *picture = nullptr;   // the object's picture, fitting the 38 x 38 box
            uint32_t guid = 0;                // the token's object (its catalogue words, when asked for)
        };
        std::vector<Item> items;
        // The interests tab (Hot Date's): fifteen interests 0..1000 in the game's panel order
        // (travel, violence, politics, the 60s, weather, sports, music, outdoors, exercise, food,
        // parties, style, charisma, health, romance; a child's first four are toys, aliens, pets,
        // school), and whether the Sim is a child.
        int interests[15] = {};
        bool child = false;
    };
    static constexpr const char *kTraitNames[5] = { "Neat", "Outgoing", "Active", "Playful", "Nice" };
    static constexpr const char *kSkillNames[6] = { "Cooking", "Mechanical", "Charisma", "Body", "Logic", "Creativity" };
    // The panel's pictures, from the game (the viewer reads them): each tab button's four
    // states (normal, highlighted, pressed, disabled), and the bars' fills.
    struct PanelArt {
        const Image *job_bar = nullptr, *job_bar_off = nullptr, *job_need = nullptr;   // the job tab's skill points
        // The job tab's pictures (Res_CPanel kJobIconGeneric, kSalaryBtnBMP, kPerformanceBtnBMP,
        // kJobFriendSmileyBMP): the careers' icons a row each by career number (22 rows of 28 x 22, four
        // states across), the coins, the scales and the smiley (their first state).
        const Image *job_icons[22] = {};
        // Their second state (cyan: the button down), shown while the part's description is open.
        const Image *job_icons_on[22] = {};
        const Image *salary_icon_on = nullptr, *performance_icon_on = nullptr, *job_smiley_on = nullptr;
        const Image *house_bar = nullptr, *house_bar_off = nullptr;   // cpanel/HouseSubBars, Backgrounds/HouseSubBarsOff (40 x 16)
        const Image *salary_icon = nullptr, *performance_icon = nullptr, *job_smiley = nullptr;
        const Image *fame_stars = nullptr, *fame_stars_off = nullptr, *fame_smiley = nullptr;   // the fame panel's
        const Image *tabs[7][4] = {};       // (states: 0 normal, 1 open, 2 pressed, 3 greyed)       // Mood, Personality, Job, Relationships, House, Inventory, Interests
        const Image *green = nullptr, *red = nullptr;   // tiles, as high as a bar
        const Image *friend_icon = nullptr;              // the smiley under a friend's face
        const Image *love_icon = nullptr;                // the heart under a loved one's (CPanel/Buttons/Heart.bmp)
        const Image *deep_love_icon = nullptr;           // the deep heart: in love for life (HeartDeep.bmp)
        // The tab cluster (LiveGadget: the mood capsule and six button slots), the mood
        // meter's green and red segments, and the two buttons not done yet (disabled).
        const Image *gadget = nullptr, *mood_green = nullptr, *mood_red = nullptr;
        const Image *sorts[3][4] = {};       // the inventory's sort buttons (magic, other, gifts), four states each
        const Image *rel_sorts[4][4] = {};   // the relationships tab's (family, friends, famous, all), four states each
        const Image *page_left[4] = {}, *page_right[4] = {};   // CPanel/Buttons/ScrollLeft/Right.bmp (the catalogue's): the pager
        // The interests' icon strips (three pictures each, 75 x 25) in the panel's order, then
        // the four a child has instead (toys, aliens, pets, school), and the bars (40 x 16).
        const Image *interest_icons[19] = {};
        const Image *interest_bar = nullptr, *interest_bar_off = nullptr;
        const Image *queue_cancel = nullptr;   // Other/QueueCancel.bmp (kQueueCancelOverlay)
        const Image *queue_frame[2] = {};      // cpanel/Buttons/IconFrame.bmp (kIconFrame): queued grey, active yellow
    };
    void set_panel_art(const PanelArt &art) { panel_art_ = art; touch(); }
    enum PanelTab { kTabMood, kTabPersonality, kTabJob, kTabRelationships, kTabHouse, kTabInventory, kTabInterests, kTabs };
    int panel_tab = kTabMood;
    bool panel_collapsed = false;   // only the family's faces
    // The live panel's size (Options > Display; the user's, 2026-11-27: 1x, 1.2x, 1.5x, bigger buttons to press):
    // the panel drawn whole at this scale from its bottom left corner, each picture in it enlarged smoothly once
    // (kept), its touches taken back to its own size. The action queue along the top keeps its size.
    float panel_scale = 1.0f;
    // The panel's draws [from, to) of `out` enlarged (the viewer's faces in it too: the same).
    void scale_panel_draws(DrawList &out, size_t from, size_t to) const;
    // A screen point taken back into the panel's own (unscaled) coordinates.
    void panel_unscale(float &x, float &y) const;
    // The enlarged copies let go: the renderer told (it knows a picture by its address).
    std::function<void(const std::vector<const Image *> &gone)> forget_images;
    int relation_page = 0;          // the relationships tab's page (5 faces a page)
    int relation_sort = 3;          // its sort shown: 0 family, 1 friends, 2 famous, 3 everyone (the original's default)
    std::vector<size_t> relations_shown() const;   // sim_.relations of that sort, in order
    void draw_pager(DrawList &out, int left_x, int right_x, int y, int h, int page, int pages) const;
    // A row of pictures by the sort column (the relationships' faces, the inventory's items): the
    // sort buttons kSortX past the tab cluster, the row 8 past their right edge; paged, an arrow
    // kArrowW wide either side, as far from its picture as the pictures are from each other.
    static constexpr int kSortX = 114, kSortW = 22, kArrowW = 16;
    struct RowPlaces {
        int first = 0;                // the first picture's x
        int left_arrow = 0, right_arrow = 0;   // the arrows' x (paged)
    };
    int inventory_sort = 0;         // the inventory tab's sort shown: 0 magic (the MagiCoins, the wand), 1 other (the ingredients), 2 gifts
    int inventory_page = 0;         // and its page (5 items a page)
    bool show_hints = true;         // the controls bar along the bottom (an option)
    bool queue_words = false;       // the action queue as words (an option); else pictures, named on hover
    // Pictures the status line shows with image_tag(i) (the speed, the mood smiley), and
    // each one's tint (0xAABBGGRR, white for none).
    std::vector<std::pair<const Image *, uint32_t>> status_images;
    // What is at (x, y): a tab (0-4), kPanelFace + n (sim_.members[n]'s face), or -1.
    static constexpr int kPanelFace = 200;
    // (Their own numbers: they had 300 and 301, the page arrows' too, so the next page opened "About
    // <sign>" and the last one the friends' About box: the relationships' pages never turned, the
    // user's 2026-11-04 report.)
    static constexpr int kPanelFriends = 304;   // panel_button_at: the house tab's Friends row (the game's About box)
    static constexpr int kPanelSign = 305;      // the personality tab's sign line (the game's "About <sign>" popup)
    static constexpr int kQueueIcon = 40;   // the action queue's pictures' frames
    static constexpr int kPanelQueue = 400;  // panel_button_at: kPanelQueue + n, the queue's action n
    static constexpr int kPanelNothing = 399;   // panel_button_at: the panel's, but nothing to do (a touch near the queue)
    static constexpr int kRelationPrev = 300, kRelationNext = 301;   // the relationships tab's page arrows (the inventory's too)
    static constexpr int kRelSort = 320;        // panel_button_at: kRelSort + n, the relationships tab's sort button n
    // The job tab's parts that have a word of explanation in the original (Live.iff STR# 137,
    // "JobSubpanelPopupText"): kPanelJobInfo + 0 the job (its picture and title), 1 the pay, 2 the
    // performance, 3 the friends needed, 4-9 the six skills in the panel's order. A touch shows it
    // in a box to the right of the panel (show_panel_info), the same touch again takes it away.
    static constexpr int kPanelJobInfo = 340;
    void show_panel_info(int what, const std::string &title, const std::string &text)
    {
        if (panel_info_ == what) {   // the same again: away
            panel_info_ = -1;
        } else {
            panel_info_ = what;
            panel_info_title_ = tr(title);
            panel_info_text_ = tr(text);
        }
        touch();
    }
    int panel_info() const { return panel_tab == kTabJob && panel_info_ < kRelationInfo ? panel_info_ : -1; }
    // The relationships tab's faces: a touch on one shows who it is and the game's own words on the two
    // bars (Live.iff STR# 132, "Relationships": "Relationship" and "Your relationship with this Sim is
    // represented by daily (top bar) and lifetime (bottom bar) relationship scores...", a pair for each
    // of the row's places) in the same box as the job tab's, the face framed; the same touch again
    // takes it away ("if you select a sim in the list it shows their information and name kind of like
    // how you click on your job in the job panel", the user, 2026-11-18).
    static constexpr int kPanelRelation = 360;   // panel_button_at: kPanelRelation + n, the face in the row's place n
    static constexpr int kRelationInfo = 100;    // panel_info_: kRelationInfo + the index in sim_.relations
    int relation_at(int slot) const;             // the index in sim_.relations of the row's place, -1 none
    // A tab that can't be opened for the one selected (a pet's Interests and Inventory).
    bool tab_locked(int tab) const { return sim_.pet && (tab == kTabInterests || tab == kTabInventory); }
    void show_relation_info(int index, const std::string &name, const std::string &text)
    {
        show_panel_info(kRelationInfo + index, name, text);
        panel_info_name_ = name;
    }
    // The inventory tab's items: a touch on one shows its name and the game's words for it in the same box,
    // the item framed; again, away (the user, 2026-11-18: "the inventory item names need doing ... like how we
    // have the relationship info or job info where you click on them or touch them"; the panel showed a
    // picture and a count alone).
    static constexpr int kPanelItem = 370;   // panel_button_at: kPanelItem + n, the item in the row's place n
    static constexpr int kItemInfo = 400;    // panel_info_: kItemInfo + the item's place among those shown
    const SimPanel::Item *item_at(int slot, int *index = nullptr) const;   // the row's place's item, null none
    void show_item_info(int index, const std::string &name, const std::string &text)
    {
        show_panel_info(kItemInfo + index, name, text);
        panel_info_name_ = name;
    }
    int item_info() const;   // the item explained: its place among those shown, -1 none
    int relation_info() const
    {
        const int i = panel_tab == kTabRelationships && panel_info_ >= kRelationInfo && panel_info_ < kItemInfo
                          ? panel_info_ - kRelationInfo
                          : -1;
        return i >= 0 && size_t(i) < sim_.relations.size() && sim_.relations[size_t(i)].name == panel_info_name_ ? i : -1;
    }
    static constexpr int kPanelSort = 310;      // panel_button_at: kPanelSort + n, the inventory tab's sort button n (below kPanelQueue, which takes everything above it)
    int panel_button_at(float x, float y) const;
    // Whether (x, y) is on the Sim panel at all (its buttons, faces, box or tabs).
    bool panel_contains(float x, float y) const;
    // Where the viewer draws the faces (one per sim_.members entry shown; size 0 if
    // not shown): x, y, size.
    struct FaceBox {
        int x = 0, y = 0, size = 0;
    };
    std::vector<FaceBox> face_boxes() const;
    static constexpr const char *kNeedNames[8] = { "Hunger", "Comfort", "Hygiene", "Bladder",
                                                   "Energy", "Fun", "Social", "Room" };
    // (Kept only when it differs: the viewer sets it every frame, and the version below is what the
    // interface's cache goes by.)
    void set_sim(SimPanel panel)
    {
        if (same_panel(panel, sim_))
            return;
        sim_ = std::move(panel);
        if (tab_locked(panel_tab))   // (a pet chosen with Interests or Inventory open: back to Needs, as the exe)
            panel_tab = kTabMood;
        touch();
    }
    static bool same_panel(const SimPanel &a, const SimPanel &b);
    const SimPanel &sim_panel() const { return sim_; }

    // A dialog from the game: a box with its text and buttons, over everything.
    struct DialogView {
        uint32_t id = 0;
        std::string title, message;
        std::vector<std::string> buttons;
        // A table in place of the words (the Budget window, as the exe's budget dialog): each row a label
        // indented `indent` steps, and two figures right-aligned in their columns (red: negative); a
        // `centred` row is its label alone across the box.
        struct TableRow {
            std::string label, a, b;
            int indent = 0;
            bool centred = false, red_a = false, red_b = false;
        };
        std::vector<TableRow> table;
        int pointed = 0;
        bool list = false;   // a column of choices (the phone book), scrolling, rather than a row of buttons
        int scroll = 0;
        // Its picture (a face, or an object), as draw commands centred on (0, 0); empty for none.
        std::vector<DrawCmd> icon;
        // The picture's frame, w x h; 0: the usual square (the game's own dialog pictures, 133 x
        // 103, are drawn in one their shape).
        int icon_w = 0, icon_h = 0;
        // The game's own picture: drawn as it is, no frame (it has its own background, the job
        // pictures their own frame, as the original shows them).
        bool icon_plain = false;
        // A Sim's face, as the original shows it (the exe's box set-up: the head's thumbnail, 0x2d by
        // 0x2d; captured 2026-11-29, Lana's welcome): a 45 x 45 thumbnail with a thin pale edge and a blue glow
        // behind it. An object's picture is drawn bare at its own size there (a 120 x 120 place): icon_plain.
        // Ours drew both in one 56-pixel frame: TS_DIALOG_ICON_OLD=1.
        bool icon_face = false;
        // The game's plain alert (its cheat boxes: "Cheat Error / No selected person!", the original's capture
        // of 2026-11-20): a box no wider than its words, the title at
        // its top left.
        bool alert = false;
        // A list's lines' own pictures (the walls' and roof's buttons), left of the words; null none.
        std::vector<const Image *> button_icons;
        // A text entry (a name asked for: the baby's): the words typed so far, shown in a field.
        bool text_entry = false;
        std::string entry;
        // A second field under it, several lines high (saving a lot with no family: its name, then
        // its description, as the original's Save box); which of the two takes the typing.
        bool second_entry = false;
        std::string entry2;
        int entry_focus = 0;
        // A picker (an outfit, a pet): the picture is the choice shown, buttons 0 and 1 step
        // through the choices (the dialog stays), 2 takes it, 3 cancels.
        bool picker = false;
        // The phone book as the original's (the user's screenshot, 2026-11-10): the families in a list
        // on the left, the picked family's Sims on the right, "Call <name>." over them by the caller's
        // face, Call and Cancel under them. `buttons` holds every name as the list would (the answer
        // is a name's index there); each family lists its names' indices. Cancel answers cancel_index.
        // Makin' Magic's spellbook and cookbook (the game's dialog types 12 and 15; in the exe
        // a window 600 x 382 on cpanel/Backgrounds/magicbookbkg.bmp): the book's title over a list of four
        // entries a page, each a row (Nbhd/SpellPickItemBkg.bmp) of its three ingredients' pictures; on the
        // right the picked entry's title, its words and the picture of what makes it; "back", "Page n of m",
        // "next" under the list, OK at the right. Up and down pick an entry, left and right turn the page;
        // any answer closes it.
        bool book = false;
        struct BookRow {
            std::string title, words;
            const Image *ingredient[3] = {};
            std::string ingredient_name[3];
            const Image *picture = nullptr;
        };
        std::vector<BookRow> book_rows;
        std::string book_back, book_next, book_page;
        int book_row = 0;
        bool phone = false;
        std::string phone_empty;   // the phone book with nobody in it: the line by the caller's face ("Bob doesn't know anyone.")
        struct PhoneFamily {
            std::string name;
            bool townies = false;               // the Sims of no family (no surname added to "Call ...")
            std::vector<int> choices;           // indices into `buttons`
            std::vector<std::string> shown;     // each one's name as listed (the first name)
            std::vector<const Image *> faces;   // each one's face, for the header when picked
            std::vector<uint32_t> guids;        // whose (a face still being drawn is looked for again)
        };
        std::vector<PhoneFamily> families;
        int family = 0, member = 0, column = 0;   // the picks, and the column the D-pad moves in
        int cancel_index = -1;
        const Image *face = nullptr;            // the caller's (shown when the picked Sim has none)
        // A list's lines' controls, as the original's options (the user's screenshots, 2026-11-10): the
        // line's words on the left, on the right a tick box (value 0/1), a slider (value 0..max) or a
        // stepper (`text` between left and right arrows); kind 0 none.
        struct LineControl {
            int kind = 0;   // 0 none, 1 tick box, 2 slider, 3 stepper
            int value = 0, max = 1;
            std::string text;
            uint8_t text_language = 0;   // a stepper's value in that language's letters and font (a language's name)
        };
        std::vector<LineControl> controls;
        // Buttons that can't be chosen now (by index; none where it's shorter): greyed, the pad's steps pass
        // over them, a press or a touch on one does nothing (the options' Save on a community lot).
        std::vector<uint8_t> disabled;
        // A small line at the box's bottom right (the options: the build's number).
        std::string footer;
        bool footer_as_is = false;   // already in the language it's for (show_dialog leaves it)
        bool footer_centred = false;   // centred under the rows instead (a notice: the language's restart)
    };
    // The dialogs' button picture (the game's WinBtn) stretched to w x h, state 0-3
    // (normal, pointed, pressed, disabled); set by the viewer.
    std::function<const Image *(int state, int w, int h)> dialog_button_art;
    // The dialogs' frame (the game's GenDlg, 30 x 30: corners and edges of a raised
    // bevel, its black middle clear), drawn round the box as nine pieces; null for none.
    const Image *dialog_frame = nullptr;
    // (the engine's own words in the shown language: ui/lang.h; the game's come so already)
    void show_dialog(DialogView d);
    void close_dialog() { dialog_ = DialogView(); touch(); }
    bool dialog_open() const { return dialog_.id != 0; }
    DialogView &dialog_view() { return dialog_; }   // (the phone book's faces filled in as they're drawn)
    bool dialog_is_list() const { return dialog_open() && dialog_.list; }
    uint32_t dialog_id() const { return dialog_.id; }
    bool dialog_text_entry() const { return dialog_.text_entry; }
    std::string &dialog_entry() { return dialog_.second_entry && dialog_.entry_focus == 1 ? dialog_.entry2 : dialog_.entry; }
    std::string &dialog_entry_first() { return dialog_.entry; }
    std::string &dialog_entry_second() { return dialog_.entry2; }
    bool dialog_two_entries() const { return dialog_open() && dialog_.second_entry; }
    void dialog_focus_entry(int which) { dialog_.entry_focus = which ? 1 : 0; touch(); }
    int dialog_entry_focus() const { return dialog_.entry_focus; }
    // The field at screen (x, y): 0 the first, 1 the second, -1 neither (as last drawn).
    int dialog_entry_at(float x, float y) const;
    void dialog_step(int delta);
    // A box of two buttons one of which is Yes (in the language shown): that button's place, else -1.
    int dialog_yes() const
    {
        if (!dialog_open() || dialog_.list || dialog_.buttons.size() != 2)
            return -1;
        for (int i = 0; i < 2; i++)
            if (dialog_.buttons[size_t(i)] == tr("Yes") || dialog_.buttons[size_t(i)] == "Yes")
                return i;
        return -1;
    }
    bool dialog_disabled(int button) const
    {
        return button >= 0 && size_t(button) < dialog_.disabled.size() && dialog_.disabled[size_t(button)] != 0;
    }
    int dialog_choice() const
    {
        if (dialog_.book)   // (the book: OK is all there is)
            return 0;
        if (dialog_.phone && size_t(dialog_.family) < dialog_.families.size()) {
            const auto &f = dialog_.families[size_t(dialog_.family)];
            return size_t(dialog_.member) < f.choices.size() ? f.choices[size_t(dialog_.member)] : -1;
        }
        return dialog_.pointed;
    }
    // The phone book's: left and right between the families and the Sims; a tap on a family or a
    // Sim picks it (true), else false.
    // (And the book: left and right turn its pages, a tap picks an entry or turns a page.)
    bool dialog_is_phone() const { return dialog_open() && (dialog_.phone || dialog_.book); }
    // The book's art (magicbookbkg.bmp, 620 x 400; SpellPickItemBkg.bmp, 240 x 204: a row's three states).
    const Image *book_bg = nullptr, *book_rows_art = nullptr, *book_tile_art = nullptr;   // (the tile: the catalogue's four, the first used)
    void book_layout(int &x0, int &y0) const;
    void draw_book(DrawList &out) const;
    void dialog_column(int dir);
    bool dialog_phone_tap(float x, float y);
    // The phone book's art (UIGraphics cpanel/Backgrounds/phonebookbkg.bmp, 620 x 356, and phoneicon.bmp).
    const Image *phone_book_bg = nullptr, *phone_icon = nullptr;
    // The options' controls' art (cpanel/Buttons/optcheckbox.bmp: six states, off and on, lit, dimmed;
    // optslideroff/on.bmp: the track, made kSliderW wide, and its thumb; ScrollLeft/Right.bmp: the arrows).
    const Image *opt_tick[6] = {}, *opt_track[2] = {}, *opt_thumb[2] = {}, *opt_left[4] = {}, *opt_right[4] = {};
    static constexpr int kSliderW = 140, kStepperArrowW = 10;
    // A tap on a line's control: its line and the way (-1 left, +1 right; a slider by the side of its
    // thumb), true; else false.
    bool dialog_control_tap(float x, float y, int &line, int &dir) const;
    void dialog_point(int line) { dialog_.pointed = line; touch(); }
    // The button at screen (x, y), or -1.
    int dialog_button_at(float x, float y) const;
    // A tap on a long list's scroll bar (its arrows, its track): scrolled, true; false elsewhere.
    bool dialog_scroll_tap(float x, float y);
    static constexpr int kListBarW = 22;
    void update(float dt);

    // Draws the interface for a screen of w x h: the cursor at (cx, cy), the
    // hovered object's name, the menu, the status line and hints.
    void draw(DrawList &out, int w, int h, float cx, float cy, const std::string &status, Input input);
    // Counts every change to what draw() shows of this object's own state (its menus, dialog, hover,
    // message, panel): the viewer keeps draw()'s list while this and draw()'s arguments (and the public
    // fields above) are the same, nine frames in ten (measured 2026-11-07: ~2 ms a frame on the Vita).
    unsigned version() const { return version_; }
    // The cursor and the name under it: drawn last, over everything else on the overlay.
    void draw_cursor(DrawList &out, float cx, float cy, Input input) const;

private:
    struct Item {
        std::string label;
        std::string full;   // the whole interaction name
        bool submenu = false;
    };
    struct Level {
        std::string title;
        std::vector<Item> items;
        int pointed = -1;
        int scroll = 0;   // a list: the first row shown
    };
    void build_level(const std::string &prefix, const std::string &title);
    // The ring's middle (where the head goes), kept so its choices stay on the screen.
    void ring_middle(float &x, float &y) const;
    // The middle of choice `index` of `count` (FreeSO UIPieMenu, as the game: 2, 4 or 8
    // directions, a fixed radius, each button's inner edge on the ring).
    void ring_position(int index, int count, float &x, float &y) const;
    // As the game's, 8 at most: the choices after the eighth stack above the top one and below the
    // bottom one in turn (FreeSO UIPieMenu). Ours spread more than 8 evenly round the ring, and with
    // John's eleven on Linda "Talk..." sat over "Invite Downtown" (2026-11-07). TS_RING_EVEN=1: as before.
    static bool ring_even() { static const bool even = std::getenv("TS_RING_EVEN") != nullptr; return even; }
    static int ring_directions(int count) { return count > 8 && ring_even() ? count : count > 4 ? 8 : count > 2 ? 4 : 2; }
    // A choice's direction from the middle (radians, 0 right, clockwise as the screen's y): a stacked
    // one's straight up or down.
    static float ring_angle(int index, int count)
    {
        const int dirs = ring_directions(count);
        if (index >= dirs)
            return (index - dirs) % 2 == 0 ? -kRingPi / 2 : kRingPi / 2;
        return -kRingPi / 2 + 2 * kRingPi * float(index) / float(dirs);
    }
    static constexpr float kRingPi = 3.14159265358979f;
    // The rows stacked above the top choice and below the bottom one.
    static int ring_stacked(int count, bool above)
    {
        const int extra = std::max(0, count - ring_directions(count));
        return above ? (extra + 1) / 2 : extra / 2;
    }
    // A list's box: top-left, row height and how many rows fit.
    void list_box(const Level &level, int &x, int &y, int &w, int &row, int &rows) const;

    Content &content_;
    MenuSource source_;
    unsigned version_ = 1;
    void touch() { version_++; }
    uint16_t menu_id_ = 0;   // the object the open menu is for
    uint16_t hover_id_ = 0;
    uint16_t actions_for_ = 0;
    int actions_age_ = 0;   // frames since worked out: again every second or so (what's free changes)
    bool actions_ = true;
    bool ground_only_ = false;
    int panel_info_ = -1;   // the job tab's part explained beside the panel (kPanelJobInfo + this), -1 none
    std::string panel_info_title_, panel_info_text_;
    std::string panel_info_name_;   // whose relationship is explained (the box goes with another Sim's list)
    bool probing_ = false;
    uint32_t hover_guid_ = 0;
    std::string hover_name_;
    ObjectMenu object_;
    std::vector<Level> menu_;   // the open menu and its parent levels
    float menu_x_ = 0, menu_y_ = 0;
    int pad_dx_ = 0, pad_dy_ = 0;   // the D-pad's last direction in a ring (aim_pad)
    bool stick_out_ = false;        // the stick is held out in a ring (aim: a fresh push steps through a stack)
    int screen_w_ = 960, screen_h_ = 544;
    // Where the pointer is and what moves it, as draw() was last given them: for what is drawn differently
    // under the pointer (the book's rows).
    float pointer_x_ = -1, pointer_y_ = -1;
    Input pointer_input_ = Input::Pad;
    mutable int money_x0_ = -1, money_x1_ = -1, status_h_ = 0;   // (money_at)
    std::string message_;
    float message_left_ = 0;
    SimPanel sim_;
    DialogView dialog_;
    void draw_sim_panel(DrawList &out, int w, int h) const;
    mutable size_t panel_draws_end_ = 0;   // (draw_sim_panel: where the panel's draws end, the queue's begin)
    // The panel's lettering, each text's draws [from, to) of the panel's list with where it is anchored (its left,
    // middle or right, as it is aligned, and its middle row): enlarged, the panel moves it whole and keeps its size
    // (the user's, 2026-11-27: "keep the text the same size as 1x and just scale up the UI and its buttons").
    struct TextBlock {
        size_t from, to;
        int anchor_x, mid_y;
    };
    mutable std::vector<TextBlock> text_blocks_;
    mutable const DrawList *text_blocks_of_ = nullptr;
    enum TextAlign { kAlignLeft, kAlignCentre, kAlignRight };
    void note_text(const DrawList &out, size_t from, int x, int y, int w, int h, int align) const
    {
        text_blocks_.push_back({ from, out.cmds.size(), align == kAlignCentre ? x + w / 2 : align == kAlignRight ? x + w : x, y + h / 2 });
    }
    // The panel's pictures enlarged (scale_panel_draws), by the picture, its size, a sample of its pixels and the scale.
    struct ScaledKey {
        const Image *image;
        int w, h;
        uint32_t sample;
        int scale;
        bool operator<(const ScaledKey &o) const
        {
            return std::tie(image, w, h, sample, scale) < std::tie(o.image, o.w, o.h, o.sample, o.scale);
        }
    };
    mutable std::map<ScaledKey, Image> scaled_;
    const Image *scaled_copy(const Image &src, float s) const;
    PanelArt panel_art_;
    // The tab cluster's picture: how far in its art begins beside the face's frame (panel_layout), and of which picture.
    mutable int gadget_inset_ = 0;
    mutable const Image *gadget_inset_of_ = nullptr;
    struct PanelLayout {
        int x, y, w, h;            // the panel
        int face_x, face_y, face;  // the portrait (square)
        int tabs_x, tabs_y, tab;   // the tab cluster's top left (LiveGadget, 108 x 100)
        int body_x, body_y, body_w;
    };
    RowPlaces row_places(const PanelLayout &l, int pitch, int w, bool paged) const;
    PanelLayout panel_layout() const;
    // A tab's button centre in the tab cluster (LiveGadget's 108 x 100).
    static void tab_cell(int tab, int &cx, int &cy);
    // The personality tab: its trait rows' pitch, and where the sign sits (its bottom on the last bar's).
    static constexpr int kPersonalityPitch = 18;
    int personality_sign_y(int top) const;
    // The inventory tab: which of the game's three sorts a token's kind shows under (-1: none),
    // and the items of the sort shown.
    static int inventory_sort_of(int kind);
    std::vector<const SimPanel::Item *> inventory_items() const;
    // A bar `w` x `h`: `fill` of it (0..1) in the green or red tiles, the rest dark.
    void tiled_bar(DrawList &out, int x, int y, int w, int h, float fill, bool good) const;
    void draw_dialog(DrawList &out, int w, int h) const;
    // The phone book (DialogView::phone): its background's top left, the buttons' row and height.
    void phone_layout(int &x0, int &y0, int &button_y, int &button_h) const;
    void draw_phone_book(DrawList &out) const;
    // A list line's control (DialogView::LineControl): its width, and drawn with its right edge at `right`.
    int control_width(const DialogView::LineControl &c) const;
    void draw_control(DrawList &out, const DialogView::LineControl &c, int right, int y, int h, bool lit) const;
    // The dialog's box and its buttons' boxes for a screen of w x h.
    struct DialogButton {
        int x, y, w, index;
    };
    // The buttons on screen (a list shows only the rows that fit) and their height.
    mutable std::array<int, 4> field_rects_[2] = {};   // the text fields as last drawn (x, y, w, h)
    void dialog_layout(int w, int h, int &bx, int &by, int &bw, int &bh, std::vector<std::string> &lines,
                       std::vector<DialogButton> &buttons, int &button_h) const;
};

} // namespace ts
