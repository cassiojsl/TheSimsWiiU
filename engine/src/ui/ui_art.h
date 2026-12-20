// The game's own interface pictures from UIGraphics/UIGraphics.far: the control
// panel's buttons (live, buy and build mode, options, ...). Each is a strip of
// states side by side (normal, highlighted, pressed, disabled); magenta is clear.
#pragma once

#include <map>
#include <string>
#include <tuple>
#include <vector>

#include "files/chunks.h"
#include "files/far.h"

namespace ts {

// `src` resized to w x h (bicubic, clear pixels don't bleed into the edges).
Image resample_image(const Image &src, int w, int h);
// `src` at half its size: each 2 x 2 averaged by its opacity, in whole numbers (the bicubic's
// floating point cost the Vita 4 s for a neighbourhood's houses).
Image halve_image(const Image &src);

// A button picture stretched to w x h: its ends keep their shape, its middle stretches.
Image fit_image(const Image &src, int w, int h);

class UiArt {
public:
    // `game`: the install folder (its UIGraphics folder is read).
    explicit UiArt(const std::string &game) : game_(game) {}
    UiArt(const UiArt &) = delete;   // (recent_ points into sized_)
    UiArt &operator=(const UiArt &) = delete;
    // A folder of remastered copies, used instead of the game's where present: a
    // button's state s (1-4) as "<its file's name>_<s>.bmp" (32-bit with alpha, any
    // size), e.g. "people_1.bmp" for the live mode button. Never shipped: made from the
    // owner's own copy of the game.
    std::string remaster_dir;

    // A button's states, cut from `name` (as in the archive, e.g. "cpanel/buttons/people.bmp"),
    // `states` of them side by side; empty if the picture can't be read.
    const std::vector<Image> &button(const std::string &name, int states = 4);
    // One state of a button scaled (bicubic) to `size` pixels high, its width in
    // proportion: so buttons drawn at different sizes line up. Null if unreadable.
    const Image *button_sized(const std::string &name, int state, int size, int states = 4);
    const Image *button_sized(const char *name, int state, int size, int states = 4);   // (a literal: no string made)
    // One state stretched to w x h (the dialogs' buttons, as wide as their words).
    const Image *button_fit(const std::string &name, int state, int w, int h, int states = 4);

    // One of the game's mouse cursors (UIGraphics/Shared/cursors/<name>.cur: Windows cursors,
    // 32 x 32, 1 or 4 bits with a mask), with its hot spot; null if unreadable.
    struct Cursor {
        Image image;
        int hot_x = 0, hot_y = 0;
        int tries = 0, wait = 0;   // (reads tried, and calls since the last: one not read is tried again)
    };
    const Cursor *cursor(const std::string &name);
    // Every cursor of the archive read now (at the start, the card free): asked for first on a lot, with its
    // files open, their reads failed on the Wii U and the pointer stayed a cross or the arrow. Returns how many.
    int preload_cursors();

    // A picture let go (read again when next asked for), with its sized and fitted copies: for
    // the big ones only shown now and then (a neighbourhood's background).
    void forget(const std::string &name);

private:
    std::string game_;
    bool opened_ = false;
    FarArchive far_;
    std::map<std::string, std::vector<Image>> buttons_;
    std::map<std::tuple<std::string, int, int>, Image> sized_;
    // button_sized's last answers, found by comparing the name (no string or tuple made for a look-up: the mode
    // buttons ask ~27 times a frame, 0.29 ms of each on the Vita, 2026-11-17). Emptied when sized_ loses one.
    struct SizedRecent {
        const std::string *name;   // sized_'s key's
        int state, size;
        const Image *image;        // null: unreadable
    };
    std::vector<SizedRecent> recent_;
    const Image *button_sized_made(const std::string &name, int state, int size, int states);   // from sized_, or made
    std::map<std::tuple<std::string, int, int, int>, Image> fitted_;
    std::map<std::string, Cursor> cursors_;
    bool read_entry(const std::string &name, std::vector<uint8_t> &bytes);
};

} // namespace ts
