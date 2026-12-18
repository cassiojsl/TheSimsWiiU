// The Vita's buttons (the Wii U GamePad's in a Wii U build) as small pictures, drawn here (no console artwork): black
// buttons with white symbols, like the console's own, and text with them inline.
// A button goes in a string as a tag:
//
//   {cross} {circle} {square} {triangle}   the face buttons
//   {l} {r} {start} {select}               shoulder buttons, Start, Select
//   {dpad} {up} {down} {left} {right}      the D-pad (the direction meant in white)
//   {updown} {leftright}
//   {lstick} {rstick}                      the sticks
//
// "{cross} interact   {updown} zoom" draws the pictures in place of the tags;
// anything else in braces is drawn as written.
#pragma once

#include <cstdint>
#include <string>

#include "render/draw_list.h"

namespace ts {

// A rounded box `w` x `h` in `fill` with a one-pixel `edge` (0xAABBGGRR), smooth
// corners: the pie menu's choices, as the game draws them. Made once per size and colour.
const Image &rounded_box(int w, int h, uint32_t fill, uint32_t edge);
// A soft dark disc of radius `r`, darkest (`alpha`) in the middle, clear at the edge:
// the shadow behind the pie menu's head.
const Image &soft_disc(int r, uint8_t alpha, uint32_t rgb = 0x080808u);
// A chevron `w` x `h` pointing right (or left), `thick` pixels wide, in `colour`: the
// pickers' Previous and Next arrows, as the original's outfit and pet dialogs draw them.
const Image &chevron(int w, int h, int thick, bool right, uint32_t colour);
// A filled triangle `w` x `h` pointing right (or left), `fill` inside an `edge` outline about a
// pixel and a half thick, its edges smoothed: the panel's page arrows (no colour-keyed fringe).
const Image &page_arrow(int w, int h, bool right, uint32_t fill, uint32_t edge);
// Buy and build mode's own tools (ours: the original has neither), `size` x `size` in `colour`: 0 the
// eyedropper (a pipette, its tip bottom left), 1 the search's magnifying glass, 2 a cross (its bar's), 3 a funnel
// (the catalogue's sort by room).
const Image &tool_icon(int which, int size, uint32_t colour);
// The same pointing down (or up), w x h: a list's scroll bar arrows.
const Image &page_arrow_v(int w, int h, bool down, uint32_t fill, uint32_t edge);

// Width of `text` with its tags drawn as pictures, in pixels.
int rich_width(const std::string &text);
int rich_width(const std::string &text, const class Font &font);

// `text` made to fit `max_w` where it can: the runs of spaces between its parts narrowed a space at a
// time (a hint line in a longer language than English: ui/lang.h).
std::string fit_rich(const std::string &text, int max_w);

// Draws `text` with its top-left at (x, y) (as Font::draw, one line), the tags as
// button pictures centred on the line; the words in `color`.
void draw_rich(DrawList &out, int x, int y, const std::string &text, uint32_t color);
// The same in another font (a language's own: the first start's words in the language pointed at).
void draw_rich(DrawList &out, int x, int y, const std::string &text, uint32_t color, const class Font &font);

} // namespace ts
