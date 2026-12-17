// Buy and build mode's screen: the catalogue (a panel on the right: a category's sub-
// categories, then their items, each a scrolling list with a scroll bar, and the pointed
// item's description; L and R, or the title's arrows, go from category to category), a bar
// of buttons for touch and mouse, and what the player holds or points at.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "render/draw_list.h"
#include "ui/lang.h"

namespace ts {

class BuyUi {
public:
    // One line of the catalogue; `source` is the caller's index for it.
    struct Entry {
        std::string name;
        int price = 0;
        int category = 0;   // index into the categories
        int sub = -1;       // its sub-category's id (Category::subs), -1 none ("Other")
        size_t source = 0;
        bool in_row = false;   // a picture in a row above its list, not a line (build mode's roof pitches)
        std::string also;      // other words the search finds it by (its English name, shown in another language)
        bool repeat = false;   // the same thing again under another heading (the room sort: one in each of its rooms)
    };
    // A category and its sub-categories: an id (as Entry::sub) and a name each, in the order
    // shown; a category with none goes from its line straight to its items.
    struct Category {
        std::string name;
        std::vector<std::pair<int, std::string>> subs;
        std::string all = "All", other = "Other";   // the lists of every item and of those with no sub-category
    };
    // The catalogue to show (already filtered for the lot). Where the player was in it is
    // kept while the categories are the same (leaving buy mode and coming back).
    void set_catalog(std::vector<Entry> items, std::vector<Category> categories);

    bool catalog_shown = true;   // the panel (else the cursor works the lot)
    int top_margin = 0;          // room kept above the panel (the mode buttons)
    // The buttons' picture (the game's WinBtn, as the message boxes) at w x h, state 0-3.
    std::function<const Image *(int state, int w, int h)> button_art;
    // Undo and Redo's pictures (the game's cpanel Undo.bmp and Redo.bmp): which 0 undo, 1 redo;
    // state 0 normal, 1 pointed at, 2 pressed, 3 disabled. Without them, lettered buttons.
    std::function<const Image *(int which, int state)> undo_art;
    bool build = false;          // build mode (the buttons say so)
    // A row entry's picture (Entry::in_row), `pointed` when the cursor is on it; null: its name.
    std::function<const Image *(const Entry &entry, bool pointed)> row_art;

    // Where the panel is: a category's sub-categories, or a list of items. (Categories, the
    // list of them, is no longer shown: L and R go from one to the next.) Search: what a search found.
    enum class Level { Categories, Subs, Items, Search };
    Level level() const { return level_; }
    bool items_shown() const { return level_ == Level::Items || level_ == Level::Search; }
    // The search (ours, the user's ask of 2026-11-25; the original has none): a bar at the top of the
    // panel's list, always there (the user's: the bar instead of a button), that shows the text. With a
    // text, the items of the whole catalogue shown whose name, other words (Entry::also), category or
    // sub-category have every word of it (letters' case and accents apart) are listed under it, the
    // names that start with it first, and taken as any item; back() returns to where the panel was.
    void search(const std::string &text);
    bool searching() const { return level_ == Level::Search; }
    const std::string &search_text() const
    {
        static const std::string none;
        return level_ == Level::Search ? search_ : none;
    }
    // The pad's cursor is on the bar (up from the top of the list): Cross types.
    bool bar_focused() const { return catalog_shown && bar_focus_ && !(sort_focus_ && sort_shown); }
    size_t found() const { return found_.size(); }   // how many it found
    // The search made again as it stands (more of `descriptions` has come: they are searched too, last), the
    // cursor kept where it was.
    void refresh_search();
    const Entry *found_at(size_t k) const { return k < found_.size() && found_[k] < items_.size() ? &items_[found_[k]] : nullptr; }
    // While the text is being typed (a keyboard: letter by letter): a cursor after it in the bar.
    bool search_typing = false;
    // The bar (a tap: the text typed again) and the cross at its end (the search ended).
    bool search_bar_at(float x, float y) const;
    bool search_clear_at(float x, float y) const;
    // The sort button at the bar's right end (the user's, 2026-11-27: the room sort reachable by a tap; the original
    // has only F2 and its Buy button again): the game's lozenge with a funnel, pressed in while `by_room`. Shown
    // where the catalogue has the room sort (`sort_shown`: buy mode on a home lot). The pad: right from the bar.
    bool sort_shown = false, by_room = false;
    bool sort_at(float x, float y) const;
    bool sort_focused() const { return catalog_shown && bar_focus_ && sort_focus_ && sort_shown; }
    // Points at the item of the caller's index `source`, its own list shown; false if it isn't sold here.
    bool point_to_source(size_t source);
    void step(int delta);          // up and down the list shown (up from its top: the row above it, if any)
    // Left and right along the row of pictures, when the cursor is on it; false otherwise.
    bool across(int delta);
    // L and R: the next category with items, at its top (its sub-categories, or its items).
    void side(int delta);
    // Cross, a click, a tap on the pointed line: into it; true when it's an item (the caller
    // takes it).
    bool enter();
    // Circle: up a level; false at a category's top (the caller puts the catalogue away).
    bool back();
    // The pointed item (items shown), else null.
    const Entry *pointed() const;
    // The items up to `around` either side of the pointed one, nearest first.
    std::vector<const Entry *> near_pointed(int around) const;
    // Points at the first item whose name has `name` (its list shown); false if none.
    bool point_to(const std::string &name);
    // What the panel shows of the pointed item (looked up by the caller, once per item), by source.
    std::map<size_t, std::string> descriptions;
    // And what it does for the needs and skills (the game's catalogue lines: "Comfort: 9",
    // "+ Creativity"), shown above its description; empty for those that do nothing.
    std::map<size_t, std::string> ratings;
    // Room for a picture of the pointed item left of its description (the caller
    // draws it there, centred in picture_box()); 0 for none.
    int picture_w = 0;
    // The picture's box: false if the panel or its description isn't shown.
    bool picture_box(int &x, int &y, int &w, int &h) const;

    // Hit tests for screen (x, y): over the panel at all, a line (points at it, true), the
    // panel's title (going back up: true), the buttons.
    bool panel_contains(float x, float y) const;
    bool point_at(float x, float y);
    bool back_at(float x, float y) const;
    // The title's arrows: -1 the previous category, 1 the next, 0 neither.
    int side_at(float x, float y) const;
    enum class Button { None, Catalog, Rotate, Sell, Mode, Done, Fill, Undo, Redo, Eyedrop, Sort };
    // Undo and Redo, bottom right (the game's): dimmed when there's nothing to take back / put back.
    // Left of them the eyedropper (ours; the user's order: Eyedrop, Undo, Redo).
    bool can_undo = false, can_redo = false;
    bool eyedrop_on = false;   // the eyedropper waits for a tap on the lot: its button stays lit
    // Build mode with a wall, floor or wall covering tool: the button that turns on its whole-
    // room use (the room tool, the whole room's floor or walls), its word; empty: no button.
    std::string fill_label;
    // `slack`: pixels around each button that count as it (a finger's room, for touch).
    Button button_at(float x, float y, int slack = 0) const;
    // A button pressed: drawn pressed in for a moment, then as it was (feedback, not a state).
    void press(Button b)
    {
        if (b == Button::Eyedrop && eyedrop_ghosted())
            return;   // (not pressable: not pressed in either)
        flash_ = b;
        flash_frames_ = 8;
    }
    // The eyedropper can't be used with the catalogue up: its button drawn faded and a press on it does
    // nothing until the catalogue is put away (the owner, 2026-12-04). It picks from the lot, which the
    // catalogue covers.
    bool eyedrop_ghosted() const { return catalog_shown; }

    // The state of play, for drawing.
    struct View {
        int money = 0;
        std::string held;      // the name of what is in hand (or the tool), if anything
        std::string held_money;   // and its money, after it in green (its price, or what it sells for)
        std::string hovered_money;   // the same for what the cursor is on
        std::string problem;   // why it can't go where it is
        std::string hovered;   // what the cursor is on, with its sale value
        bool touch = false;
        int ms = 0;            // the clock (ms): a description too long for the panel steps through
    };
    void draw(DrawList &out, int w, int h, const View &view);

private:
    struct Layout {
        int x, y, w, h;      // the panel
        int list_y, row, rows;
        int desc_y;
        int pics_y = 0, pics_h = 0;   // the row of pictures above the list (none: 0 high)
        int bar_y = 0, bar_h = 0;     // the search's bar, under the title
    };
    // The items shown as the row of pictures (Entry::in_row), in order.
    std::vector<const Entry *> row_items() const;
    // The row's slot k: its box.
    void row_slot(const Layout &l, int k, int n, int &x, int &w) const;
    bool row_focus_ = false;   // the cursor is on the row, at row_at_
    bool bar_focus_ = false;   // the cursor is on the search's bar
    bool sort_focus_ = false;  // (and on the bar's row, at the sort button beside it)
    // The bar's width (the sort button's room taken off its right end when shown), and the button's box.
    int bar_w(const Layout &l) const;
    void sort_box(const Layout &l, int &x, int &w) const;
    int row_at_ = 0;
    Layout layout() const;
    // A line of the list shown: a category, a sub-category (id; kAll for every item), or an item.
    static constexpr int kAll = -1000;
    struct Line {
        std::string text;
        int count = 0;               // items in it (categories, sub-categories)
        int id = 0;                  // the category, or the sub-category's id
        const Entry *item = nullptr;
    };
    // (Kept from one call to the next while what is listed is the same: the list was made afresh on every call,
    // each item's name looked up for the language again, several calls a frame: 9.8 ms of a frame on the Vita
    // with Comfort's 130 items listed, the catalogue at 30 fps; found taking the release's pictures, 2026-11-26.)
    const std::vector<Line> &lines() const;
    mutable std::vector<Line> lines_kept_;
    mutable std::vector<size_t> lines_key_;
    int items_in(int category, int sub) const;
    bool has_subs(int category) const;
    int &cursor();   // the pointed line of the list shown
    int &scroll();
    std::vector<std::string> button_names() const;
    // Undo (0) or Redo (1)'s box, at the bar's right end.
    void undo_box(int which, int &x, int &y, int &w) const;
    // The three at the bar's right end: 0 the eyedropper, 1 Undo, 2 Redo.
    void corner_box(int which, int &x, int &y, int &w) const;
    int categories() const { return std::max<int>(1, int(categories_.size())); }

    std::vector<Entry> items_;
    std::vector<Category> categories_;
    Level level_ = Level::Categories;
    int category_ = 0;
    int sub_ = kAll;   // the sub-category whose items are shown
    // The pointed line and the scroll of each list: the categories, each category's
    // sub-categories, each (category, sub-category)'s items.
    int cat_cursor_ = 0, cat_scroll_ = 0;
    std::string search_;            // the search's text
    std::vector<size_t> found_;     // what it found: indices into items_, best first
    int search_cursor_ = 0, search_scroll_ = 0;
    Level before_search_ = Level::Categories;   // where the panel was (back() returns there)
    // The description's own scroll: the item it's for and when that was first shown.
    size_t desc_item_ = size_t(-1);
    int desc_since_ = 0;
    std::map<int, std::pair<int, int>> sub_cursor_;
    std::map<std::pair<int, int>, std::pair<int, int>> item_cursor_;
    int screen_w_ = 960, screen_h_ = 544;
    Button flash_ = Button::None;
    int flash_frames_ = 0;
};

} // namespace ts
