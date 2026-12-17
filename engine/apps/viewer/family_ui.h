// The original's family screens, in its art (UIGraphics/Nbhd): SELECT A FAMILY (the families
// with no house: create, delete, move one in), CREATE A FAMILY (the last name and up to
// eight Sims) and CREATE A SIM (name, age, sex, skin, head, body, personality, bio).
// 800 x 600 as the game drew them, scaled to fit the screen. Mouse, touch, the pad's
// buttons and its sticks all work them; the viewer supplies the pictures and the Sims.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "render/draw_list.h"
#include "ui/lang.h"
#include "world/create_sim.h"

namespace ts {

class FamilyUi {
public:
    enum class Screen { None, Pick, Family, Sim };
    Screen screen() const { return screen_; }
    bool open() const { return screen_ != Screen::None; }

    // A family in SELECT A FAMILY.
    struct Row {
        int16_t id = 0;
        std::string name;
        int funds = 0, friends = 0;
        std::vector<uint32_t> members;   // GUIDs, for their faces
        int coins = 0;                   // their MagiCoins (shown on Magic Town's screen)
    };
    // Magic Town's SELECT A FAMILY: its own background (Nbhd/PickBkgMagic.bmp: the simoleon, smiley and magic hat)
    // and a third column, the family's MagiCoins, the other two moved left (the original's, captured 2026-11-20).
    bool magic = false;
    void open_pick(std::vector<Row> families);
    void set_families(std::vector<Row> families);   // after one was made or deleted
    void close()
    {
        stop_typing();
        screen_ = Screen::None;
    }
    // A question of the game's over whatever is shown (the neighbourhood too): `yes` runs on
    // Yes (or OK).
    void ask(const std::string &title, const std::string &message, std::function<void()> yes, bool yes_no = true,
             std::function<void()> no = nullptr)
    {
        question(title, message, std::move(yes), yes_no, std::move(no));
    }
    // A choice between two named answers (the Rezone dialog's Residential and Community); Circle neither.
    void choose(const std::string &title, const std::string &message, const std::string &a, std::function<void()> on_a,
                const std::string &b, std::function<void()> on_b)
    {
        question(title, message, std::move(on_a), true, std::move(on_b));
        ask_.labels[0] = tr(a);
        ask_.labels[1] = tr(b);
        ask_.choice = true;
    }
    // A choice among named rows with the game's radio buttons, then OK and Cancel (the exe's
    // Rezone dialog: the first row chosen to begin with). `ok` gets the row.
    void pick(const std::string &title, const std::string &message, std::vector<std::string> rows, std::function<void(int)> ok)
    {
        question(title, message, nullptr, true, nullptr);
        ask_.labels[0] = tr("OK");
        ask_.labels[1] = tr("Cancel");
        for (std::string &r : rows)
            r = tr(r);
        ask_.radio = std::move(rows);
        ask_.picked = std::move(ok);
    }
    // A notice with one button of its own name (a transfer under way and its Cancel): `pressed`
    // runs on it. Its words can change while it is up (the progress), and it can be taken down.
    void notice(const std::string &title, const std::string &message, const std::string &button, std::function<void()> pressed)
    {
        question(title, message, std::move(pressed), false, nullptr);
        ask_.labels[0] = tr(button);
    }
    void set_message(const std::string &message)
    {
        if (ask_.shown)
            ask_.message = tr(message);
    }
    void dismiss() { ask_ = Ask(); }
    bool asking() const { return ask_.shown; }
    void answer_for_test(int which) { answer(which); }   // (debug: a question answered without a press, TS_NBHD_EVICT_YES)
    // Takes the input: a screen, or a question, is up.
    bool active() const { return open() || ask_.shown; }

    // What the player asked for, taken by the viewer (once).
    enum class Event { None, Closed, MoveIn, Delete, Create };
    Event take_event();
    int16_t event_family = 0;              // MoveIn, Delete
    std::string new_name;                  // Create: the last name
    std::vector<SimChoice> new_sims;       // and its Sims

    // From the viewer.
    // A picture of the game's (UIGraphics path), frame `state` of `states` side by side (or
    // stacked with `vertical`), scaled to w x h (0: its own size times the screen's scale).
    std::function<const Image *(const std::string &art, int state, int states, bool vertical, int w, int h)> art;
    // The message boxes' button (the game's WinBtn) at w x h, state 0-3.
    std::function<const Image *(int state, int w, int h)> button_art;
    std::function<void()> busy;   // before something slow: the loading picture
    // A family member's face (the game's portrait) at `height` pixels, null if none.
    std::function<const Image *(uint32_t guid, int height)> face;
    // A Sim as chosen, standing, its feet at (cx, feet_y), `height` pixels tall, turned by
    // `facing` (0-8, 3 towards us); false if it can't be drawn.
    std::function<bool(DrawList &out, const SimChoice &sim, float cx, float feet_y, float height, float facing)> draw_sim;
    // A Sim being made, as the game's portrait: the head, `size` pixels square; null until drawn.
    std::function<const Image *(const SimChoice &sim, int size)> choice_face;
    // The heads and bodies there are for an age, sex and skin.
    std::function<CasParts(bool child, bool female, int skin)> parts;
    // The game's text (UIText STR# table, index); English if missing.
    std::function<std::string(int table, int index, const char *english)> text;
    std::function<void(const char *event)> sound;
    // Typing into a field starts and stops (the Vita's keyboard comes up).
    std::function<void(bool on)> text_input;
    bool replace_typed = false;   // the Vita's keyboard sends the whole text when it closes

    // Input. Screen pixels for the pointer; the pad by button.
    void pointer_move(float x, float y);
    void pointer_down(float x, float y);
    void pointer_drag(float dx, float dy);
    void pointer_up(float x, float y, bool tap);
    enum class Pad { Up, Down, Left, Right, Cross, Circle, Square, Triangle, L, R, Start };
    void pad(Pad b);
    void stick(float rx, float dt);   // the right stick turns the Sim being made
    void typed(const std::string &text);
    void backspace();
    void enter_key();
    bool typing() const { return field_ != Field::None; }

    void update(float dt);
    // The Vita's keyboard closed with its text (typed): its confirming press is on its way to
    // the pad, where it would open the field again (the user's "keyboard a second time").
    float cross_block_ = 0;
    // `pad_focus`: the pad's pointed control is outlined.
    void draw(DrawList &out, int w, int h, bool pad_focus);
    // The hints line for the pad.
    std::string hints() const;
    const char *hint_words() const;   // (hints() in English)
    // Debug shots: a tap on a control (ids as in family_ui.cpp), as a finger would.
    void tap(int id);

private:
    // A control, in the game's 800 x 600.
    struct Control {
        int id;
        int x, y, w, h;
    };
    std::vector<Control> controls() const;
    int control_at(float sx, float sy) const;
    void activate(int id);
    void move_focus(int dx, int dy);
    void to_screen(float x, float y, float &sx, float &sy) const;
    void to_game(float sx, float sy, float &x, float &y) const;

    // The family being made, the Sim being made.
    void start_family();
    void start_sim(int edit);
    void refresh_parts();
    int points_left() const;
    void finish_sim();
    void finish_family();
    void delete_sim();

    // A question over the screen (yes / no, or OK alone).
    struct Ask {
        bool shown = false;
        std::string title, message;
        bool yes_no = true;
        int pointed = 0;
        std::function<void()> yes, no;
        std::string labels[2];   // a choice's answers (empty: Yes and No, or OK)
        bool choice = false;     // Circle answers neither
        std::vector<std::string> radio;   // rows to pick one of (pick())
        int selected = 0;
        std::function<void(int)> picked;
    };
    // The radio rows' place: the first row's left and top, a row's height (screen pixels).
    void ask_radio_rows(int &x0, int &y0, int &row_h) const;
    int ask_radio_at(float sx, float sy) const;
    Ask ask_;
    void question(const std::string &title, const std::string &message, std::function<void()> yes, bool yes_no = true,
                  std::function<void()> no = nullptr);
    // The question answered: Yes (0) or No (1). Its callback is taken out first: it may ask another.
    void answer(int which);
    int ask_button_at(float sx, float sy) const;
    void ask_boxes(int &bx, int &by, int &bw, int &bh, int &btn_w, int &btn_h, int &btn_y, int &btn_x0) const;

    enum class Field { None, LastName, FirstName, Bio };
    Field field_ = Field::None;
    std::string &field_text();
    void start_typing(Field f);
    void stop_typing();

    Screen screen_ = Screen::None;
    Event event_ = Event::None;
    std::vector<Row> rows_;
    int row_ = -1, row_scroll_ = 0;
    std::string last_name_;
    std::vector<SimChoice> sims_;
    int member_ = -1;           // the Sim chosen in CREATE A FAMILY
    SimChoice sim_;             // the one being made
    int editing_ = -1;          // its place in the family, -1 new
    CasParts parts_;
    int head_ = 0, body_ = 0;
    float facing_ = 3;          // the turning Sim (3 faces us)
    float swivel_ = 0;          // the show-off turn's time
    float turn_offset_ = 0;     // what the stick or a drag added to it
    float turn_ = 0;            // touch or mouse turning it, per pixel dragged
    bool dragging_sim_ = false;
    float press_x_ = 0, press_y_ = 0;
    int pressed_ = -1, hovered_ = -1, focus_ = -1;
    float blink_ = 0;
    int screen_w_ = 960, screen_h_ = 544;
    float scale_ = 1, left_ = 0, top_ = 0;
};

} // namespace ts
