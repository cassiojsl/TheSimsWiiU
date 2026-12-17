// A lot as saved in House##.iff: architecture plus the objects placed on it.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "files/lot_chunks.h"

namespace ts {

constexpr int kLotArraySize = 64;   // lot arrays are always 64x64; the lot uses the top-left size x size
constexpr int kLotLevels = 2;
constexpr uint16_t kFloorPool = 65535;
constexpr uint16_t kFloorWater = 65534;
// Floor and wall ids from kCustomStyle up are entries of the lot's own
// FLRm/WALm maps (.flr/.wll files), in order.
constexpr uint16_t kCustomStyle = 0x8000;
// One terrain altitude step, in tiles: fitted to the Legacy Collection's far view of the
// Goths' lot (the lot's height on screen against its width: 0.541 there, 0.537-0.545 at
// 0.15-0.18 here), 2026-10-26.
constexpr float kAltitudeStep = 0.16f;

// Wall segment flags for a tile (the edges of its diamond, plus diagonals).
enum WallSegment : uint8_t {
    WallTopLeft = 1,
    WallTopRight = 2,
    WallBottomRight = 4,
    WallBottomLeft = 8,
    WallHorizontalDiag = 16,
    WallVerticalDiag = 32,
};

struct WallTile {
    uint8_t segments = 0;
    uint16_t top_left_style = 0, top_right_style = 0;
    uint16_t top_left_pattern = 0, top_right_pattern = 0;
    uint16_t bottom_left_pattern = 0, bottom_right_pattern = 0;
};

// Indices into an object's 72 SimAntics object-data fields (VMStackObjectVariable).
enum ObjectData : int {
    ObjGraphic = 0,
    ObjDirection = 1,
    ObjContainerId = 2,
    ObjSlotNumber = 3,
    ObjObjectId = 11,
    ObjParentId = 26,
    ObjBirthYear = 45,
    ObjBirthMonth = 46,
    ObjBirthDay = 47,
    ObjDataCount = 72,
};

struct LotObject {
    uint16_t id = 0;            // instance id
    uint32_t guid = 0;
    std::string type_name;      // from objt
    int x = -1, y = -1, level = 0;   // tile, or -1 when not on the lot (held, in a container, ...)
    float off_x = 0, off_y = 0;      // off its tile's middle, in tiles (one placed where a Sim stands: a child's stool)
    // Drawn just here instead (lot space, z with the ground in, as a Sim's): a thing a Sim holds,
    // at its hand. (Sims aren't among the objects, so their hands can't be slots.)
    bool free = false;
    float fx = 0, fy = 0, fz = 0;
    // In the player's hand (buy or build mode's preview): drawn where it would go, never hidden by
    // the cutaway (a door held over a cut wall vanished, the 2026-11-02 report).
    bool in_hand = false;
    int16_t data[ObjDataCount] = {};
    uint64_t dynamic_sprites = 0;   // which of its dynamic sprites show (set by the running game)
    uint64_t dynamic_sprites_old = 0;   // the same as read before 2026-11-06 (16 a file entry), for old saves
    // Its saved state, when its ObjM record could be decoded (files/objm.h).
    bool restored = false;
    std::vector<int16_t> attributes;
    bool person = false;
    float motives[16] = {};            // a person's needs
    std::vector<int16_t> person_data;  // a person's person data
    // Its relationships to other objects on the lot (by instance id): the phone line knows its phones.
    std::vector<std::pair<uint16_t, std::vector<int16_t>>> relationships;
    // The saved values before its object data in ObjM (attributes, its
    // thread, ...: the layout is still being worked out), and after it up to the next record.
    std::vector<int16_t> before, after;

    int direction() const { return data[ObjDirection]; }   // 0-7, north = 0, clockwise
    int graphic() const { return data[ObjGraphic]; }
    uint16_t container() const { return uint16_t(data[ObjContainerId]); }
};

struct Lot {
    int size = 0;
    bool exported = false;   // the file is a family file's (an EXPi chunk): the exe runs every object's "import lot" tree at its loading
    Simi simi;
    Hous hous;
    std::vector<StyleEntry> floor_styles, wall_styles;   // lot-local ids -> style files
    // Indexed [level][x + y * 64]. Floor patterns: 0 = none, otherwise a
    // global floor id, or kFloorPool / kFloorWater.
    std::vector<uint16_t> floors[kLotLevels];
    std::vector<WallTile> walls[kLotLevels];
    // Per tile (x + y * 64), each storey: Arry 8 / 108 "flags". Bit 0x20: not the lot's own ground
    // (the road and pavement), left out of the lot's value (as the original).
    std::vector<uint8_t> tile_flags[kLotLevels];
    // Whether the player may build on or furnish a tile (the exe's test with its callers'
    // bounds): one of the lot's inner tiles, 1 to size - 2, and not marked 0x20 in the ground's
    // flags: the margin round each lot, set when the lot was designed (the Goths': tiles 8-43 by
    // 5-40 of 52, the street side the widest). The one array for both storeys, as the exe reads
    // it. `anywhere`: the move_objects cheat, which lifts the mark but not the bounds.
    bool user_tile(int x, int y, bool anywhere = false) const
    {
        if (x < 1 || y < 1 || x > size - 2 || y > size - 2)
            return false;
        return anywhere || tile_flags[0].empty() || !(tile_flags[0][size_t(x) + size_t(y) * kLotArraySize] & 0x20);
    }
    // Per tile (x + y * 64): the grass, a signed byte: 127 full, -128 fully worn (Arry 6,
    // "grass"; the beach lots' sand is -128 everywhere, the mountain lots' snow 127).
    std::vector<uint8_t> grass;
    // Per tile (x + y * 64): 1 on the dry ring round a pool (the pool grid's 16: the exe marks a
    // pool's neighbours after the Pool Tool). Ring tiles can't be reshaped, refuse objects that need terrain
    // without the on-floor flag, and refuse the Water Tool. Empty: none.
    std::vector<uint8_t> pool_ring;
    bool ring_at(int x, int y) const
    {
        return !pool_ring.empty() && x >= 0 && y >= 0 && x < 64 && y < 64 && pool_ring[size_t(x) + size_t(y) * 64] != 0;
    }
    // The house number (game global 10): the ground's colours go by it (ground_style()).
    int house() const { return simi.globals.size() > 10 ? int(simi.globals[10]) : 0; }
    // Terrain: the height of each tile corner, (kLotArraySize + 1)^2 of them;
    // corner (cx, cy) is the point (cx - 0.5, cy - 0.5). In altitude steps.
    std::vector<uint8_t> altitude;
    std::vector<LotObject> objects;
    std::vector<std::string> warnings;

    uint16_t floor(int x, int y, int level) const { return floors[level][x + y * kLotArraySize]; }
    const WallTile &wall(int x, int y, int level) const { return walls[level][x + y * kLotArraySize]; }
    // The .flr / .wll file of a custom floor or wall pattern, null for global ones.
    const std::string *custom_floor(uint16_t pattern) const;
    const std::string *custom_wall(uint16_t pattern) const;
    // Ground height in tiles at a point in lot space, between the corners
    // around it (0 when the terrain is off; see kAltitudeStep).
    float ground(float x, float y) const;
    bool terrain = true;    // draw the relief (TS_FLAT=1 or a picture's mini lot: flat)
};

bool load_lot(const uint8_t *data, size_t size, Lot &out, std::string &error);

} // namespace ts
