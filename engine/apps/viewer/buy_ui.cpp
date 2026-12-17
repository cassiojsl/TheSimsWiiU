#include "buy_ui.h"

#include <algorithm>
#include <cmath>

#include "files/chunks.h"
#include "ui/buttons.h"
#include "ui/text.h"

namespace ts {

namespace {

constexpr uint32_t kWhite = 0xffffffffu, kPanel = 0xd0201810u, kPointed = 0xe0c08030u, kDim = 0xffc8c8c8u,
                   kRed = 0xff6060ffu, kGreen = 0xff70e070u,
                   kMoneyGreen = 0xff78e040u;   // (the status line's money)
constexpr int kPanelW = 340, kButtonsH = 34;
constexpr int kToolIcon = 18;   // the eyedropper's and the search's pictures
constexpr int kClearW = 40;     // the room kept for the cross at the search bar's end
// What counts as the cross for a tap: the bar's last 76 pixels and to the panel's edge, the title's foot above it
// and the first of the list under it (the user, 2026-11-25: "pressing the X on the search bar with my thumb isnt
// very forgiving").
constexpr int kClearTapW = 76, kClearTapUp = 10, kClearTapDown = 14;

// `text` cut to fit `width` pixels, with "..." if cut.
std::string fit(const std::string &text, int width)
{
    return fit_text(ui_font(), text, width);   // (never inside a two-byte character: ui/text.h)
}

std::vector<std::string> wrap(const std::string &text, int width)
{
    const Font &font = ui_font();
    std::vector<std::string> lines;
    for (size_t at = 0; at <= text.size();) {   // each paragraph wrapped (ui/text.h wrap_words)
        const size_t nl = std::min(text.find('\n', at), text.size());
        for (std::string &l : wrap_words(font, text.substr(at, nl - at), width))
            lines.push_back(std::move(l));
        at = nl + 1;
    }
    while (!lines.empty() && lines.back().empty())
        lines.pop_back();
    return lines;
}

// `text` as the search compares it: small letters, and in the Western languages the accents off
// (Windows-1252's). A two-byte character (Japanese, Chinese, Korean) stays as it is.
std::string folded(const std::string &text)
{
    static const char kBase[] = "aaaaaaaceeeeiiiidnooooo ouuuuy saaaaaaaceeeeiiiidnooooo ouuuuy y";   // 0xC0-0xFF
    const bool western = same_letters(text_language(), 1);
    std::string out;
    for (size_t i = 0; i < text.size();) {
        const size_t n = std::max<size_t>(1, char_len(text, i));
        const uint8_t c = uint8_t(text[i]);
        if (n > 1)
            out.append(text, i, n);
        else if (c < 0x80)
            out += char(c >= 'A' && c <= 'Z' ? c + 32 : c);
        else if (western && c >= 0xC0 && kBase[c - 0xC0] != ' ')
            out += kBase[c - 0xC0];
        else
            out += char(c);
        i += n;
    }
    return out;
}

// Words that mean the same kind of thing (the user, 2026-11-25: "when I search TV for instance you dont see all of
// the TVs": one is named "... Color Television", and its kind is in the object's own label, "Television -
// Moderate"). A word of the search stands for every word of its line here; a plural for its singular.
// In another language each line has that language's words for the kind beside it (engine/lang/menu_text.tsv, the
// line itself the key: tr()), so "Fernseher" finds what the label calls a Television.
const char *const kSameThing[] = {
    "tv television telly",          "fridge refrigerator",        "sofa couch loveseat settee", "toilet loo wc",
    "computer pc",                  "stereo hifi boombox",        "trash garbage rubbish",      "stove cooker oven",
    "lamp light",                   "painting picture",           "tub bath bathtub",           "sink basin",
    "dresser wardrobe armoire",     "phone telephone",            "bookcase bookshelf",         "rug carpet",
    "stairs staircase stair",       "counter worktop",            "crib cot",                   "grill barbecue bbq",
    "aquarium fishtank",            "spa jacuzzi hottub",         "plant shrub bush",           "flower flowers",
    "fence railing balustrade",     "shower",                     "microwave",                  "dishwasher",
    "chair seat",                   "bed",                        "table",                      "desk",
    "door",                         "window",                     "mirror",                     "sculpture statue",
    "clock",                        "tree",                       "pool",
};

// A line's words: the English ones and, in another language, its own.
std::vector<std::string> line_words(const char *line)
{
    std::vector<std::string> words;
    auto split = [&](const std::string &text) {
        for (size_t at = 0; at < text.size();) {
            const size_t end = std::min(text.find(' ', at), text.size());
            if (end > at)
                words.push_back(text.substr(at, end - at));
            at = end + 1;
        }
    };
    split(line);
    if (const char *own = tr(line); own != line && std::string(own) != line)
        split(folded(own));
    return words;
}

// `word` in `text` at the start of one of its words (after a space, a quote, a hyphen: not inside another word).
bool has_word_start(const std::string &text, const std::string &word)
{
    for (size_t at = text.find(word); at != std::string::npos; at = text.find(word, at + 1)) {
        const uint8_t before = at ? uint8_t(text[at - 1]) : uint8_t(' ');
        if (!((before >= 'a' && before <= 'z') || (before >= '0' && before <= '9') || before >= 0x80))
            return true;
    }
    return false;
}

// A word of the search and the words that stand for the same thing: the word as typed first (and its singular),
// `typed` how many those are. The typed ones are looked for anywhere in a name, as before; the others only where
// a word starts ("loo" for a toilet is not the "loo" of a balloon).
std::vector<std::string> same_things(const std::string &word, size_t &typed)
{
    std::vector<std::string> out{ word };
    if (word.size() > 2 && word.back() == 's') {   // "chairs": the singular too ("tvs": a short one only if it is a word here)
        const std::string one = word.substr(0, word.size() - 1);
        bool known = word.size() > 3;
        for (const char *line : kSameThing) {
            const std::vector<std::string> words = line_words(line);
            known = known || std::find(words.begin(), words.end(), one) != words.end();
        }
        if (known)
            out.push_back(one);
    }
    typed = out.size();
    auto add_line = [&](const std::string &w) {
        for (const char *line : kSameThing) {
            const std::vector<std::string> words = line_words(line);
            if (std::find(words.begin(), words.end(), w) != words.end())
                for (const std::string &x : words)
                    if (std::find(out.begin(), out.end(), x) == out.end())
                        out.push_back(x);
        }
    };
    for (size_t k = 0; k < typed; k++)
        add_line(std::string(out[k]));
    return out;
}

} // namespace

void BuyUi::set_catalog(std::vector<Entry> items, std::vector<Category> categories)
{
    bool same = categories.size() == categories_.size();
    for (size_t i = 0; same && i < categories.size(); i++)
        same = categories[i].name == categories_[i].name;
    items_ = std::move(items);
    categories_ = std::move(categories);
    if (!same) {   // another catalogue: from its first category
        category_ = 0;
        sub_ = kAll;
        cat_cursor_ = cat_scroll_ = 0;
        sub_cursor_.clear();
        item_cursor_.clear();
        for (int c = 0; c < int(categories_.size()); c++)
            if (items_in(c, kAll)) {
                category_ = c;
                break;
            }
    }
    category_ = std::clamp(category_, 0, this->categories() - 1);
    // Each time buy or build mode opens: its categories first, the cursor on the last one used, as
    // the original's panel (only category buttons until one is picked). It opened on the last
    // category's items, and Circle had to be pressed to see the categories (the user, 2026-11-03).
    level_ = Level::Categories;
    found_.clear();   // (a search is of the catalogue it was made in)
    search_.clear();
    search_typing = false;
    bar_focus_ = false;
    eyedrop_on = false;   // (it waited in the mode left)
}

void BuyUi::search(const std::string &text)
{
    if (level_ != Level::Search) {
        before_search_ = level_;
        level_ = Level::Search;
    }
    row_focus_ = bar_focus_ = false;
    search_ = text;
    search_cursor_ = search_scroll_ = 0;
    found_.clear();
    std::vector<std::string> words;
    const std::string plain = folded(text);
    for (size_t at = 0; at < plain.size();) {
        const size_t end = std::min(plain.find(' ', at), plain.size());
        if (end > at)
            words.push_back(plain.substr(at, end - at));
        at = end + 1;
    }
    if (words.empty())
        return;
    std::string whole;
    for (const std::string &w : words)
        whole += (whole.empty() ? "" : " ") + w;
    // Best first: a name that starts with the text, a thing of that kind (its other words, the object's own
    // label, start with the first word: "Television - Moderate") or a name with a word that starts with it,
    // one that has the words anywhere, then those found by their category or sub-category alone; each
    // in the catalogue's order.
    std::vector<std::vector<std::string>> same;   // each word with the words that mean the same
    std::vector<size_t> typed;                    // and how many of them are the word as typed
    for (const std::string &w : words) {
        size_t n = 1;
        same.push_back(same_things(w, n));
        typed.push_back(n);
    }
    std::vector<std::pair<int, size_t>> ranked;
    for (size_t i = 0; i < items_.size(); i++) {
        const Entry &e = items_[i];
        if (e.in_row)
            continue;
        const std::string name = folded(tr(e.name)), also = folded(e.also);
        std::string group;
        if (size_t(e.category) < categories_.size()) {
            const Category &cat = categories_[size_t(e.category)];
            group = folded(tr(cat.name));
            for (const auto &[id, sub] : cat.subs)
                if (id == e.sub)
                    group += " " + folded(tr(sub));
        }
        // (Its description too, when the caller has it: `descriptions`. Folded only if a word is still to find.)
        std::string told;
        bool told_made = false;
        auto description = [&]() -> const std::string & {
            if (!told_made) {
                told_made = true;
                if (auto d = descriptions.find(e.source); d != descriptions.end())
                    told = folded(tr(d->second));
            }
            return told;
        };
        bool all = true, in_name = true, by_description = false;
        for (size_t k = 0; k < same.size() && all; k++) {
            bool named = false, grouped = false, described = false;
            for (int pass = 0; pass < 2 && !named && !grouped; pass++)   // (the description only when nothing else has it)
                for (size_t j = 0; j < same[k].size(); j++) {
                    const std::string &w = same[k][j];
                    // A word standing in is looked for where a word starts; one written without spaces between
                    // words (it starts beyond ASCII: Japanese, Chinese, Thai, Korean), anywhere.
                    const bool anywhere = j < typed[k] || uint8_t(w[0]) >= 0x80;
                    auto in = [&](const std::string &text) { return anywhere ? text.find(w) != std::string::npos : has_word_start(text, w); };
                    if (pass == 0) {
                        named = named || in(name) || in(also);
                        grouped = grouped || in(group);
                    } else if (j < typed[k]) {   // (the description: the word as typed only, where a word starts)
                        described = described || (uint8_t(w[0]) >= 0x80 ? description().find(w) != std::string::npos : has_word_start(description(), w));
                    }
                }
            in_name = in_name && named;
            by_description = by_description || (!named && !grouped && described);
            all = all && (named || grouped || described);
        }
        if (!all)
            continue;
        auto word_starts = [&](const std::string &s) {
            for (const std::string &w : same[0])
                if (has_word_start(s, w))
                    return true;
            return false;
        };
        if (e.repeat && std::any_of(ranked.begin(), ranked.end(), [&](const auto &r) { return items_[r.second].source == e.source; }))
            continue;   // found already under another room (the room sort)
        const int rank = by_description ? 4   // found by its description alone: after everything else
                         : !in_name     ? 3
                         : name.rfind(whole, 0) == 0 || also.rfind(whole, 0) == 0 ? 0 : word_starts(name) || word_starts(also) ? 1 : 2;
        ranked.push_back({ rank, i });
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
    for (const auto &[rank, i] : ranked)
        found_.push_back(i);
}

void BuyUi::refresh_search()
{
    if (level_ != Level::Search)
        return;
    const int cursor = search_cursor_, scroll = search_scroll_;
    const bool bar = bar_focus_, typing = search_typing;
    search(std::string(search_));
    search_cursor_ = std::min(cursor, std::max(0, int(found_.size()) - 1));
    search_scroll_ = scroll;
    bar_focus_ = bar;
    search_typing = typing;
}

bool BuyUi::point_to_source(size_t source)
{
    for (const Entry &e : items_)
        if (e.source == source) {
            category_ = e.category;
            sub_ = kAll;
            search_typing = false;
            bar_focus_ = false;
            level_ = Level::Categories;   // (the categories' cursor on its category too, for the way back)
            const auto cats = lines();
            for (size_t i = 0; i < cats.size(); i++)
                if (cats[i].id == category_)
                    cat_cursor_ = int(i);
            level_ = Level::Items;
            row_focus_ = e.in_row;
            if (e.in_row) {
                const auto row = row_items();
                for (size_t i = 0; i < row.size(); i++)
                    if (row[i] == &e)
                        row_at_ = int(i);
                return true;
            }
            const auto &list = lines();
            for (size_t i = 0; i < list.size(); i++)
                if (list[i].item == &e)
                    item_cursor_[{ category_, sub_ }].first = int(i);
            return true;
        }
    return false;
}

int BuyUi::items_in(int category, int sub) const
{
    int n = 0;
    for (const Entry &e : items_)
        if (e.category == category && (sub == kAll || e.sub == sub))
            n++;
    return n;
}

bool BuyUi::has_subs(int category) const
{
    return size_t(category) < categories_.size() && !categories_[size_t(category)].subs.empty();
}

const std::vector<BuyUi::Line> &BuyUi::lines() const
{
    // What the list is made from: the level, the category and group, the items themselves, what a search found,
    // the language.
    std::vector<size_t> key = { size_t(level_), size_t(category_), size_t(sub_), size_t(items_.data()), items_.size(),
                                categories_.size(), size_t(text_language()), found_.size() };
    key.insert(key.end(), found_.begin(), found_.end());
    static const bool kept_off = std::getenv("TS_CATALOG_LINES_OLD") != nullptr;
    if (!kept_off && key == lines_key_)
        return lines_kept_;
    std::vector<Line> &out = lines_kept_;
    out.clear();
    lines_key_ = std::move(key);
    switch (level_) {
    case Level::Categories:
        for (int c = 0; c < int(categories_.size()); c++)
            if (const int n = items_in(c, kAll))
                out.push_back({ tr(categories_[size_t(c)].name), n, c, nullptr });
        break;
    case Level::Subs: {
        const Category &cat = categories_[size_t(category_)];
        if (!cat.all.empty())   // (the room sort's rooms have none, as the original's)
            out.push_back({ tr(cat.all), items_in(category_, kAll), kAll, nullptr });
        for (const auto &[id, name] : cat.subs)
            if (const int n = items_in(category_, id))
                out.push_back({ tr(name), n, id, nullptr });
        if (const int n = items_in(category_, -1))
            out.push_back({ tr(cat.other), n, -1, nullptr });
        break;
    }
    case Level::Items:
        for (const Entry &e : items_)
            if (e.category == category_ && (sub_ == kAll || e.sub == sub_) && !e.in_row)
                out.push_back({ tr(e.name), 0, 0, &e });
        break;
    case Level::Search:
        for (size_t i : found_)
            if (i < items_.size())
                out.push_back({ tr(items_[i].name), 0, 0, &items_[i] });
        break;
    }
    return out;
}

std::vector<const BuyUi::Entry *> BuyUi::row_items() const
{
    std::vector<const Entry *> out;
    if (level_ == Level::Items)
        for (const Entry &e : items_)
            if (e.in_row && e.category == category_ && (sub_ == kAll || e.sub == sub_))
                out.push_back(&e);
    return out;
}

void BuyUi::row_slot(const Layout &l, int k, int n, int &x, int &w) const
{
    w = (l.w - 16) / std::max(1, n);
    x = l.x + 8 + k * w;
}

bool BuyUi::across(int delta)
{
    if (bar_focus_ && sort_shown && catalog_shown) {   // the bar's row: the bar, then the sort button right of it
        if (delta > 0 && !sort_focus_)
            sort_focus_ = true;
        else if (delta < 0 && sort_focus_)
            sort_focus_ = false;
        else
            return false;   // (at either end: L and R's category, as before)
        return true;
    }
    const auto row = row_items();
    if (!row_focus_ || bar_focus_ || row.empty())
        return false;
    row_at_ = std::clamp(row_at_ + delta, 0, int(row.size()) - 1);
    return true;
}

int &BuyUi::cursor()
{
    if (level_ == Level::Search)
        return search_cursor_;
    if (level_ == Level::Categories)
        return cat_cursor_;
    if (level_ == Level::Subs)
        return sub_cursor_[category_].first;
    return item_cursor_[{ category_, sub_ }].first;
}

int &BuyUi::scroll()
{
    if (level_ == Level::Search)
        return search_scroll_;
    if (level_ == Level::Categories)
        return cat_scroll_;
    if (level_ == Level::Subs)
        return sub_cursor_[category_].second;
    return item_cursor_[{ category_, sub_ }].second;
}

std::vector<std::string> BuyUi::button_names() const
{
    // Live, buy and build mode are the viewer's mode buttons (the game's pictures).
    std::vector<std::string> names{ tr("Catalogue"), tr("Rotate"), tr(build ? "Delete" : "Sell") };
    if (build && !fill_label.empty())
        names.push_back(tr(fill_label));
    return names;
}

void BuyUi::step(int delta)
{
    if (bar_focus_) {   // the search's bar, above everything: down to the row or the list again
        if (delta > 0)
            bar_focus_ = false;
        return;
    }
    if (!row_items().empty()) {   // the row of pictures above the list: up from the list's top, down to it
        if (row_focus_) {
            if (delta > 0) {
                row_focus_ = false;
                cursor() = 0;
            } else {
                bar_focus_ = true;
                sort_focus_ = false;
            }
            return;
        }
        if (delta < 0 && cursor() == 0) {
            row_focus_ = true;
            return;
        }
    } else if (delta < 0 && cursor() == 0) {   // up from the top of the list: the bar
        bar_focus_ = true;
        sort_focus_ = false;
        return;
    }
    const int n = int(lines().size());
    if (n > 0)
        cursor() = std::clamp(cursor() + delta, 0, n - 1);
}

void BuyUi::side(int delta)
{
    // The next category with items, at its top.
    bar_focus_ = false;
    Level keep = level_;
    level_ = Level::Categories;
    const auto cats = lines();
    level_ = keep;
    if (cats.empty())
        return;
    int at = 0;
    for (size_t i = 0; i < cats.size(); i++)
        if (cats[i].id == category_)
            at = int(i);
    at = (at + delta + int(cats.size())) % int(cats.size());
    category_ = cats[size_t(at)].id;
    cat_cursor_ = at;
    sub_ = kAll;
    level_ = has_subs(category_) ? Level::Subs : Level::Items;
    row_focus_ = !row_items().empty();   // a list with a row of pictures opens on the row
    row_at_ = 0;
}

bool BuyUi::enter()
{
    if (bar_focus_)
        return false;   // (the caller types the search)
    if (level_ == Level::Items && row_focus_ && !row_items().empty())
        return true;   // a picture of the row: the caller takes it
    const auto &list = lines();
    const int at = cursor();
    if (at < 0 || at >= int(list.size()))
        return false;
    switch (level_) {
    case Level::Categories:
        category_ = list[size_t(at)].id;
        sub_ = kAll;
        level_ = has_subs(category_) ? Level::Subs : Level::Items;
        row_focus_ = !row_items().empty();
        row_at_ = 0;
        return false;
    case Level::Subs:
        sub_ = list[size_t(at)].id;
        level_ = Level::Items;
        row_focus_ = !row_items().empty();
        row_at_ = 0;
        return false;
    case Level::Items:
    case Level::Search:
        return true;
    }
    return false;
}

bool BuyUi::back()
{
    row_focus_ = bar_focus_ = false;
    if (level_ == Level::Search) {   // the search ended: where the panel was
        level_ = before_search_;
        search_typing = false;
        return true;
    }
    if (level_ == Level::Items && has_subs(category_)) {
        level_ = Level::Subs;
        return true;
    }
    // A category's sub-categories, or the items of one without (build mode's): the categories, as the
    // original's panel, where the category buttons stay on screen (no way back to them but leaving
    // buy mode before, the user's 2026-11-04 report).
    if (level_ == Level::Items || level_ == Level::Subs) {
        level_ = Level::Categories;
        const auto cats = lines();   // pointing at the one it came from
        for (size_t i = 0; i < cats.size(); i++)
            if (cats[i].id == category_)
                cat_cursor_ = int(i);
        return true;
    }
    return false;   // the top: the categories
}

const BuyUi::Entry *BuyUi::pointed() const
{
    if (!items_shown())
        return nullptr;
    if (row_focus_)
        if (const auto row = row_items(); !row.empty())
            return row[size_t(std::clamp(row_at_, 0, int(row.size()) - 1))];
    const auto &list = lines();
    auto it = item_cursor_.find({ category_, sub_ });
    const int i = level_ == Level::Search ? search_cursor_ : it == item_cursor_.end() ? 0 : it->second.first;
    return i >= 0 && i < int(list.size()) ? list[size_t(i)].item : nullptr;
}

std::vector<const BuyUi::Entry *> BuyUi::near_pointed(int around) const
{
    std::vector<const Entry *> out;
    if (!items_shown())
        return out;
    const auto &list = lines();
    auto it = item_cursor_.find({ category_, sub_ });
    const int at = level_ == Level::Search ? search_cursor_ : it == item_cursor_.end() ? 0 : it->second.first;
    for (int d = 1; d <= around; d++)
        for (int i : { at + d, at - d })
            if (i >= 0 && i < int(list.size()))
                out.push_back(list[size_t(i)].item);
    return out;
}

bool BuyUi::point_to(const std::string &name)
{
    for (const Entry &e : items_)
        if (e.name.find(name) != std::string::npos) {
            category_ = e.category;
            sub_ = kAll;
            level_ = Level::Items;
            row_focus_ = e.in_row;
            if (e.in_row) {
                const auto row = row_items();
                for (size_t i = 0; i < row.size(); i++)
                    if (row[i] == &e)
                        row_at_ = int(i);
                return true;
            }
            const auto &list = lines();
            for (size_t i = 0; i < list.size(); i++)
                if (list[i].item == &e)
                    item_cursor_[{ category_, sub_ }].first = int(i);
            return true;
        }
    return false;
}

BuyUi::Layout BuyUi::layout() const
{
    const int line = ui_font().line_height();
    Layout l;
    l.w = std::min(kPanelW, screen_w_ - 16);
    l.x = screen_w_ - l.w - 8;
    l.y = line + 16 + top_margin;
    l.h = screen_h_ - l.y - (line + 8) - kButtonsH - 16;
    l.row = line + 6;
    l.list_y = l.y + line + 18;
    l.bar_y = l.list_y - 2;   // the search's bar
    l.bar_h = line + 10;
    l.list_y += l.bar_h + 8;
    if (!row_items().empty()) {   // the row of pictures (the roof pitches: 52 x 46 at double size)
        l.pics_y = l.list_y - 2;
        l.pics_h = 56;
        l.list_y += l.pics_h + 6;
    }
    const int desc_h = items_shown() ? 6 * (line + 2) + 12 : 8;
    l.rows = std::max(1, (l.y + l.h - desc_h - l.list_y) / l.row);
    l.desc_y = l.list_y + l.rows * l.row + 8;
    return l;
}

bool BuyUi::picture_box(int &x, int &y, int &w, int &h) const
{
    if (!catalog_shown || !picture_w || !pointed())
        return false;
    const Layout l = layout();
    x = l.x + 8;
    y = l.desc_y;
    w = picture_w;
    h = l.y + l.h - 6 - l.desc_y;
    return h > 0;
}

bool BuyUi::panel_contains(float x, float y) const
{
    if (!catalog_shown)
        return false;
    const Layout l = layout();
    return x >= l.x && x < l.x + l.w && y >= l.y && y < l.y + l.h;
}

bool BuyUi::point_at(float x, float y)
{
    if (!catalog_shown)
        return false;
    const Layout l = layout();
    if (l.pics_h && x >= l.x && x < l.x + l.w && y >= l.pics_y && y < l.pics_y + l.pics_h) {   // a picture of the row
        const auto row = row_items();
        for (int k = 0; k < int(row.size()); k++) {
            int sx, sw;
            row_slot(l, k, int(row.size()), sx, sw);
            if (x >= sx && x < sx + sw) {
                row_focus_ = true;
                bar_focus_ = false;
                row_at_ = k;
                return true;
            }
        }
        return false;
    }
    if (x < l.x || x >= l.x + l.w || y < l.list_y || y >= l.list_y + l.rows * l.row)
        return false;
    const int i = scroll() + int(y - float(l.list_y)) / l.row;
    if (i < 0 || i >= int(lines().size()))
        return false;
    cursor() = i;
    row_focus_ = bar_focus_ = false;
    return true;
}

bool BuyUi::back_at(float x, float y) const
{
    if (!catalog_shown || level_ == Level::Categories || side_at(x, y))
        return false;
    const Layout l = layout();
    return x >= l.x && x < l.x + l.w && y >= l.y && y < l.bar_y;
}

int BuyUi::bar_w(const Layout &l) const
{
    int x, w;
    sort_box(l, x, w);
    return l.w - 16 - (sort_shown ? w + 6 : 0);
}

void BuyUi::sort_box(const Layout &l, int &x, int &w) const
{
    w = l.bar_h + 16;   // the lozenge's ends round off: a little wider than high
    x = l.x + l.w - 8 - w;
}

bool BuyUi::sort_at(float x, float y) const
{
    if (!catalog_shown || !sort_shown)
        return false;
    const Layout l = layout();
    int bx, bw;
    sort_box(l, bx, bw);
    return x >= bx - 3 && x < bx + bw + 8 && y >= l.bar_y - kClearTapUp && y < l.bar_y + l.bar_h + kClearTapDown;
}

bool BuyUi::search_bar_at(float x, float y) const
{
    if (!catalog_shown)
        return false;
    const Layout l = layout();
    const int end = l.x + 8 + bar_w(l) + 8;   // (the bar's right end, as l.x + l.w with no sort button)
    return x >= l.x && x < end - (level_ == Level::Search ? 8 + kClearTapW : 0) && y >= l.bar_y - 2 && y < l.bar_y + l.bar_h + 4 &&
           !sort_at(x, y);
}

bool BuyUi::search_clear_at(float x, float y) const
{
    if (!catalog_shown || level_ != Level::Search)
        return false;
    const Layout l = layout();
    const int end = l.x + 8 + bar_w(l) + 8;
    return x >= end - 8 - kClearTapW && x < end + (sort_shown ? 0 : 8) && y >= l.bar_y - kClearTapUp && y < l.bar_y + l.bar_h + kClearTapDown &&
           !sort_at(x, y);
}

int BuyUi::side_at(float x, float y) const
{
    if (!catalog_shown)
        return 0;
    const Layout l = layout();
    if (y < l.y || y >= l.bar_y || x < l.x || x >= l.x + l.w)
        return 0;
    const int arrow = 56;   // a finger's width either end of the title
    return x < l.x + arrow ? -1 : x >= l.x + l.w - arrow ? 1 : 0;
}

BuyUi::Button BuyUi::button_at(float x, float y, int slack) const
{
    const int line = ui_font().line_height();
    const int by = screen_h_ - (line + 8) - kButtonsH - 6;
    if (y < by - slack || y >= by + kButtonsH + slack)
        return Button::None;
    // The nearest button whose box, grown by `slack` (no further than half way to the next), has it.
    int bx = 8;
    const auto names = button_names();
    for (int i = 0; i < int(names.size()); i++) {
        const int bw = ui_font().width(names[size_t(i)]) + 40;
        const int left = i == 0 ? std::max(0, bx - slack) : bx - std::min(slack, 4);
        const int right = bx + bw + (i + 1 == int(names.size()) ? slack : std::min(slack, 4));
        if (x >= left && x < right)
            return i == 3 ? Button::Fill : Button(i + 1);
        bx += bw + 8;
    }
    static constexpr Button kCorner[3] = { Button::Eyedrop, Button::Undo, Button::Redo };
    for (int which = 0; which < 3; which++) {
        int ux, uy, uw;
        corner_box(which, ux, uy, uw);
        const int left = ux - (which == 0 ? slack : std::min(slack, 4));
        const int right = ux + uw + (which == 2 ? slack : std::min(slack, 4));
        if (x >= left && x < right)
            return kCorner[which];
    }
    return Button::None;
}

void BuyUi::undo_box(int which, int &x, int &y, int &w) const
{
    corner_box(which + 1, x, y, w);
}

void BuyUi::corner_box(int which, int &x, int &y, int &w) const
{
    const Font &font = ui_font();
    const int line = font.line_height();
    y = screen_h_ - (line + 8) - kButtonsH - 6;
    // Undo and Redo: the game's arrows on our buttons, as wide as the arrow and a margin (else their
    // words); the eyedropper as wide as its picture and the same margin.
    int ws[3] = { kToolIcon + 28, font.width(tr("Undo")) + 40, font.width(tr("Redo")) + 40 };
    if (undo_art)
        if (const Image *u = undo_art(0, 0), *r = undo_art(1, 0); u && r)
            ws[1] = u->width + 28, ws[2] = r->width + 28;
    ws[0] = ws[1];   // (the user's: the eyedropper's button the size of Undo's and Redo's, spaced as they are)
    x = screen_w_ - 8 - ws[2];
    for (int k = 1; k >= which; k--)
        x -= ws[k] + 8;
    w = ws[which];
}

void BuyUi::draw(DrawList &out, int w, int h, const View &view)
{
    screen_w_ = w;
    screen_h_ = h;
    const Font &font = ui_font();
    const int line = font.line_height();

    // Top left, one under another: what is in hand (the money is in the top line), then
    // why it can't go where it is, or what the cursor is on.
    int ly = line + 16;
    auto label = [&](const std::string &shown, uint32_t colour, const std::string &money = std::string()) {
        const std::string text = tr(shown);   // (the engine's words: ui/lang.h)
        const int gap = money.empty() ? 0 : font.width(" ");
        out.sprite(rounded_box(font.width(text) + gap + font.width(money) + 20, line + 10, kPanel, kPanel), 8, ly);
        font.draw(out, 18, ly + 5, text, colour);
        if (!money.empty())   // the money in green, as the status line's
            font.draw(out, 18 + font.width(text) + gap, ly + 5, money, kMoneyGreen);
        ly += line + 14;
    };
    if (!view.held.empty())
        label(tr("Holding: ") + tr(view.held), kWhite, view.held_money);
    if (!view.problem.empty())
        label(view.problem, kRed);
    else if (!view.hovered.empty())
        label(view.hovered, kWhite, view.hovered_money);

    // The buttons.
    const int by = h - (line + 8) - kButtonsH - 6;
    int bx = 8;
    const auto names = button_names();
    for (int i = 0; i < int(names.size()); i++) {
        const int bw = font.width(names[size_t(i)]) + 40;
        const Button which = i == 3 ? Button::Fill : Button(i + 1);
        const bool lit = flash_frames_ > 0 && flash_ == which;   // pressed just now
        // As the message boxes: the game's lozenge, the one on pressed in with cyan lettering.
        const Image *art = button_art ? button_art(lit ? 1 : 0, bw, kButtonsH) : nullptr;
        if (art)
            out.sprite(*art, bx, by);
        else
            out.sprite(rounded_box(bw, kButtonsH, lit ? kPointed : kPanel, lit ? kPointed : kPanel), bx, by);
        const int push = lit && art ? 1 : 0;
        int body_top, body_h;
        art_body_rows(art, kButtonsH, body_top, body_h);
        font.draw(out, bx + (bw - font.width(names[size_t(i)])) / 2 + push, font.centred_y(by + body_top, body_h) + push,
                  names[size_t(i)], lit && art ? 0xfffff070u : kWhite);
        bx += bw + 8;
    }
    // The eyedropper; lit while it waits for its tap, faded (as Undo with nothing to undo) with the catalogue up.
    for (int which = 0; which < 1; which++) {
        int ux, uy, uw;
        corner_box(which, ux, uy, uw);
        const bool ghosted = eyedrop_ghosted();
        const bool lit = !ghosted && ((flash_frames_ > 0 && flash_ == Button::Eyedrop) || eyedrop_on);
        const Image *art = button_art ? button_art(lit ? 1 : 0, uw, kButtonsH) : nullptr;
        if (art)
            out.sprite(*art, ux, uy);
        else
            out.sprite(rounded_box(uw, kButtonsH, lit ? kPointed : kPanel, lit ? kPointed : kPanel), ux, uy);
        const int push = lit && art ? 1 : 0;
        int body_top, body_h;
        art_body_rows(art, kButtonsH, body_top, body_h);
        // (White as the buttons' lettering, cyan while it waits: the user, 2026-11-25, of one drawn in the
        // Undo arrow's own colour: "why is the eyedropper grey and not whiter like the other icons".)
        const uint32_t colour = ghosted ? 0x80a0a0a0u : lit && art ? 0xfffff070u : kWhite;   // (faded: Undo's lettering's)
        const Image &pic = tool_icon(which, kToolIcon, colour);
        out.sprite(pic, ux + (uw - pic.width) / 2 + push, uy + body_top + (body_h - pic.height) / 2 + push);
    }
    // Undo and Redo, bottom right; dimmed with nothing to do.
    for (int which = 0; which < 2; which++) {
        int ux, uy, uw;
        undo_box(which, ux, uy, uw);
        const Button b = which == 0 ? Button::Undo : Button::Redo;
        static const bool fake = std::getenv("TS_FAKE_UNDO") != nullptr;   // debug shots: Undo as if there were one
        const bool can = which == 0 ? can_undo || fake : can_redo;
        const bool lit = flash_frames_ > 0 && flash_ == b;
        const Image *art = button_art ? button_art(lit ? 1 : 0, uw, kButtonsH) : nullptr;
        if (const Image *pic = undo_art ? undo_art(which, !can ? 3 : lit ? 1 : 0) : nullptr) {
            // Our button, the game's arrow on it (cyan while pressed, faded when there's nothing to do).
            if (art)
                out.sprite(*art, ux, uy);
            else
                out.sprite(rounded_box(uw, kButtonsH, lit ? kPointed : kPanel, lit ? kPointed : kPanel), ux, uy);
            const int push = lit && art ? 1 : 0;
            int body_top, body_h;
            art_body_rows(art, kButtonsH, body_top, body_h);
            out.sprite(*pic, ux + (uw - pic->width) / 2 + push, uy + body_top + (body_h - pic->height) / 2 + push);
            continue;
        }
        if (art)
            out.sprite(*art, ux, uy);
        else
            out.sprite(rounded_box(uw, kButtonsH, lit ? kPointed : kPanel, lit ? kPointed : kPanel), ux, uy);
        const std::string name = tr(which == 0 ? "Undo" : "Redo");
        const int push = lit && art ? 1 : 0;
        int body_top, body_h;
        art_body_rows(art, kButtonsH, body_top, body_h);
        font.draw(out, ux + (uw - font.width(name)) / 2 + push, font.centred_y(uy + body_top, body_h) + push, name,
                  !can ? 0x80a0a0a0u : lit && art ? 0xfffff070u : kWhite);
    }

    if (flash_frames_ > 0)
        flash_frames_--;
    if (!catalog_shown)
        return;
    const Layout l = layout();
    out.sprite(rounded_box(l.w, l.h, kPanel, kPanel), l.x, l.y);
    // The title: the category (and sub-category), the arrows to the next ones either side
    // (L and R), and the way back from a sub-category's items (Circle, or a tap on it).
    std::string title = tr(build ? "Build" : "Buy");
    if (level_ == Level::Search) {
        title = tr("Search");
        if (!search_.empty())
            title += " (" + std::to_string(found_.size()) + ")";
    } else if (level_ != Level::Categories && size_t(category_) < categories_.size()) {
        const Category &cat = categories_[size_t(category_)];
        title = tr(cat.name);
        if (level_ == Level::Items && has_subs(category_)) {
            std::string sub = tr(cat.all);
            for (const auto &[id, name] : cat.subs)
                if (id == sub_)
                    sub = tr(name);
            if (sub_ == -1)
                sub = tr(cat.other);
            title += " - " + sub;
        }
    }
    // The shoulder buttons that do it as the pad's own pictures (the hints bar's pills), beside
    // the arrows; with touch, the arrows alone.
    const int pill_w = view.touch ? 0 : std::max(rich_width("{l}"), rich_width("{r}")) + 6;
    const int arrow_w = font.width("<") + 6;
    const int title_room = l.w - 2 * (14 + arrow_w + pill_w) - 8;
    font.draw(out, l.x + l.w / 2 - font.width(fit(title, title_room)) / 2, l.y + 8, fit(title, title_room), kWhite);
    font.draw(out, l.x + 14, l.y + 8, "<", kWhite);
    font.draw(out, l.x + l.w - 14 - font.width(">"), l.y + 8, ">", kWhite);
    if (!view.touch) {   // the pills' middle on the title's letters' middle
        const int pill_y = l.y + 8 - int(std::lround(float(font.line_height()) / 2 - font.cap_middle()));
        draw_rich(out, l.x + 14 + arrow_w, pill_y, "{l}", kWhite);
        draw_rich(out, l.x + l.w - 14 - arrow_w - rich_width("{r}"), pill_y, "{r}", kWhite);
    }
    if (l.pics_h) {   // the row of pictures, each in its slot, the pointed one on the cursor's colour
        const auto row = row_items();
        out.rect(l.x + 8, l.pics_y - 4, l.w - 16, 1, 0x60ffffffu);
        for (int k = 0; k < int(row.size()); k++) {
            int sx, sw;
            row_slot(l, k, int(row.size()), sx, sw);
            const bool on = row_focus_ && !bar_focus_ && k == std::clamp(row_at_, 0, int(row.size()) - 1);
            if (on)
                out.sprite(rounded_box(sw - 4, l.pics_h, kPointed, kPointed), sx + 2, l.pics_y);
            if (const Image *pic = row_art ? row_art(*row[size_t(k)], on) : nullptr)
                out.sprite(*pic, sx + (sw - pic->width) / 2, l.pics_y + (l.pics_h - pic->height) / 2);
            else
                font.draw(out, sx + (sw - font.width(fit(row[size_t(k)]->name, sw - 8))) / 2, l.pics_y + (l.pics_h - line) / 2,
                          fit(row[size_t(k)]->name, sw - 8), kWhite);
        }
    }
    {   // the search's bar: the glass, the text (its end, when it is longer than the bar), and with a search on, the cross
        const int sx = l.x + 8, sw = bar_w(l);
        const std::string &text = search_text();
        const bool bar_on = bar_focused();
        out.sprite(rounded_box(sw, l.bar_h, bar_on ? kPointed : 0xf0080604u, bar_on ? 0xffffffffu : 0x90ffffffu), sx, l.bar_y);
        if (sort_shown) {   // the sort button: the game's lozenge, a funnel on it; pressed in, cyan, while by room
            int bx, bw;
            sort_box(l, bx, bw);
            const bool focused = sort_focused();
            const bool lit = by_room || (flash_frames_ > 0 && flash_ == Button::Sort);
            if (focused)   // the pad's cursor on it: outlined, as the bar is
                out.sprite(rounded_box(bw + 6, l.bar_h + 6, 0, 0xffffffffu), bx - 3, l.bar_y - 3);
            const Image *art = button_art ? button_art(lit ? 1 : 0, bw, l.bar_h) : nullptr;
            if (art)
                out.sprite(*art, bx, l.bar_y);
            else
                out.sprite(rounded_box(bw, l.bar_h, lit ? kPointed : kPanel, lit ? kPointed : kPanel), bx, l.bar_y);
            const int push = lit && art ? 1 : 0;
            int body_top, body_h;
            art_body_rows(art, l.bar_h, body_top, body_h);
            const Image &funnel = tool_icon(3, std::min(20, body_h), lit && art ? 0xfffff070u : kWhite);
            out.sprite(funnel, bx + (bw - funnel.width) / 2 + push, l.bar_y + body_top + (body_h - funnel.height) / 2 + push);
        }
        const Image &glass = tool_icon(1, 14, bar_on ? kWhite : kDim);
        out.sprite(glass, sx + 8, l.bar_y + (l.bar_h - glass.height) / 2);
        const int tx = sx + 8 + glass.width + 8, room = sw - (tx - sx) - kClearW;
        const int ty = font.centred_y(l.bar_y, l.bar_h);
        if (text.empty() && !search_typing) {
            font.draw(out, tx, ty, fit(tr("Search"), room), bar_on ? kWhite : 0xff909090u);
        } else {
            std::string shown = text + (search_typing ? "_" : "");
            while (font.width(shown) > room && shown.size() > 1)
                shown.erase(0, std::max<size_t>(1, char_len(shown, 0)));
            font.draw(out, tx, ty, shown, kWhite);
        }
        if (level_ == Level::Search) {
            const Image &cross = tool_icon(2, 16, kWhite);
            out.sprite(cross, sx + sw - kClearW / 2 - cross.width / 2, l.bar_y + (l.bar_h - cross.height) / 2);
        }
    }
    out.rect(l.x + 8, l.list_y - 6, l.w - 16, 1, 0x60ffffffu);

    const auto &list = lines();
    const int n = int(list.size());
    if (level_ == Level::Search && n == 0 && !search_.empty())
        font.draw(out, l.x + 12, l.list_y + 3, tr("No matches"), kDim);
    int &cur = cursor();
    int &top = scroll();
    cur = std::clamp(cur, 0, std::max(0, n - 1));
    top = std::min(top, cur);
    top = std::max(top, cur - l.rows + 1);
    top = std::clamp(top, 0, std::max(0, n - l.rows));
    const bool bar = n > l.rows;   // the scroll bar, right of the lines
    const int bar_w = bar ? 10 : 0;
    for (int r = 0; r < l.rows && top + r < n; r++) {
        const int i = top + r;
        const Line &ln = list[size_t(i)];
        const int ry = l.list_y + r * l.row;
        if (i == cur && !(row_focus_ && l.pics_h) && !bar_focus_)
            out.sprite(rounded_box(l.w - 8 - bar_w, l.row, kPointed, kPointed), l.x + 4, ry);
        std::string right;
        uint32_t right_colour = kDim;
        if (ln.item) {
            right = "$" + std::to_string(ln.item->price);
            right_colour = ln.item->price > view.money ? kRed : kGreen;
        } else {
            right = std::to_string(ln.count) + "  >";
        }
        const int pw = font.width(right);
        font.draw(out, l.x + 12, ry + 3, fit(ln.text, l.w - 36 - pw - bar_w), kWhite);
        font.draw(out, l.x + l.w - 12 - bar_w - pw, ry + 3, right, right_colour);
    }
    if (bar) {
        const int track_y = l.list_y, track_h = l.rows * l.row;
        const int thumb_h = std::max(16, track_h * l.rows / n);
        const int thumb_y = track_y + (track_h - thumb_h) * top / std::max(1, n - l.rows);
        const int bx = l.x + l.w - 12;
        out.sprite(rounded_box(6, track_h, 0x40ffffffu, 0x40ffffffu), bx, track_y);
        out.sprite(rounded_box(6, thumb_h, 0xe0ffffffu, 0xe0ffffffu), bx, thumb_y);
    }

    // The pointed item's description.
    if (const Entry *item = pointed()) {
        out.rect(l.x + 4, l.desc_y - 4, l.w - 8, 1, 0x80ffffffu);
        auto it = descriptions.find(item->source);
        const std::string text = it == descriptions.end() ? std::string() : tr(it->second);   // (the engine's own, the sand tool's: ui/lang.h)
        int y = l.desc_y + 2;
        const int text_x = l.x + 12 + (picture_w ? picture_w + 8 : 0);   // the picture, if any, on the left
        if (auto r = ratings.find(item->source); r != ratings.end() && !r->second.empty()) {
            // The needs it serves first, each kept whole, as many to a line as fit.
            const int room = l.x + l.w - 12 - text_x;
            std::vector<std::string> rlines(1);
            size_t from = 0;
            while (from <= r->second.size()) {
                const size_t tab = r->second.find('	', from);
                const std::string one = r->second.substr(from, tab == std::string::npos ? std::string::npos : tab - from);
                const std::string joined = rlines.back().empty() ? one : rlines.back() + "   " + one;
                if (!rlines.back().empty() && font.width(joined) > room)
                    rlines.push_back(one);
                else
                    rlines.back() = joined;
                if (tab == std::string::npos)
                    break;
                from = tab + 1;
            }
            for (const std::string &rl : rlines) {
                if (y + line > l.y + l.h - 4)
                    break;
                font.draw(out, text_x, y, rl, kGreen);
                y += line + 2;
            }
        }
        const auto lines = wrap(text, l.x + l.w - 12 - text_x);
        // Longer than the room left: shown a line further on at a time (the user's ask: the
        // descriptions didn't fit), held at the start and the end, then from the start again.
        const int fits = std::max(1, (l.y + l.h - 4 - y) / (line + 2));
        if (item->source != desc_item_) {
            desc_item_ = item->source;
            desc_since_ = view.ms;
        }
        // (The user, 2026-11-27: "on build and buy description scrolling can we make that smooth? its like showing
        // line by line currently". The same pace, a line's height in 1.3 s, moved a pixel at a time: the lines
        // drawn where they have got to and cut to the rows of the room they have, the letters' sprites drawn in
        // part at its top and bottom. TS_DESC_SCROLL_OLD=1: a line at a time, as before.)
        static const bool scroll_old = std::getenv("TS_DESC_SCROLL_OLD") != nullptr;
        const int step = line + 2;
        const int more = int(lines.size()) - fits;
        int offset = 0;   // how far the words have moved up, in pixels
        if (more > 0) {
            constexpr int kHold = 2500, kStep = 1300;
            const int cycle = kHold * 2 + more * kStep;
            static const char *const t_forced = std::getenv("TS_DESC_T");   // debug: the moment of the cycle, for a still picture
            const int t = (t_forced ? std::atoi(t_forced) : std::max(0, view.ms - desc_since_)) % cycle;
            if (t >= kHold)
                offset = scroll_old ? std::min(more, (t - kHold) / kStep + 1) * step
                                    : int(std::min<long long>(static_cast<long long>(more) * step, static_cast<long long>(t - kHold) * step / kStep));
        }
        const int top = y, bottom = y + fits * step;
        const size_t mark = out.cmds.size();
        for (size_t i = 0; i < lines.size(); i++) {
            const int at = top + int(i) * step - offset;
            if (at + step > top && at < bottom)
                font.draw(out, text_x, at, lines[i], kDim);
        }
        // What was just drawn, cut to the room's rows (a sprite's part is drawn at its place plus the part's own
        // offset: rows off its top move the part down, rows off its bottom shorten it).
        size_t kept = mark;
        for (size_t i = mark; i < out.cmds.size(); i++) {
            DrawCmd c = out.cmds[i];
            if (c.kind == DrawKind::Sprite) {
                const int y0 = c.y + c.src_y, y1 = y0 + c.src_h;
                if (y1 <= top || y0 >= bottom)
                    continue;
                if (y0 < top) {
                    c.src_y += top - y0;
                    c.src_h -= top - y0;
                }
                if (y1 > bottom)
                    c.src_h -= y1 - bottom;
                if (c.src_h <= 0)
                    continue;
            }
            out.cmds[kept++] = c;
        }
        out.cmds.resize(kept);
    }
}

} // namespace ts
