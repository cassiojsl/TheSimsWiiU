/*
 * A lot of the Vita's written as the PC game's family file (see fam_export.h).
 *
 * The house: the lot's own file with its "objects" grids, its object types (objt) and its objects
 * (ObjM) made from the lot as the engine has it; the family: EXPi, FAMI, FAMs, CTSS 1000, each
 * Sim's uChr, CTSS and CTSS 2000+id, the neighbour table (NBRS 1, the family's records at their
 * slots) and their inventories (FINV 2). Each object's record follows the exe's layout
 * (for each kind of object: files/objm.h); what the engine keeps no track of (a multitile
 * part's or a portal's own fields, a Sim's routing details) is the lot file's record's when it has
 * one for that object, else zeros.
 */
#include "vm/fam_export.h"
#include "core/endian.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>

#include "files/chunks.h"
#include "files/content.h"
#include "files/iff.h"
#include "files/iff_write.h"
#include "files/lot_chunks.h"
#include "files/objm.h"
#include "ui/ui_art.h"
#include "vm/vm.h"
#include "world/characters.h"
#include "world/fam_file.h"
#include "world/neighborhood.h"

namespace ts {
namespace vm {

namespace {

constexpr uint32_t kObjmVersion = 0x49;   // the PC game's saves (Legacy Collection)

// An objt entry, every field (lot_chunks' reader keeps fewer).
struct ObjtRaw {
    uint32_t guid = 0;
    uint16_t u[4] = {};
    uint16_t type_id = 0, objd_type = 0;
    std::string name;
};

std::vector<ObjtRaw> read_objt_raw(const uint8_t *p, size_t n)
{
    std::vector<ObjtRaw> out;
    if (n < 12)
        return out;
    const int32_t version = int32_t(ts::load_le32(p + 4));
    size_t r = 12;
    while (r + 4 <= n) {
        ObjtRaw e;
        e.guid = ts::load_le32(p + r);
        r += 4;
        if (e.guid != 0) {
            if (r + 12 > n)
                break;
            for (uint16_t &v : e.u) {
                v = ts::load_le16(p + r);
                r += 2;
            }
            e.type_id = ts::load_le16(p + r);
            e.objd_type = ts::load_le16(p + r + 2);
            r += 4;
            while (r < n && p[r])
                e.name += char(p[r++]);
            r++;
            if (e.name.size() % 2 == 0)
                r++;
            if (version > 2)
                r += 4;
        }
        out.push_back(std::move(e));
    }
    return out;
}

std::vector<uint8_t> write_objt_raw(const std::vector<ObjtRaw> &entries)
{
    std::vector<uint8_t> o;
    auto u32 = [&](uint32_t v) {
        for (int i = 0; i < 4; i++)
            o.push_back(uint8_t(v >> (8 * i)));
    };
    auto u16 = [&](uint16_t v) {
        o.push_back(uint8_t(v));
        o.push_back(uint8_t(v >> 8));
    };
    u32(0);
    u32(2);   // (version 2: no trailing word; the PC game reads them, its own Burbs and Kats are so)
    o.insert(o.end(), { 't', 'j', 'b', 'o' });
    for (const ObjtRaw &e : entries) {
        u32(e.guid);
        if (!e.guid)
            continue;
        for (uint16_t v : e.u)
            u16(v);
        u16(e.type_id);
        u16(e.objd_type);
        o.insert(o.end(), e.name.begin(), e.name.end());
        o.push_back(0);
        if (e.name.size() % 2 == 0)
            o.push_back(0);
    }
    // The end: a GUID of 0. The exe reads entries until it meets one; without it
    // it read on past the chunk, took what followed for objects it hadn't got ("Missing Objects!")
    // and hung on their names (the PC game, 2026-11-12).
    u32(0);
    return o;
}

// A record's fields cut into its parts (the exe's order), so that some can be kept from the lot
// file's record and the rest made from the engine's object.
struct RecordParts {
    std::vector<ObjmToken> multitile, portal, person;
    int slots = -1, sprites = -1;   // its slot and dynamic sprite counts (-1: not read)
    bool ok = false;
};

RecordParts split_record(const std::vector<ObjmToken> &t, uint32_t version, int objd_type, bool multitile)
{
    RecordParts out;
    size_t i = 0;
    auto take = [&](size_t n) {   // (a count past the end, a garbage one in a version read wrong: no wrap round)
        if (i > t.size() || n > t.size() - i) {
            i = t.size() + 1;
            return false;
        }
        i += n;
        return true;
    };
    auto value = [&]() -> int64_t { return i < t.size() ? t[i].value : 0; };
    if (!take(4 + 2) || (version > 0x18 && !take(1)) || !take(1) || (version == 0x37 && !take(1)))
        return out;
    const int64_t attrs = value();
    if (!take(1 + size_t(attrs)) || !take(8 + 73))
        return out;
    const int64_t frames = value();
    if (!take(2))
        return out;
    for (int64_t f = 0; f < frames; f++) {
        if (!take(3))
            return out;
        const int64_t locals = value();
        if (!take(1))
            return out;
        const int64_t params = value();
        if (!take(1 + size_t(params) + size_t(locals) + 2))
            return out;
    }
    if (!take(1))
        return out;
    const int64_t rels = value();
    if (!take(1))
        return out;
    for (int64_t r = 0; r < rels; r++) {
        const int64_t present = value();
        if (!take(1))
            return out;
        if (!present)
            continue;
        if (!take(1))
            return out;
        const int64_t n = value();
        if (!take(1 + size_t(n)))
            return out;
    }
    const int64_t slots = value();
    if (!take(1 + 2 * size_t(slots)))
        return out;
    out.slots = int(slots);
    const int64_t sprites = value();
    if (!take(1 + size_t(sprites)))
        return out;
    out.sprites = int(sprites);
    if (multitile) {
        const size_t from = i;
        if (!take(2 + (version >= 0x3a ? 1 : 0) + (version >= 0x28 ? 3 : 0) + 1))
            return out;
        out.multitile.assign(t.begin() + long(from), t.begin() + long(i));
    }
    if (objd_type == 8) {
        const size_t from = i;
        const int64_t n = value();
        if (!take(1 + size_t(n)))
            return out;
        out.portal.assign(t.begin() + long(from), t.begin() + long(i));
    }
    if (objd_type == 2) {
        const size_t from = i;
        while (i < t.size() && t[i].kind != '|')
            i++;
        out.person.assign(t.begin() + long(from), t.begin() + long(i));
    }
    out.ok = true;
    return out;
}

// What the install's houses say of each kind of object: its objt fields (for kinds the lot's own
// file hasn't), and the counts the PC writes in its records whatever the object's state: its slots
// (every one, empty ones too: a doll house 2) and its dynamic sprites (all of them: a fridge 6, a
// bed 18). Fewer than the object has and the exe writes past its arrays (the PC game hung loading
// the first Vita export, 2026-11-12). Read once.
struct HouseLibrary {
    std::map<uint32_t, ObjtRaw> objt;
    std::map<uint32_t, int> slots, sprites;
};
const HouseLibrary &house_library(const Content &content)
{
    static HouseLibrary lib;
    static bool done = false;
    if (done)
        return lib;
    done = true;
    namespace fs = std::filesystem;
    std::error_code ec;
    for (fs::directory_iterator ud(fs::u8path(content.root()), ec), end; !ec && ud != end; ud.increment(ec)) {
        const std::string name = ud->path().filename().u8string();
        if (name.rfind("UserData", 0) != 0)
            continue;
        std::error_code e2;
        for (fs::directory_iterator h(ud->path() / "Houses", e2), hend; !e2 && h != hend; h.increment(e2)) {
            std::vector<uint8_t> bytes;
            if (!read_file(h->path().u8string(), bytes))
                continue;
            IffFile iff;
            std::string err;
            if (!parse_iff(bytes.data(), bytes.size(), iff, err))
                continue;
            std::vector<ObjtRaw> types;
            if (const IffChunk *c = iff.find("objt", 0))
                types = read_objt_raw(bytes.data() + c->offset, c->size);
            for (const ObjtRaw &e : types)
                if (e.guid && !lib.objt.count(e.guid))
                    lib.objt.emplace(e.guid, e);
            const IffChunk *m = iff.find("ObjM", 1);
            ObjmFull full;
            if (!m || !parse_objm_records(bytes.data() + m->offset, m->size, full, err))
                continue;
            for (size_t i = 0; i < full.records.size() && i < full.id_to_type.size(); i++) {
                const uint16_t type = full.id_to_type[i].second;
                if (type < 1 || type > types.size())
                    continue;
                const ObjtRaw &t = types[type - 1];
                if (lib.slots.count(t.guid))
                    continue;
                ObjmInstance inst;
                std::vector<ObjmToken> tokens;
                if (!decode_objm_instance(full, full.records[i], t.objd_type, t.name.empty(), inst, err, &tokens, t.guid))
                    continue;
                const RecordParts parts = split_record(tokens, full.version, t.objd_type, false);
                if (parts.slots >= 0 && parts.slots <= 64 && parts.sprites >= 0 && parts.sprites <= 64) {
                    lib.slots[t.guid] = parts.slots;
                    lib.sprites[t.guid] = parts.sprites;
                }
            }
        }
    }
    return lib;
}

Entity *lead_part(Entity *e)
{
    if (!e || e->group.empty())
        return e;
    // Only the parts of the same object: on its floor (as their level offsets put them). The
    // engine's group of a window on the ground floor had the one above it in too (the Goths'
    // windows 47/48 and 62/63, 2026-11-12), and the export gave the PC parts of two windows one lead.
    auto base_level = [](const Entity *p) { return p->level - int(int16_t(p->info ? p->info->objd.get(Objd::LevelOffset) : 0)); };
    std::vector<Entity *> same;
    for (Entity *part : e->group)
        if (part && part->info && base_level(part) == base_level(e))
            same.push_back(part);
    if (same.empty())
        return e;
    for (Entity *part : same)
        if (part->info->objd.get(Objd::MyLeadObject) != 0)
            return part;
    for (Entity *part : same)
        if (part->info->objd.get(Objd::SubIndex) == 0)
            return part;
    return same[0];
}

void put(std::vector<ObjmToken> &t, char kind, int64_t v) { t.push_back({ kind, v, {} }); }
void put_str(std::vector<ObjmToken> &t, const std::string &s, bool fields_follow) { t.push_back({ fields_follow ? 't' : 's', 0, s }); }
int64_t float_bits(float f)
{
    int32_t v;
    std::memcpy(&v, &f, 4);
    return v;
}

} // namespace

namespace {

// ---- The house itself as the lot stands now (2026-11-16) ----
// Till then the lot file's own grids went out untouched, so a house built or changed here reached
// the PC as its furniture on the file's ground. Now each tile whose walls, floor, ground, grass or
// water differ from the lot's file is written from the lot; a tile that doesn't keeps the file's
// own bytes (what the engine keeps no track of stays as it was, and a lot not built on gives the
// file's grids back to the byte). From the exe's house reader and writer
// and the PC's own files:
//   floors    Arry 11 / 111 (two bytes a tile) and, the same in one byte, 1 / 101: the game's own
//             pattern's number, or the number the lot's FLRm gives a pattern of a file's (.flr);
//             0 under a pool or the Water Tool's water
//   walls     Arry 12 / 112 (fourteen bytes: the segments, a byte kept, the two styles and the four
//             patterns, two bytes each) and 2 / 102 (eight: their low bytes); patterns of files'
//             (.wll) by the lot's WALm
//   altitude  Arry 0: a tile's four corners; grass Arry 6 and its "target grass" 7
//   Pool      Arry 9, Water 10: 255 none, else which of the tile's neighbours are water too (1 the
//             one at y - 1, 2 x - 1, 4 y + 1, 8 x + 1: the PC's 2271 pool tiles all so); the 16 some
//             pools have beside them is kept where the file has it, never made
//   flags     Arry 8 / 108: bit 8 where a column stands; "floorable", "seeded" and
//             "outside" (1, 2, 4) the PC works out again at every load (after the
//             house is read), "not editable" (0x20) is the lot's and stays
// FLRm / WALm: a pattern not in the file's map is added to it (ids 0 and 1, whichever the file
// has: an entry is the name, 1, the number and, in id 1, a 1, then a kind and colour the PC only
// goes by when the file is missing: 0 here). The PC reads the numbers through the map, so a new
// one is one not in use: 0x11f upwards, clear of the game's own patterns on the lot (the one-byte
// grids of an older file hold only the low byte; see StylesOut::file_id).
// TS_EXPORT_GRIDS_OLD=1: the file's own grids, as before.

std::string lower_name(std::string s)
{
    for (char &c : s)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// A lot's patterns of files' (its FLRm or WALm) on the way out: the lot's now against the file's.
struct StylesOut {
    const std::vector<StyleEntry> &file, &now;
    std::vector<int> in_file;                                // each of the lot's: its place in the file's, or -1
    std::set<uint8_t> taken;                                 // low bytes in use
    std::vector<std::pair<std::string, uint16_t>> added;     // name, number
    StylesOut(const std::vector<StyleEntry> &f, const std::vector<StyleEntry> &n) : file(f), now(n)
    {
        std::vector<std::string> names;
        for (const StyleEntry &e : f) {
            names.push_back(lower_name(e.name));
            taken.insert(e.id);
        }
        for (const StyleEntry &e : n) {
            const std::string name = lower_name(e.name);
            int at = -1;
            for (size_t i = 0; i < names.size() && at < 0; i++)
                if (names[i] == name)
                    at = int(i);
            in_file.push_back(at);
        }
    }
    static bool custom(uint16_t p, const std::vector<StyleEntry> &list)
    {
        return p >= kCustomStyle && p < kFloorWater && size_t(p - kCustomStyle) < list.size();
    }
    // The lot's pattern and the file's the same one.
    bool same(uint16_t n, uint16_t f) const
    {
        const bool cn = custom(n, now), cf = custom(f, file);
        if (cn != cf)
            return false;
        return cn ? in_file[size_t(n - kCustomStyle)] == int(f - kCustomStyle) : n == f;
    }
    // The number the file has for a pattern of the lot's (a new one where it has none); 0 none.
    uint16_t file_id(uint16_t p)
    {
        if (p < kCustomStyle)
            return p;
        if (!custom(p, now))
            return 0;
        const size_t i = size_t(p - kCustomStyle);
        if (in_file[i] >= 0) {
            const StyleEntry &e = file[size_t(in_file[i])];
            return uint16_t(e.id | e.high << 8);
        }
        const std::string name = lower_name(now[i].name);
        for (const auto &a : added)
            if (lower_name(a.first) == name)
                return a.second;
        // From 31 up: the exe puts a grid's number through the map only when it is 31 to 247 or 256 and up
        // for a wall's pattern, 30 to 254 or 256 and up for a floor;
        // the rest are the game's own. (0xfe and 0xfd, tried first, came out black and as
        // another wall's in the PC game, 2026-11-16.)
        for (int low = 31; low < 0xf0; low++)
            if (!taken.count(uint8_t(low))) {
                taken.insert(uint8_t(low));
                added.push_back({ now[i].name, uint16_t(0x100 | low) });
                return added.back().second;
            }
        return 0;
    }
};

struct HouseGrids {
    std::map<uint16_t, std::vector<uint8_t>> arrays;   // Arry id -> its bytes, those with a tile changed
    std::map<uint16_t, int> strides;
    std::map<std::pair<std::string, uint16_t>, std::vector<uint8_t>> maps;   // ("FLRm" | "WALm", id) -> the body, a pattern added
    int tiles = 0, styles = 0;
    std::vector<std::string> notes;
};

constexpr size_t kGridCells = size_t(kLotArraySize) * kLotArraySize;

void house_grids(Vm &vm, const std::vector<uint8_t> &base, const IffFile &iff, HouseGrids &out)
{
    Lot was;   // the lot's file, as the engine reads it
    std::string err;
    if (!load_lot(base.data(), base.size(), was, err)) {
        out.notes.push_back("the house's walls and floors are the lot's file's (it can't be read: " + err + ")");
        return;
    }
    const Lot &now = vm.lot;
    std::map<uint16_t, LotArray> file;
    for (const IffChunk &c : iff.chunks) {
        if (std::string(c.type) != "Arry")
            continue;
        LotArray a;
        std::string e;
        if (parse_arry(base.data() + c.offset, c.size, a, e) && a.width == kLotArraySize && a.height == kLotArraySize)
            file[c.id] = std::move(a);
    }
    std::set<uint16_t> dirty;
    // (Lot arrays are stored with x and y swapped: world/lot.cpp lot_cell.)
    auto at = [&](uint16_t id, int x, int y) {
        LotArray &a = file[id];
        return &a.data[(size_t(x) * size_t(a.width) + size_t(y)) * size_t(a.stride)];
    };
    auto has = [&](int id, int stride) {
        auto it = file.find(uint16_t(id));
        return it != file.end() && it->second.stride == stride;
    };
    auto diagonal = [](const WallTile &w) { return (w.segments & (WallHorizontalDiag | WallVerticalDiag)) != 0; };

    StylesOut floors(was.floor_styles, now.floor_styles), walls(was.wall_styles, now.wall_styles);
    // The game's own patterns on the lot: their numbers aren't for a new entry of the maps.
    for (int l = 0; l < kLotLevels; l++) {
        for (uint16_t f : now.floors[l])
            if (f && f < 256)
                floors.taken.insert(uint8_t(f));
        for (const WallTile &w : now.walls[l]) {
            for (uint16_t p : { w.bottom_left_pattern, w.bottom_right_pattern })
                if (p && p < 256)
                    walls.taken.insert(uint8_t(p));
            StylesOut &top = diagonal(w) ? floors : walls;
            for (uint16_t p : { w.top_left_pattern, diagonal(w) ? w.top_left_style : w.top_right_pattern })
                if (p && p < 256)
                    top.taken.insert(uint8_t(p));
        }
    }
    int wide_lost = 0;   // the game's patterns past 255 in a file of one-byte grids
    for (int l = 0; l < kLotLevels; l++) {
        const int b = l * 100;
        const bool f16 = has(b + 11, 2), f8 = has(b + 1, 1);
        if (now.floors[l].size() == kGridCells && was.floors[l].size() == kGridCells && (f16 || f8))
            for (int y = 0; y < kLotArraySize; y++)
                for (int x = 0; x < kLotArraySize; x++) {
                    const size_t i = size_t(x) + size_t(y) * kLotArraySize;
                    const uint16_t n = now.floors[l][i];
                    if (floors.same(n, was.floors[l][i]))
                        continue;
                    const uint16_t id = n >= kFloorWater ? uint16_t(0) : floors.file_id(n);   // (water: no floor under it)
                    if (f16) {
                        uint8_t *p = at(uint16_t(b + 11), x, y);
                        p[0] = uint8_t(id);
                        p[1] = uint8_t(id >> 8);
                        dirty.insert(uint16_t(b + 11));
                    }
                    if (f8) {
                        *at(uint16_t(b + 1), x, y) = uint8_t(id);
                        dirty.insert(uint16_t(b + 1));
                        if (!f16 && n < kCustomStyle && n > 255)
                            wide_lost++;
                    }
                    out.tiles++;
                }
        const bool w16 = has(b + 12, 14), w8 = has(b + 2, 8);
        if (now.walls[l].size() == kGridCells && was.walls[l].size() == kGridCells && (w16 || w8))
            for (int y = 0; y < kLotArraySize; y++)
                for (int x = 0; x < kLotArraySize; x++) {
                    const size_t i = size_t(x) + size_t(y) * kLotArraySize;
                    const WallTile &n = now.walls[l][i], &f = was.walls[l][i];
                    // (A diagonal's top-left pattern and style are its two half tiles' floors: world/lot.cpp.)
                    const bool diag = diagonal(n);
                    StylesOut &top = diag ? floors : walls;
                    const bool same = n.segments == f.segments && n.top_right_style == f.top_right_style &&
                                      (diag ? floors.same(n.top_left_style, f.top_left_style) : n.top_left_style == f.top_left_style) &&
                                      top.same(n.top_left_pattern, f.top_left_pattern) &&
                                      (diag ? n.top_right_pattern == f.top_right_pattern : walls.same(n.top_right_pattern, f.top_right_pattern)) &&
                                      walls.same(n.bottom_left_pattern, f.bottom_left_pattern) &&
                                      walls.same(n.bottom_right_pattern, f.bottom_right_pattern);
                    if (same)
                        continue;
                    const uint16_t v[6] = { diag ? floors.file_id(n.top_left_style) : n.top_left_style,
                                            n.top_right_style,
                                            top.file_id(n.top_left_pattern),
                                            diag ? n.top_right_pattern : walls.file_id(n.top_right_pattern),
                                            walls.file_id(n.bottom_left_pattern),
                                            walls.file_id(n.bottom_right_pattern) };
                    if (w16) {
                        uint8_t *p = at(uint16_t(b + 12), x, y);
                        p[0] = n.segments;
                        for (int k = 0; k < 6; k++) {
                            p[2 + 2 * k] = uint8_t(v[k]);
                            p[3 + 2 * k] = uint8_t(v[k] >> 8);
                        }
                        dirty.insert(uint16_t(b + 12));
                    }
                    if (w8) {
                        uint8_t *p = at(uint16_t(b + 2), x, y);
                        p[0] = n.segments;
                        for (int k = 0; k < 6; k++)
                            p[2 + k] = uint8_t(v[k]);
                        dirty.insert(uint16_t(b + 2));
                    }
                    out.tiles++;
                }
        // A column put up or taken away here: its tile's bit.
        if (has(b + 8, 1)) {
            std::vector<uint8_t> col_now(kGridCells, 0), col_was(kGridCells, 0);
            for (const auto &e : vm.entities)
                if (!e->dead && !e->person && e->info && e->in_world() && !e->container && e->level == l + 1 &&
                    e->info->objd.get(Objd::BuildModeType) == 6) {
                    const int tx = e->tile_x(), ty = e->tile_y();
                    if (tx >= 0 && ty >= 0 && tx < kLotArraySize && ty < kLotArraySize)
                        col_now[size_t(tx) + size_t(ty) * kLotArraySize] = 1;
                }
            const auto &kinds = vm.content.objects().by_guid;
            for (const LotObject &o : was.objects)
                if (o.level == l && o.x >= 0 && o.y >= 0 && o.x < kLotArraySize && o.y < kLotArraySize && !o.container())
                    if (auto k = kinds.find(o.guid); k != kinds.end() && k->second.objd.get(Objd::BuildModeType) == 6)
                        col_was[size_t(o.x) + size_t(o.y) * kLotArraySize] = 1;
            for (int y = 0; y < kLotArraySize; y++)
                for (int x = 0; x < kLotArraySize; x++) {
                    const size_t i = size_t(x) + size_t(y) * kLotArraySize;
                    if (col_now[i] == col_was[i])
                        continue;
                    uint8_t *p = at(uint16_t(b + 8), x, y);
                    *p = uint8_t((*p & ~8) | (col_now[i] ? 8 : 0));
                    dirty.insert(uint16_t(b + 8));
                }
        }
    }
    // The ground: each tile's four corners (byte 0 the corner (x, y + 1), 1 (x, y), 2 (x + 1, y), 3 (x + 1, y + 1)).
    constexpr int V = kLotArraySize + 1;
    if (has(0, 4) && now.altitude.size() == size_t(V) * V && was.altitude.size() == size_t(V) * V)
        for (int y = 0; y < kLotArraySize; y++)
            for (int x = 0; x < kLotArraySize; x++) {
                const size_t c[4] = { size_t(x) + size_t(y + 1) * V, size_t(x) + size_t(y) * V, size_t(x + 1) + size_t(y) * V,
                                      size_t(x + 1) + size_t(y + 1) * V };
                bool same = true;
                for (size_t k : c)
                    same = same && now.altitude[k] == was.altitude[k];
                if (same)
                    continue;
                uint8_t *p = at(0, x, y);
                for (int k = 0; k < 4; k++)
                    p[k] = now.altitude[c[k]];
                dirty.insert(0);
                out.tiles++;
            }
    if (has(6, 1) && now.grass.size() == kGridCells && was.grass.size() == kGridCells)
        for (int y = 0; y < kLotArraySize; y++)
            for (int x = 0; x < kLotArraySize; x++) {
                const size_t i = size_t(x) + size_t(y) * kLotArraySize;
                if (now.grass[i] == was.grass[i])
                    continue;
                *at(6, x, y) = now.grass[i];
                dirty.insert(6);
                if (has(7, 1)) {   // (its "target grass": what it grows back to)
                    *at(7, x, y) = now.grass[i];
                    dirty.insert(7);
                }
                out.tiles++;
            }
    // Pools and the Water Tool's water: a tile, or one beside it, that is water now and wasn't, or was and isn't.
    auto water = [&](uint16_t id, uint16_t kind, const char *what) {
        if (now.floors[0].size() != kGridCells || was.floors[0].size() != kGridCells)
            return;
        auto is = [&](const Lot &lot, int x, int y) {
            return x >= 0 && y >= 0 && x < kLotArraySize && y < kLotArraySize && lot.floors[0][size_t(x) + size_t(y) * kLotArraySize] == kind;
        };
        static const int dx[5] = { 0, 0, -1, 0, 1 }, dy[5] = { 0, -1, 0, 1, 0 };
        const bool there = has(id, 1);
        int lost = 0;
        for (int y = 0; y < kLotArraySize; y++)
            for (int x = 0; x < kLotArraySize; x++) {
                bool changed = false;
                for (int k = 0; k < 5; k++)
                    changed = changed || is(now, x + dx[k], y + dy[k]) != is(was, x + dx[k], y + dy[k]);
                if (!changed)
                    continue;
                if (!there) {
                    lost += is(now, x, y) ? 1 : 0;
                    continue;
                }
                uint8_t *p = at(id, x, y);
                if (is(now, x, y))
                    *p = uint8_t((is(now, x, y - 1) ? 1 : 0) | (is(now, x - 1, y) ? 2 : 0) | (is(now, x, y + 1) ? 4 : 0) | (is(now, x + 1, y) ? 8 : 0));
                else
                    *p = *p == 16 ? 16 : 255;
                dirty.insert(id);
                out.tiles++;
            }
        if (lost)
            out.notes.push_back(std::to_string(lost) + " tiles of " + what + " not written: the lot's file is of a version without them");
    };
    water(9, kFloorPool, "pool");
    water(10, kFloorWater, "water");
    if (wide_lost)
        out.notes.push_back(std::to_string(wide_lost) + " floor tiles' patterns are past what the lot's file holds (one byte a tile)");

    for (uint16_t id : dirty) {
        out.arrays[id] = file[id].data;
        out.strides[id] = file[id].stride;
    }
    // The patterns added, into the file's maps.
    auto maps = [&](const char *type, const char *magic, const StylesOut &s) {
        if (s.added.empty())
            return;
        out.styles += int(s.added.size());
        const bool wide = has(11, 2) || has(12, 14);
        const bool none = !iff.find(type, 0) && !iff.find(type, 1);
        for (uint16_t id = 0; id < 2; id++) {
            const IffChunk *c = iff.find(type, id);
            if (!c && !(none && (id == 0 || wide)))
                continue;
            std::vector<uint8_t> body;
            if (c && c->size >= 16) {
                body.assign(base.data() + c->offset, base.data() + c->offset + c->size);
            } else {
                body.assign(16, 0);
                std::memcpy(body.data() + 8, magic, 4);
            }
            uint32_t count = uint32_t(body[12]) | uint32_t(body[13]) << 8 | uint32_t(body[14]) << 16 | uint32_t(body[15]) << 24;
            count += uint32_t(s.added.size());
            for (int k = 0; k < 4; k++)
                body[12 + size_t(k)] = uint8_t(count >> (8 * k));
            for (const auto &[name, number] : s.added) {
                body.insert(body.end(), name.begin(), name.end());
                body.push_back(0);
                if (name.size() % 2 == 0)   // (the name and its end padded to an even length)
                    body.push_back(0);
                for (uint8_t v : { 1, 0, 0, 0 })
                    body.push_back(v);
                body.push_back(uint8_t(number));
                body.push_back(uint8_t(number >> 8));
                if (id == 1) {
                    body.push_back(1);
                    body.push_back(0);
                }
                for (int k = 0; k < 4; k++)
                    body.push_back(0);
            }
            out.maps[{ type, id }] = std::move(body);
        }
    };
    maps("FLRm", "mRLF", floors);
    maps("WALm", "mLAW", walls);
}

// The tiles of a lot read back from the file written that aren't as the lot has them (0: all are).
int grids_read_back_differently(const Lot &now, const Lot &back)
{
    const StylesOut floors(back.floor_styles, now.floor_styles), walls(back.wall_styles, now.wall_styles);
    int off = 0;
    for (int l = 0; l < kLotLevels; l++) {
        if (now.floors[l].size() == kGridCells && back.floors[l].size() == kGridCells)
            for (size_t i = 0; i < kGridCells; i++)
                off += floors.same(now.floors[l][i], back.floors[l][i]) ? 0 : 1;
        if (now.walls[l].size() == kGridCells && back.walls[l].size() == kGridCells)
            for (size_t i = 0; i < kGridCells; i++) {
                const WallTile &n = now.walls[l][i], &f = back.walls[l][i];
                const bool diag = (n.segments & (WallHorizontalDiag | WallVerticalDiag)) != 0;
                const StylesOut &top = diag ? floors : walls;
                const bool same = n.segments == f.segments && n.top_right_style == f.top_right_style &&
                                  (diag ? floors.same(n.top_left_style, f.top_left_style) : n.top_left_style == f.top_left_style) &&
                                  top.same(n.top_left_pattern, f.top_left_pattern) &&
                                  (diag ? n.top_right_pattern == f.top_right_pattern : walls.same(n.top_right_pattern, f.top_right_pattern)) &&
                                  walls.same(n.bottom_left_pattern, f.bottom_left_pattern) &&
                                  walls.same(n.bottom_right_pattern, f.bottom_right_pattern);
                off += same ? 0 : 1;
            }
    }
    if (now.altitude.size() == back.altitude.size())
        for (size_t i = 0; i < now.altitude.size(); i++)
            off += now.altitude[i] == back.altitude[i] ? 0 : 1;
    if (now.grass.size() == back.grass.size())
        for (size_t i = 0; i < now.grass.size(); i++)
            off += now.grass[i] == back.grass[i] ? 0 : 1;
    return off;
}

} // namespace

bool write_family_file(Vm &vm, const Neighborhood &hood, const std::vector<uint8_t> &base, int16_t family_id, std::vector<uint8_t> &out,
                       std::string &error, FamExportReport *report, const std::function<bool(uint32_t, Image &)> &face,
                       const std::vector<std::string> *lot_strings, const FamLotPictures *pictures)
{
    FamExportReport rep;
    Content &content = vm.content;
    // The install's houses read for the counts objects' records and kinds carry (house_library):
    // seconds on the PC, too long on the Vita's card (the watchdog ended the game, 2026-11-12);
    // the lot's own file and the objects' definitions are enough. TS_EXPORT_LIBRARY=1: with them.
    static const bool use_library = std::getenv("TS_EXPORT_LIBRARY") != nullptr;
    IffFile iff;
    if (!parse_iff(base.data(), base.size(), iff, error)) {
        error = "the lot's file can't be read: " + error;
        return false;
    }
    static const Family kNoFamily;   // (family 0: the house alone, a HouseNN.iff for the PC's Houses folder)
    const Family *family = family_id > 0 ? hood.family_by_id(family_id) : &kNoFamily;
    if (!family) {
        error = "no family " + std::to_string(family_id);
        return false;
    }
    // The lot file's object types and records, to keep what the engine has no track of.
    std::vector<ObjtRaw> base_types;
    if (const IffChunk *c = iff.find("objt", 0))
        base_types = read_objt_raw(base.data() + c->offset, c->size);
    std::map<std::pair<uint16_t, uint32_t>, std::vector<ObjmToken>> base_records;   // (id, guid) -> fields
    uint32_t base_version = 0;
    if (const IffChunk *c = iff.find("ObjM", 1)) {
        ObjmFull full;
        if (parse_objm_records(base.data() + c->offset, c->size, full, error)) {
            base_version = full.version;
            for (size_t i = 0; i < full.records.size() && i < full.id_to_type.size(); i++) {
                const uint16_t type = full.id_to_type[i].second;
                if (type < 1 || type > base_types.size())
                    continue;
                const ObjtRaw &t = base_types[type - 1];
                ObjmInstance inst;
                std::vector<ObjmToken> tokens;
                std::string e;
                if (decode_objm_instance(full, full.records[i], t.objd_type, t.name.empty(), inst, e, &tokens, t.guid))
                    base_records[{ full.id_to_type[i].first, t.guid }] = std::move(tokens);
            }
        }
    }
    error.clear();

    // The kinds of object on the lot (objt): each GUID once, its fields the lot file's, else the
    // install's houses', else made from its definition.
    std::vector<ObjtRaw> types;
    std::map<uint32_t, uint16_t> type_index;   // GUID -> its place in objt (1-based)
    auto type_of = [&](const ObjectInfo *info) -> uint16_t {
        if (!info)
            return 0;
        if (auto it = type_index.find(info->guid); it != type_index.end())
            return it->second;
        ObjtRaw e;
        bool found = false;
        for (const ObjtRaw &b : base_types)
            if (b.guid == info->guid) {
                e = b;
                found = true;
                break;
            }
        if (!found && use_library) {
            const auto &lib = house_library(content).objt;
            if (auto it = lib.find(info->guid); it != lib.end()) {
                e = it->second;
                found = true;
            }
        }
        if (!found) {
            e.guid = info->guid;
            e.objd_type = uint16_t(info->objd.get(Objd::ObjectType));
            // (a multitile object's parts have no name in the PC's lists: our reader takes that
            // for "multitile" too)
            e.name = info->objd.get(Objd::MasterID) != 0 ? std::string() : info->name.empty() ? info->label : info->name;
        }
        types.push_back(e);
        const uint16_t index = uint16_t(types.size());
        types.back().type_id = index;   // (the type's own place: the id table's second value)
        type_index[info->guid] = index;
        return index;
    };

    // The objects, by id: what is on the lot (standing, held, the Sims) and what the lot's own file
    // has; not what the engine makes for itself in play (the controllers its loads start again,
    // tokens as objects for the inventories: the family's FINV has those), which the PC's lots
    // haven't and the PC game makes again itself. TS_EXPORT_ALL=1: every object (tests).
    static const bool export_all = std::getenv("TS_EXPORT_ALL") != nullptr;
    std::vector<Entity *> all;
    for (auto &e : vm.entities)
        if (e && !e->dead && e->info &&
            (export_all || e->person || e->in_world() || e->container || base_records.count({ e->id, e->info->guid }))) {
            // Not a Sim made on the Vita who isn't of the family (a visitor, a townie): the PC hasn't
            // them, and would load a stand-in ("Missing Objects!").
            if (e->person && !export_all && family_id <= 0)
                continue;   // (a house alone: no one in it)
            if (e->person && !export_all && std::find(family->members.begin(), family->members.end(), e->info->guid) == family->members.end() &&
                std::any_of(hood.made.begin(), hood.made.end(), [&](const MadeSim &m) { return m.guid == e->info->guid; })) {
                rep.notes.push_back("left out: " + e->info->label + " (made on the Vita, not of the family)");
                continue;
            }
            all.push_back(e.get());
        }
    if (const char *keep = std::getenv("TS_EXPORT_KEEP")) {   // tests: only ids lo-hi (and the Sims; what's held goes with its holder)
        int lo = 0, hi = 0;
        std::sscanf(keep, "%d-%d", &lo, &hi);
        auto kept = [&](const Entity *e) { return e->person || (e->id >= lo && e->id <= hi); };
        std::vector<Entity *> some;
        for (Entity *e : all) {
            const Entity *top = e;
            for (int hops = 0; top->container && hops < 8; hops++)
                top = top->container;
            if (kept(top))
                some.push_back(e);
        }
        all.swap(some);
    }
    std::sort(all.begin(), all.end(), [](const Entity *a, const Entity *b) { return a->id < b->id; });
    // The "objects" grids and the tiles' chains, as the PC's houses have them: each tile's cell
    // holds its root (parent 0, data 14 -1); the others standing there hang from it one under the
    // other: each in the slot 0 of the one before it, its parent (object data 26) that one, its
    // data 14 0. (Held objects are in their container's slot list from 1: data 14 = slot + 1.) The
    // exe walks the slots down and the parents up: a chain made otherwise left it
    // on a null parent and the PC game crashed loading the lot (2026-11-12). The engine places by
    // the cell and keeps no chain, so: the lot file's chain when it still holds for the objects
    // there now, else the tile's first Sim, else its lowest id, as the root, the others after it by
    // id. Cells indexed y + x * 64 (the grids' own order).
    auto base_data = [&](const Entity *e, int index) -> int {   // a value of the lot file's record for this object, -1 when none
        auto it = base_records.find({ e->id, e->info->guid });
        if (it == base_records.end())
            return -1;
        const std::vector<ObjmToken> &k = it->second;
        size_t n = 4 + 2 + (base_version > 0x18 ? 1 : 0) + 1 + (base_version == 0x37 ? 1 : 0);
        if (n >= k.size())
            return -1;
        n += 1 + size_t(k[n].value) + 8 + size_t(index);
        return n < k.size() ? int(int16_t(k[n].value)) : -1;
    };
    std::map<uint16_t, int16_t> tile_parent;   // id -> its data 26 (standing objects)
    std::map<uint16_t, int16_t> tile_next;     // id -> the one in its slot 0
    std::vector<uint8_t> grid[2];
    for (auto &g : grid)
        g.assign(64 * 64 * 2, 0);
    auto tile_of = [](const Entity *e) { return (e->x16 >> 4) + (e->y16 >> 4) * 64 + (e->level - 1) * 4096; };
    auto standing = [](const Entity *e) {
        return e->x16 >= 0 && e->y16 >= 0 && e->level >= 1 && e->level <= 2 && !e->container && (e->x16 >> 4) < 64 && (e->y16 >> 4) < 64;
    };
    std::map<int, std::vector<Entity *>> on_tile;
    for (Entity *e : all)
        if (standing(e))
            on_tile[tile_of(e)].push_back(e);
    for (auto &[tile, here] : on_tile) {
        auto find_here = [&](int id) -> Entity * {
            for (Entity *o : here)
                if (o->id == id)
                    return o;
            return nullptr;
        };
        // The file's chain: every one known, one root, the rest each under one there, one under each.
        std::vector<Entity *> order;
        {
            Entity *root = nullptr;
            std::map<int, Entity *> under;   // parent id -> the one under it
            bool kept = true;
            for (Entity *e : here) {
                const int v = base_data(e, VarParentId);
                if (v < 0 || (v > 0 && !find_here(v)))
                    kept = false;
                else if (v == 0)
                    kept = kept && !root, root = e;
                else if (!under.emplace(v, e).second)
                    kept = false;
            }
            if (kept && root) {
                for (Entity *at = root; at && order.size() <= here.size(); ) {
                    order.push_back(at);
                    auto u = under.find(at->id);
                    at = u != under.end() ? u->second : nullptr;
                }
                if (order.size() != here.size())
                    order.clear();
            }
        }
        if (order.empty()) {
            Entity *root = here.front();
            for (Entity *e : here)
                if (e->person) {
                    root = e;
                    break;
                }
            order.push_back(root);
            for (Entity *e : here)
                if (e != root)
                    order.push_back(e);
        }
        tile_parent[order[0]->id] = 0;
        for (size_t k = 1; k < order.size(); k++) {
            tile_parent[order[k]->id] = int16_t(order[k - 1]->id);
            tile_next[order[k - 1]->id] = int16_t(order[k]->id);
        }
        const int level = tile / 4096, tx = (tile % 4096) % 64, ty = (tile % 4096) / 64;
        const size_t at = size_t(ty + tx * 64) * 2;
        grid[level][at] = uint8_t(order[0]->id);
        grid[level][at + 1] = uint8_t(order[0]->id >> 8);
    }

    // The lot's rooms by the PC's numbers, for the objects' data 29. The PC's own files: 0 outdoors and
    // 1, 2, 3 ... the ground floor's rooms, 1024 and 1025, 1026 ... the upper floor's (the Goths':
    // 0-4 and 1024-1026); the engine's run on from one storey to the next with outdoors 1. With the
    // engine's numbers a counter built into a corner came up straight on the PC (the user, 2026-11-16):
    // objects start again at their main there, the counter looks for its neighbours "in my room"
    // (CounterGlobals "set adj": me 29 == so 29) while the PC is still putting its own numbers in, and
    // missed the one not yet done. The order: each room's first tile going down the columns
    // (as the PC's loops; TS_EXPORT_ROOMS=rows: along the rows; =old: the engine's numbers).
    std::map<uint16_t, int16_t> pc_rooms;
    if (const char *how = std::getenv("TS_EXPORT_ROOMS"); !how || std::string(how) != "old") {
        const bool rows = how && std::string(how) == "rows";
        for (int level = 1; level <= kLotLevels; level++) {
            const int base = (level - 1) * 1024;
            int next = 1;
            for (int a = 0; a < vm.lot.size; a++)
                for (int b = 0; b < vm.lot.size; b++) {
                    const uint16_t r = rows ? vm.room_at(level, b, a) : vm.room_at(level, a, b);
                    if (!r || pc_rooms.count(r))
                        continue;
                    pc_rooms[r] = int16_t(r < vm.rooms.size() && vm.rooms[r].outside ? base : base + next++);
                }
        }
        if (std::getenv("TS_EXPORT_ROOMS_LOG"))
            for (const auto &[ours, theirs] : pc_rooms)
                std::printf("export: room %d -> %d\n", int(ours), int(theirs));
    }
    auto exported = [&](const Entity *x) { return std::binary_search(all.begin(), all.end(), x, [](const Entity *a, const Entity *b) { return a->id < b->id; }); };
    std::vector<std::pair<uint16_t, uint16_t>> ids;
    std::vector<std::vector<ObjmToken>> records;
    for (Entity *e : all) {
        const uint16_t type = type_of(e->info);
        const int objd_type = int(e->info->objd.get(Objd::ObjectType));
        const bool multitile = e->info->objd.get(Objd::MasterID) != 0;
        auto b = base_records.find({ e->id, e->info->guid });
        RecordParts kept, counts;
        if (b != base_records.end() && base_version == kObjmVersion)
            kept = split_record(b->second, base_version, objd_type, multitile);
        if (b != base_records.end())
            counts = split_record(b->second, base_version, objd_type, multitile);
        if (kept.ok)
            rep.from_base++;
        std::vector<ObjmToken> t;
        const int half = e->person ? 3 : 8;   // its footprint about its place, in sixteenths of a tile
        put(t, 'w', e->y16 - half);
        put(t, 'w', e->x16 - half);
        put(t, 'w', e->y16 + half);
        put(t, 'w', e->x16 + half);
        put(t, 'w', e->x16);
        put(t, 'w', e->y16);
        put(t, 'w', e->level);
        put(t, 'h', 1);
        put(t, 'h', int64_t(e->attributes.size()));
        for (int16_t a : e->attributes)
            put(t, 'h', a);
        // Every object starts again at its main, as a Sim does: resumed where the Vita had it, the
        // PC game hung in a dialog of one resumed mid-way (its primitive's state not carried;
        // 2026-11-12). TS_EXPORT_STACKS=1: objects' stacks as the engine has them (tests).
        // TS_EXPORT_ASLEEP=1 (tried 2026-11-16, not the default): one asleep keeps its stack (waiting
        // in a Sleep, primitive 0, nothing of an interaction on the stack). The PC took the Granges'
        // lot so (155 objects, no hang) but the kitchen's corner counter still came up straight
        // there, as with every object at its main: the PC's own files' corners survive its import,
        // so the cause is elsewhere in our record (docs/TEST_NOTES.md, 2026-11-16).
        static const bool keep_stacks = std::getenv("TS_EXPORT_STACKS") != nullptr;
        static const bool keep_asleep = std::getenv("TS_EXPORT_ASLEEP") != nullptr;
        bool asleep = keep_asleep && e->thread && !e->thread->stack.empty();
        if (asleep) {
            for (const Frame &f : e->thread->stack)
                asleep = asleep && f.routine && !f.action_tree;
            const Frame &top = e->thread->stack.back();
            asleep = asleep && top.routine && top.ip < top.routine->code.size() && top.routine->code[top.ip].opcode == 0;
        }
        const bool restart = e->person || !(keep_stacks || asleep);
        if (!e->person)
            (restart ? rep.restarted : rep.resumed)++;
        for (int i = 0; i < 8; i++)
            put(t, 'h', e->thread && !restart ? e->thread->temps[size_t(i)] : 0);
        for (int i = 0; i < 72; i++) {   // (as the game's code reads them: the id, direction, container... the engine keeps apart)
            int16_t v = e->value(i);
            // Its room by the PC's numbers (pc_rooms, above).
            if (i == VarRoom && v > 0)
                if (auto r = pc_rooms.find(uint16_t(v)); r != pc_rooms.end())
                    v = r->second;
            // Its parent: the container, else its tile's chain (above).
            if (i == VarParentId && !e->container) {
                auto it = tile_parent.find(e->id);
                v = it != tile_parent.end() ? it->second : int16_t(0);
            }
            // Its place in the slots: held, its slot + 1; on a tile under another, 0; else -1.
            if (i == VarSlotHierNumber)
                v = e->container ? int16_t(e->container_slot + 1) : tile_parent.count(e->id) && tile_parent[e->id] > 0 ? int16_t(0) : int16_t(-1);
            // The day it was made, where it has none: only what is bought is given one (Vm::place_held), so a
            // Sim moved in here, and anything a script made, went out with 0, 0, 0. The game reads the file by
            // its layout and does not mind; our own reader finds each object's record by its number and a date
            // that can be one (lot.cpp), so a family exported from one Vita and imported on another arrived as
            // a house with nobody in it ("184 objects, 0 Sims", the 2026-11-27 run of the fixes never run).
            // TS_EXPORT_DATE_OLD=1: as it is.
            if ((i == ObjBirthYear || i == ObjBirthMonth || i == ObjBirthDay) && !TS_ENV("TS_EXPORT_DATE_OLD")) {
                const int16_t year = e->value(ObjBirthYear), month = e->value(ObjBirthMonth), day = e->value(ObjBirthDay);
                if (!(year >= 1900 && year <= 2200 && month >= 1 && month <= 12 && day >= 1 && day <= 31))
                    v = i == ObjBirthYear ? int16_t(std::clamp<int>(vm.clock.year, 1900, 2200))
                        : i == ObjBirthMonth ? int16_t(std::clamp<int>(vm.clock.month, 1, 12))
                                             : int16_t(std::clamp<int>(vm.clock.day, 1, 31));
            }
            if (i == VarParentId && v > 0 && !std::any_of(all.begin(), all.end(), [&](const Entity *o) { return o->id == v; }))
                rep.notes.push_back("data 26 of " + std::to_string(e->id) + " (" + e->info->label + ") is " + std::to_string(v) +
                                    ", not exported" + (e->container ? " (its container)" : ""));
            put(t, 'h', v);
        }
        put(t, 'h', 0);
        // The script stack: the engine's frames (the same trees), a Sim's its main at its start.
        std::vector<std::vector<ObjmToken>> frames;
        auto frame = [&](int16_t stack_object, uint16_t tree, uint16_t node, const int16_t *params, size_t nparams, const int16_t *locals,
                         size_t nlocals, uint16_t owner) {
            std::vector<ObjmToken> f;
            put(f, 'h', stack_object);
            put(f, 'h', int16_t(tree));
            put(f, 'h', int16_t(node));
            put(f, 'b', int64_t(nlocals));
            put(f, 'b', int64_t(nparams));
            for (size_t k = 0; k < nparams; k++)
                put(f, 'h', params[k]);
            for (size_t k = 0; k < nlocals; k++)
                put(f, 'h', locals[k]);
            put(f, 'w', 0);   // the primitive's own state: it starts again
            put(f, 'h', int16_t(owner));
            frames.push_back(std::move(f));
        };
        if (restart) {
            if (e->entry_points.size() > 1 && e->entry_points[1].action) {
                CodeOwner resolved;
                const Routine *main = vm.routine(e->code, e->entry_points[1].action, &resolved);
                const std::vector<int16_t> zeros(main ? main->locals : 0, 0);
                const int16_t params[4] = {};
                frame(int16_t(e->id), e->entry_points[1].action, 0, params, 4, zeros.data(), zeros.size(), type);
            }
        } else if (e->thread) {
            for (const Frame &f : e->thread->stack) {
                if (!f.routine)
                    continue;
                const uint16_t owner = f.owner.object ? type_of(f.owner.object) : type;
                frame(f.stack_id, f.routine->id, f.ip, f.args.data(), f.args.size(), f.locals.data(), f.locals.size(), owner ? owner : type);
            }
        }
        put(t, 'w', int64_t(frames.size()));
        put(t, 'w', 512);
        for (auto &f : frames)
            t.insert(t.end(), f.begin(), f.end());
        put(t, 'w', -1);
        put(t, 'w', int64_t(e->relationships.size()));
        for (const auto &[target, values] : e->relationships) {
            put(t, 'w', 1);
            put(t, 'w', target);
            put(t, 'w', int64_t(values.size()));
            for (int16_t v : values)
                put(t, 'w', v);
        }
        // Every slot it has, empty or not (the counts as the PC writes them: above), and every
        // dynamic sprite's flag.
        int nslots = counts.slots;
        if (nslots < 0 && use_library)
            if (auto it = house_library(content).slots.find(e->info->guid); it != house_library(content).slots.end())
                nslots = it->second;
        {   // (at least its SLOT's entries but the routing ones, plus one: the PC's for most kinds;
            // a Sim's 6; the larger of that and a house's count: the list grows in play)
            int from_slot = 1;
            for (const SlotItem &item : e->slot_items(vm))
                if (item.type != 3)
                    from_slot++;
            if (e->person)
                from_slot = std::max(from_slot, 6);
            nslots = std::max(nslots, from_slot);
        }
        if (std::getenv("TS_EXPORT_SLOTS")) {   // debug: the counts side by side
            int all_items = 0, not_routing = 0;
            for (const SlotItem &item : e->slot_items(vm)) {
                all_items++;
                if (item.type != 3)
                    not_routing++;
            }
            std::printf("slots id %d %s: chosen %d, SLOT %d (not routing %d), held %d\n", int(e->id), e->info->label.c_str(), nslots, all_items,
                        not_routing, int(e->slots.size()));
        }
        // The list: 0 the next on its tile (the chain above), then its SLOT's slots from 1.
        nslots = std::max(nslots, int(e->slots.size()) + 1);
        put(t, 'h', nslots);
        const auto next = tile_next.find(e->id);
        put(t, 'h', 0);
        put(t, 'h', next != tile_next.end() ? next->second : int16_t(0));
        for (int k = 0; k + 1 < nslots; k++) {
            Entity *held = size_t(k) < e->slots.size() ? e->slots[size_t(k)] : nullptr;
            if (held && !held->dead && exported(held) && (held->container != e || held->container_slot != k))
                rep.notes.push_back("slot " + std::to_string(k) + " of " + std::to_string(e->id) + " holds " + std::to_string(held->id) +
                                    ", whose container is " + std::to_string(held->container ? held->container->id : 0) + " slot " +
                                    std::to_string(held->container_slot));
            put(t, 'h', 0);
            put(t, 'h', held && !held->dead && exported(held) ? int16_t(held->id) : int16_t(0));   // (one left out: empty)
        }
        int sprites = counts.sprites;
        if (sprites < 0 && use_library)
            if (auto it = house_library(content).sprites.find(e->info->guid); it != house_library(content).sprites.end())
                sprites = it->second;
        for (int k = 0; k < 64; k++)
            if ((e->dynamic_sprites >> k) & 1)
                sprites = std::max(sprites, k + 1);
        sprites = std::max(sprites, 0);
        put(t, 'h', sprites);
        for (int k = 0; k < sprites; k++)
            put(t, 'h', (e->dynamic_sprites >> k) & 1 ? 1 : 0);
        if (multitile) {
            if (!kept.multitile.empty()) {
                t.insert(t.end(), kept.multitile.begin(), kept.multitile.end() - 1);
            } else {
                // The part's place (as the exe reads it): its
                // offset from the lead in tiles (x, y, level), then its own place in the object
                // (SubIndex's high and low bytes, LevelOffset), as the PC's houses have them. Left
                // 0, the PC game drew a double door's two halves on one tile, one swung out (the
                // user's shot of the Goths' front door, 2026-11-12).
                const Entity *lead = lead_part(e);
                const uint16_t sub = uint16_t(e->info->objd.get(Objd::SubIndex));
                put(t, 'w', lead ? (e->x16 - lead->x16) / 16 : 0);
                put(t, 'w', lead ? (e->y16 - lead->y16) / 16 : 0);
                put(t, 'w', lead ? e->level - lead->level : 0);
                put(t, 'w', sub == 0xffff ? 0 : sub >> 8);
                put(t, 'w', sub == 0xffff ? 0 : sub & 0xff);
                put(t, 'w', int16_t(e->info->objd.get(Objd::LevelOffset)));
            }
            // The lead's id in the other parts, 0 in the lead itself (as the PC's saves): the exe
            // appends each part to its lead's chain, so a lead naming itself
            // links to itself and the chain walk never ends: the PC game hung.
            Entity *lead = lead_part(e);
            put(t, 'h', lead && lead != e ? int16_t(lead->id) : int16_t(0));
        }
        if (objd_type == 8) {
            if (!kept.portal.empty())
                t.insert(t.end(), kept.portal.begin(), kept.portal.end());
            else
                put(t, 'w', 0);
        }
        if (objd_type == 2) {
            rep.people++;
            // What it wears now, as the PC's records have it: the body's suit and "BODY=" texture,
            // the hands (open, "hmlo"/"HAND=huaolgt"; a child's "hulo"), the head's suit and
            // "HEAD-HEAD=" texture; the engine's look of it in the outfit it has on (person data 8).
            SimLook look;
            const int outfit = e->person_data.size() > 8 ? e->person_data[8] : 0;
            if (!read_sim_look(content, *e->info, look, outfit) && outfit)
                read_sim_look(content, *e->info, look, 0);
            auto suit = [&](size_t i) { return i < look.parts.size() ? look.parts[i].suit : std::string(); };
            auto texture = [&](const SimLook::Part &part, const char *tag) {
                for (const auto &[k, v] : part.textures)
                    if (k == tag)
                        return std::string(tag == std::string("head-head") ? "HEAD-HEAD=" : tag == std::string("hand") ? "HAND=" : "BODY=") + v;
                return std::string();
            };
            const SimLook::Part none;
            const SimLook::Part &body = look.parts.size() > 0 ? look.parts[0] : none;
            const SimLook::Part &head = look.parts.size() > 1 ? look.parts[1] : none;
            const SimLook::Part &left = look.hands[0][0], &right = look.hands[0][1];
            put(t, 'w', 0);
            put(t, 'w', 0);
            // (the hands' texture as the PC names it: "HAND=hua" + the pose's letter + the skin tone)
            auto lower_case = [](std::string v) {
                for (char &c : v)
                    c = char(std::tolower(static_cast<unsigned char>(c)));
                return v;
            };
            auto hand = [&](const SimLook::Part &part) {
                if (part.suit.empty())
                    return std::string();
                const std::string own = texture(part, "hand");
                return !own.empty() ? own : "HAND=hua" + lower_case(part.suit.substr(part.suit.size() - 1)) + look.tone;
            };
            // (all in lower case, as the PC writes them: "BODY=b004mafitlgt_rat", "HEAD-HEAD=c013malgt_pompa")
            auto tag_lower = [&](const std::string &v) {
                const size_t eq = v.find('=');
                return eq == std::string::npos ? lower_case(v) : v.substr(0, eq + 1) + lower_case(v.substr(eq + 1));
            };
            for (const std::string &str : { suit(0), texture(body, "body"), std::string(), std::string(), left.suit, hand(left), right.suit,
                                            hand(right), head.suit })
                put_str(t, tag_lower(str), false);
            put_str(t, tag_lower(texture(head, "head-head")), true);
            put(t, 'w', 0);   // accessories
            put_str(t, std::string(), false);
            put_str(t, std::string(), false);
            put_str(t, std::string(look.child ? "c2o" : "a2o") + "-standing-loop;-10;1000;0;1000;1;1;1", true);
            put(t, 'w', 0);   // routing state: still
            for (int k = 0; k < 9; k++)
                put(t, 'w', 0);
            for (int pass = 0; pass < 2; pass++)
                for (int k = 0; k < 16; k++)
                    put(t, 'w', float_bits(float(e->motives[size_t(k)])));
            for (size_t k = 0; k < 0x100; k++)
                put(t, 'h', k < e->person_data.size() ? e->person_data[k] : int16_t(0));
            put(t, 'w', 0);   // route frames
            for (int k = 0; k < 2; k++) {   // the interaction running and the last: none
                int field = 0;
                for (char kind : { 'w', 'w', 'h', 'h', 'h', 'w', 'h', 'h', 'h', 'h', 'w', 'h', 'w', 'w' })
                    put(t, kind, field++ == 5 ? -1 : 0);   // (field 5 -1, as the PC writes "none")
            }
            put(t, 'w', 0);   // queued
            put(t, 'w', 0);   // objects in use
            put(t, 'w', 0);   // motive changes
        } else {
            rep.objects++;
        }
        // The scheduler word: awake and scheduled; open to free will when it has interactions.
        const uint32_t g = e->info->guid;
        if (!(g == 0x7FD96B54u || g == 0x3C08965Fu || g == 0x4A70DF92u || g == 0x7BEA0977u)) {
            const bool open = e->person || (e->tree_table != nullptr);
            put(t, 'w', int64_t(open ? 0x9FFFF : 0x1FFFF));
        }
        ids.push_back({ e->id, type });
        records.push_back(std::move(t));
    }

    // The family.
    std::vector<IffOutChunk> family_chunks;
    auto chunk = [&](const char *type, uint16_t id, std::vector<uint8_t> body, const std::string &label = std::string()) {
        IffOutChunk c;
        c.type = type;
        c.id = id;
        c.flags = 0x10;
        c.label = label;
        c.body = std::move(body);
        family_chunks.push_back(std::move(c));
    };
    auto strings = [](std::vector<std::string> values) {
        StringTable t;
        t.format = -3;
        for (std::string &v : values) {
            StringItem it;
            it.value = std::move(v);
            t.items.push_back(std::move(it));
        }
        std::vector<uint8_t> b = write_str(t);
        if (b.size() % 2)
            b.push_back(0);
        return b;
    };
    ExpiRecord expi;
    expi.family = family_id;
    FamiRecord fami;
    fami.house = family->house;
    fami.number = family->number;
    fami.budget = family->budget;
    fami.net_worth = family->net_worth;
    fami.friends = family->friends;
    fami.members = family->members;
    NbrsTable nbrs;
    FinvTable finv;
    int slot = 0;
    for (uint32_t guid : family->members) {
        const Neighbor *n = hood.by_guid(guid);
        const ObjectInfo *info = content.object(guid);
        if (!n || !info)
            continue;
        rep.sims++;
        if (slot < 8)
            expi.sims[slot++] = n->id;
        const MadeSim *made = nullptr;
        for (const MadeSim &m : hood.made)
            if (m.guid == guid)
                made = &m;
        std::string name = made ? made->name : info->name;
        std::string bio = made ? made->bio : std::string();
        std::vector<std::string> body = !n->body.empty() ? n->body : made ? made->body : info->body_strings;
        // The character's own strings and face, where it has a file of its own.
        const LoadedIff *file = made ? nullptr : content.load(info->ref);
        auto own = [&](const char *type, int id) -> const IffChunk * { return file ? file->iff.find(type, uint16_t(id)) : nullptr; };
        // A chunk's bytes, read back from the card when the Vita's memory trim took them out (BMP_,
        // the faces, are: body() is null then; the Vita crashed exporting the Goths, 2026-11-12).
        auto bytes_of = [&](const IffChunk &c) { std::vector<uint8_t> b; if (!content.chunk_bytes(*file, c, b)) b.clear(); return b; };
        if (body.empty())
            if (const IffChunk *c = own("STR#", 200)) {
                StringTable t;
                std::string e;
                if (const std::vector<uint8_t> b = bytes_of(*c); !b.empty() && parse_str(b.data(), b.size(), t, e))
                    for (size_t k = 0;; k++) {
                        const std::string *s = t.get(k);
                        if (!s)
                            break;
                        body.push_back(*s);
                    }
            }
        if (bio.empty())
            if (const IffChunk *c = own("CTSS", int(info->objd.get(Objd::CatalogStringsID)))) {
                StringTable t;
                std::string e;
                if (const std::vector<uint8_t> b = bytes_of(*c); !b.empty() && parse_str(b.data(), b.size(), t, e)) {
                    if (const std::string *s = t.get(0); s && name.empty())
                        name = *s;
                    if (const std::string *s = t.get(1))
                        bio = *s;
                }
            }
        chunk("uChr", uint16_t(n->id), strings(body), "bodystring");
        chunk("CTSS", uint16_t(n->id), strings({ name, bio }));
        std::vector<uint8_t> languages;
        if (const IffChunk *c = own("CTSS", 2000))
            languages = bytes_of(*c);
        if (!languages.empty())
            chunk("CTSS", uint16_t(2000 + n->id), std::move(languages));
        else {   // (as the PC's: the name and the bio in each of its 20 languages, the same words in each)
            StringTable t;
            t.format = -3;
            for (uint8_t language = 1; language <= 20; language++)
                for (const std::string *v : { &name, &bio }) {
                    StringItem it;
                    it.language = language;
                    it.value = *v;
                    t.items.push_back(std::move(it));
                }
            std::vector<uint8_t> b = write_str(t);
            if (b.size() % 2)
                b.push_back(0);
            chunk("CTSS", uint16_t(2000 + n->id), std::move(b));
        }
        std::vector<uint8_t> picture;
        if (const IffChunk *c = own("BMP_", 2004))
            picture = bytes_of(*c);
        if (!picture.empty()) {
            chunk("BMP_", uint16_t(n->id), std::move(picture));
        } else if (Image drawn; face && face(guid, drawn) && drawn.has_pixels()) {
            // The PC's: 25 x 25, 24 bits, rows bottom up padded to 4 bytes, on its blue (0, 0, 248).
            const Image small = resample_image(drawn, 25, 25);
            std::vector<uint8_t> b = { 'B', 'M', 0, 0, 0, 0, 0, 0, 0, 0, 54, 0, 0, 0, 40, 0, 0, 0, 25, 0, 0, 0, 25, 0, 0, 0, 1, 0, 24, 0 };
            b.resize(54, 0);
            for (int y = 24; y >= 0; y--) {
                for (int x = 0; x < 25; x++) {
                    const uint32_t px = small.rgba[size_t(y) * 25 + size_t(x)];
                    const bool shown = (px >> 24) >= 128;
                    b.push_back(shown ? uint8_t(px >> 16) : uint8_t(248));   // blue
                    b.push_back(shown ? uint8_t(px >> 8) : uint8_t(0));
                    b.push_back(shown ? uint8_t(px) : uint8_t(0));
                }
                b.push_back(0);   // (75 bytes a row, padded to 76)
            }
            chunk("BMP_", uint16_t(n->id), std::move(b));
        } else {
            rep.notes.push_back(name + " has no face picture in the file");
        }
        // Its neighbour record, at slot id - 1.
        if (n->id >= 1 && n->id < 4096) {
            if (nbrs.slots.size() < size_t(n->id))
                nbrs.slots.resize(size_t(n->id));
            NbrsRecord &r = nbrs.slots[size_t(n->id - 1)];
            r.present = true;
            r.version = 0xA;
            r.extra = 9;
            std::string label = info->label.substr(0, info->label.find(" - "));
            r.name = label.empty() ? name : label;
            r.person_mode = 9;
            std::vector<int16_t> pd = n->person_data;
            for (Entity *e : all)   // (the Sim on the lot: its records as they are now)
                if (e->person && e->info && e->info->guid == guid)
                    pd.assign(e->person_data.begin(), e->person_data.end());
            pd.resize(0x100, 0);
            r.person_data = pd;
            r.id = n->id;
            r.guid = guid;
            r.unknown2 = -1;
            for (const auto &[other, values] : n->relationships) {
                NbrsRecord::Relationship rel;
                rel.unknown = 1;
                rel.key = other;
                rel.values.assign(values.begin(), values.end());
                r.relationships.push_back(std::move(rel));
            }
        }
        FinvTable::Sim inv;
        inv.id = n->id;
        for (const Token &tk : n->tokens) {
            FinvTable::Sim::Entry en;
            en.kind = tk.kind;
            en.guid = tk.guid;
            en.count = tk.count;
            inv.entries.push_back(en);
        }
        finv.sims.push_back(std::move(inv));
    }
    if (family_id > 0) {
        chunk("EXPi", 0, write_expi(expi));
        chunk("FAMI", uint16_t(family_id), write_fami(fami));
        chunk("FAMs", uint16_t(family_id), strings({ family->name }));
        chunk("CTSS", 1000, strings({ family->name }));
        chunk("NBRS", 1, write_nbrs(nbrs));
        chunk("FINV", 2, write_finv(finv));
    }
    if (lot_strings)
        chunk("STR#", 2000, strings(*lot_strings));

    // The file: the lot's own chunks but what is made here, then these.
    std::vector<IffOutChunk> chunks;
    auto made_here = [&](const IffChunk &c) {
        const std::string type = c.type;
        if (type == "objt" || type == "ObjM" || type == "rsmp" || type == "EXPi" || type == "FAMI" || type == "FAMs" || type == "NBRS" ||
            type == "FINV" || type == "uChr" || type == "Gtab" || type == "XXXX" || type == "FAMh")
            return true;
        if (type == "CTSS" && c.id != 0 && (c.id == 1000 || c.id < 1000 || c.id >= 2000))
            return true;   // (the family's and its Sims' strings: made again)
        if (type == "BMP_" && c.id < 512)
            return true;   // (the Sims' faces)
        if (lot_strings && type == "STR#" && c.id == 2000)
            return true;   // (a lot file's own strings: made again)
        if (pictures && ((type == "BMP_" && (c.id == 512 || c.id == 513 || c.id == 1024 || c.id == 1025)) ||
                         (type == "THMB" && (c.id == 512 || c.id == 1024))))
            return true;   // (the lot's pictures: as it is now)
        if (type == "Arry" && (c.id == 3 || c.id == 103))
            return true;
        return false;
    };
    // The house's grids where the lot differs from its file (house_grids, above).
    HouseGrids grids;
    static const bool grids_old = std::getenv("TS_EXPORT_GRIDS_OLD") != nullptr;
    if (!grids_old)
        house_grids(vm, base, iff, grids);
    std::set<std::pair<std::string, uint16_t>> maps_put;
    for (const IffChunk &c : iff.chunks) {
        if (made_here(c))
            continue;
        IffOutChunk o;
        o.type = c.type;
        o.id = c.id;
        o.flags = c.flags;
        o.label.assign(reinterpret_cast<const char *>(base.data() + c.offset - 64), 64);
        if (auto g = grids.arrays.find(c.id); o.type == "Arry" && g != grids.arrays.end() && c.size >= 20) {
            const int unknown = int(ts::load_le32(base.data() + c.offset + 16));   // (the head's fifth number: the file's own)
            o.body = encode_arry(kLotArraySize, kLotArraySize, grids.strides[c.id], unknown, g->second);
        } else if (auto m = grids.maps.find({ o.type, c.id }); m != grids.maps.end()) {
            o.body = m->second;
            maps_put.insert(m->first);
        } else {
            o.body.assign(base.data() + c.offset, base.data() + c.offset + c.size);
        }
        chunks.push_back(std::move(o));
    }
    for (const auto &[key, body] : grids.maps)   // (a map the file had none of)
        if (!maps_put.count(key)) {
            IffOutChunk o;
            o.type = key.first;
            o.id = key.second;
            o.body = body;
            chunks.push_back(std::move(o));
        }
    rep.tiles = grids.tiles;
    rep.styles = grids.styles;
    for (const std::string &n : grids.notes)
        rep.notes.push_back(n);
    for (int level = 0; level < 2; level++) {
        IffOutChunk g;
        g.type = "Arry";
        g.id = level ? 103 : 3;
        g.label = level ? "objects2" : "objects";
        g.body = encode_arry(64, 64, 2, 1, grid[level]);
        chunks.push_back(std::move(g));
    }
    {
        IffOutChunk o;
        o.type = "objt";
        o.body = write_objt_raw(types);
        chunks.push_back(std::move(o));
        IffOutChunk m;
        m.type = "ObjM";
        m.id = 1;
        m.body = write_objm(0, kObjmVersion, ids, records);
        chunks.push_back(std::move(m));
    }
    chunks.insert(chunks.end(), family_chunks.begin(), family_chunks.end());
    if (pictures && pictures->closed.has_pixels() && pictures->open.has_pixels()) {
        // As the PC writes them (a lot file it saved, 2026-11-28): 24 bits, rows bottom up padded to 4 bytes,
        // clear as (255, 0, 255); flags 0, the pictures labelled "Thumbnail"; THMB before its two pictures,
        // the one with the roof first.
        auto bmp = [](const Image &img) {
            std::vector<uint8_t> b(54, 0);
            b[0] = 'B', b[1] = 'M', b[10] = 54, b[14] = 40, b[26] = 1, b[28] = 24;
            for (int k = 0; k < 4; k++) {
                b[size_t(18 + k)] = uint8_t(uint32_t(img.width) >> (8 * k));
                b[size_t(22 + k)] = uint8_t(uint32_t(img.height) >> (8 * k));
            }
            const int pad = (4 - (img.width * 3) % 4) % 4;
            for (int y = img.height - 1; y >= 0; y--) {
                for (int x = 0; x < img.width; x++) {
                    const uint32_t px = img.rgba[size_t(y) * size_t(img.width) + size_t(x)];
                    const bool shown = (px >> 24) >= 128;
                    b.push_back(shown ? uint8_t(px >> 16) : uint8_t(255));   // blue
                    b.push_back(shown ? uint8_t(px >> 8) : uint8_t(0));
                    b.push_back(shown ? uint8_t(px) : uint8_t(255));
                }
                b.insert(b.end(), size_t(pad), uint8_t(0));
            }
            return b;
        };
        auto put = [&](const char *type, uint16_t id, std::vector<uint8_t> body, const char *label) {
            IffOutChunk c;
            c.type = type;
            c.id = id;
            c.flags = 0;
            c.label = label;
            c.body = std::move(body);
            chunks.push_back(std::move(c));
        };
        auto numbers = [](const int32_t v[5], int by) {
            std::vector<uint8_t> b;
            for (int i = 0; i < 5; i++) {
                const int32_t n = v[i] / by;
                for (int k = 0; k < 4; k++)
                    b.push_back(uint8_t(uint32_t(n) >> (8 * k)));
            }
            return b;
        };
        const Image &big_closed = pictures->closed, &big_open = pictures->open;
        const int hw = std::max(1, big_closed.width / 2), hh = std::max(1, big_closed.height / 2);
        put("THMB", 512, numbers(pictures->thmb, 1), "");
        put("BMP_", 513, bmp(big_closed), "Thumbnail");
        put("BMP_", 512, bmp(big_open), "Thumbnail");
        put("THMB", 1024, numbers(pictures->thmb, 2), "");
        put("BMP_", 1025, bmp(resample_image(big_closed, hw, hh)), "Thumbnail");
        put("BMP_", 1024, bmp(resample_image(big_open, hw, hh)), "Thumbnail");
    }
    out = write_iff(chunks);
    if (!grids_old) {   // read back as any lot's file: the house as the lot has it
        Lot back;
        std::string back_err;
        if (!load_lot(out.data(), out.size(), back, back_err))
            rep.notes.push_back("the file written can't be read back: " + back_err);
        else if (const int off = grids_read_back_differently(vm.lot, back))
            rep.notes.push_back(std::to_string(off) + " tiles of the house read back from the file differ from the lot's");
    }
    if (!base_version)
        rep.notes.push_back("the lot's file has no objects to keep fields from");
    else if (base_version != kObjmVersion)
        rep.notes.push_back("the lot's file is of version " + std::to_string(base_version) + ": no fields kept from it");
    if (report)
        *report = std::move(rep);
    return true;
}

} // namespace vm
} // namespace ts
