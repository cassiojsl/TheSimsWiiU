// Options > Controls > Controls guide (the user's, 2026-11-27; ours, the original has none): two pages over the game,
// in the game's box. The first a drawing of the Vita with each button's job in live mode, lines out to its words (as
// the user's example, another game's controls screen); the second a picture of the live screen with the parts a finger
// uses outlined and lines out to what they do. Under them "Page n / 2" and a Close button in the game's style. The words
// are the game's hint lines' (already in every language), split by button, and a few of our own.
#pragma once

#include <algorithm>
#include <functional>
#include <string>

#include "render/draw_list.h"

namespace ts {

class ControlsGuide {
public:
    static constexpr int kPages = 2;
    bool open = false;
    int page = 0;
    // The Vita's drawing for page 1: white lines on clear (assets/ui_remaster/vita_layout.bmp, from Wikimedia
    // Commons' PSV_Layout.svg by Tokyoship, CC BY 3.0, its wordmarks taken out), shown at its own size.
    const Image *drawing = nullptr;
    // The live screen for page 2 (assets/ui_remaster/guide_live.bmp: the Goths' lot on the Vita, at half size).
    const Image *screenshot = nullptr;
    // The game's button (its WinBtn, as the message boxes') at w x h, state 0-3: the Close button.
    std::function<const Image *(int state, int w, int h)> button_art;
    void show()
    {
        open = true;
        page = 0;
    }
    void close() { open = false; }
    void turn(int d) { page = std::clamp(page + d, 0, kPages - 1); }
    // A tap or click at (x, y) on a screen of w x h: Close closes, either side of the page line turns the page.
    void tap(float x, float y, int w, int h);
    void draw(DrawList &out, int w, int h) const;
};

} // namespace ts
