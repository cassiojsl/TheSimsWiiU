// Footprints in sixteenths of a tile, as the exe works them out: an object's is a
// square of its definition's tile width (16 when 0) round its place, each side pulled in by a
// nibble of its footprint mask, the nibbles turned with the object's direction; a Sim's is 6 wide
// (a fixed width), each side pulled in by a nibble of person data 73, the routing footprint the
// game's code sets before particular walks (generic call 15 writes person data 72, the walk copies
// it to 73: the crib's "Route and pick up baby" sets 0x6004 so the Sim stands against it). Used by
// buy mode's placement, the walk's collision tests and the route planner.
#pragma once

#include <cstdlib>

#include "vm/vm.h"

namespace ts::vm {

struct Footprint {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;   // half-open: [x0, x1) x [y0, y1)
    bool overlaps(const Footprint &o) const { return o.x0 < x1 && x0 < o.x1 && o.y0 < y1 && y0 < o.y1; }
    bool contains(int x, int y) const { return x0 <= x && x < x1 && y0 <= y && y < y1; }
};

// The four nibbles of `mask` as insets of a box's west, north, east and south sides, turned with
// `direction` (0-7, north 0): the exe's order.
inline void inset_by_mask(Footprint &f, uint16_t mask, int direction)
{
    if (mask == 0)
        return;
    const int inset[4] = { mask & 0xf, (mask >> 4) & 0xf, (mask >> 8) & 0xf, (mask >> 12) & 0xf };
    const int turn = ((8 - (direction & 6)) / 2) & 3;
    f.x0 += inset[turn & 3];
    f.y1 -= inset[(turn + 1) & 3];
    f.x1 -= inset[(turn + 2) & 3];
    f.y0 += inset[(turn + 3) & 3];
}

// An object's footprint were it at (x16, y16) facing `direction`.
inline Footprint footprint(const Entity &e, int16_t x16, int16_t y16, int direction)
{
    int width = e.info ? int16_t(e.info->objd.get(Objd::TileWidth)) : 0;
    if (width == 0)
        width = 16;
    const int half = width / 2;
    Footprint f{ x16 - half, y16 - half, x16 + half, y16 + half };
    inset_by_mask(f, e.info ? e.info->objd.get(Objd::FootprintMask) : 0, direction);
    return f;
}

constexpr int kPersonHalf = 3;   // half of the exe's 6: a Sim's box, 3/16 either way

// A Sim's box were it at (x16, y16): 3 either way, less the insets of person data 73 (the exe
// applies them only when the Sim faces a cardinal direction). An object (not a person) gets its
// footprint. A side pulled in past the other collapses to a line there.
inline Footprint person_box(const Entity &sim, int x16, int y16)
{
    if (!sim.person)
        return footprint(sim, int16_t(x16), int16_t(y16), sim.direction);
    Footprint f{ x16 - kPersonHalf, y16 - kPersonHalf, x16 + kPersonHalf, y16 + kPersonHalf };
    static const bool insets_off = std::getenv("TS_FOOTPRINT_OLD") != nullptr;   // debug: the plain box, as before 2026-11-06
    if (!insets_off && sim.person_data.size() > 73 && sim.person_data[73] != 0 && (sim.direction & 1) == 0)
        inset_by_mask(f, uint16_t(sim.person_data[73]), sim.direction);
    if (f.x1 < f.x0)
        f.x0 = f.x1 = (f.x0 + f.x1) / 2;
    if (f.y1 < f.y0)
        f.y0 = f.y1 = (f.y0 + f.y1) / 2;
    return f;
}

} // namespace ts::vm
