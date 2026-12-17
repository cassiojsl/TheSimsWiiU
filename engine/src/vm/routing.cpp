// Finding a way across the lot. The planner in sixteenths of a tile (rect_plan, below) round the
// objects' own footprint boxes is the exe's own and is tried first; behind it, A*
// over the tiles of one storey, with walls blocking the edges they stand on (except where a door
// is) and solid objects blocking the tiles whose centre their footprint reaches (blocked_tiles).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <set>
#include <string>
#include <cstdlib>
#include <queue>
#include <string>

#include "core/env.h"
#include "core/fast_clock.h"
#include "vm/vm.h"
#include "vm/footprint.h"
#include "vm/rect_router.h"

namespace ts::vm {

std::vector<uint8_t> walkable_water(const Vm &vm, int level);   // (below, beside blocks_walking)
bool water_blocks(uint16_t floor, int swimming, bool pier);   // (swimming: Vm::water_walker)

namespace {

constexpr uint16_t kFlagDisallowPersonIntersection = 1 << 1;
constexpr uint16_t kFlagCanWalk = 1 << 3, kFlagAllowPersonIntersection = 1 << 4;
constexpr uint16_t kArchitecturalWindow = 1 << 14, kArchitecturalDoor = 1 << 15;

struct Grid {
    int size = 0;
    std::vector<uint8_t> solid;                       // tile can't be stood on
    std::vector<uint8_t> wall_x, wall_y;              // edge west of (x, y) / north of (x, y) is a wall
    bool in(int x, int y) const { return x >= 0 && y >= 0 && x < size && y < size; }
    size_t at(int x, int y) const { return size_t(x + y * size); }
};

// The tiles an object shuts to a walker, for the planner over whole tiles. The exe's planner works
// in sixteenths: it takes the object's footprint box (footprint.h) and grows it by
// half a Sim's box, 3 (half the Sim's width of 6, each way),
// because there the walker is a point and the obstacle carries the walker's own width. A way over
// whole tiles passes through the tiles' centres, and the centre already stands for the whole Sim
// standing there, so growing the box again would count a Sim's half-width twice: here a tile is
// shut when the object's own footprint box covers that tile's centre.
// Ours shut the whole tile of anything in the way. This is not simply looser: a part placed on a
// tile's edge rather than its centre (x16 a multiple of 16, as stair pads and other set pieces are)
// has a box that straddles two tiles and covers the centre of only the earlier one, so such a part
// shuts a different tile than before, and growing the box by 3 as well shut both of them (which is
// what made Lana miss the Studio Town stair pads: +520 route failures over the 81-lot survey, 578
// of them on lot 82). What the rule is for is the parts whose footprint keeps clear of the tile's
// centre altogether, 92 definitions' worth: the corner parts of the big trees added by Livin' Large
// onwards (footprint mask 0xcc00 and its turns, a 4x4 box in the tile's corner, with
// allow-intersection cleared in TreesHD, Trees4, TreesUnleashed and TreesSuperstar's init Common,
// where the base game's trees allow it), the grand pianos' curved parts (0x800c, 0x008c), the
// fishing pier's ends (0x00e0), a porch swing's left part, the bubble wall sculpture, the pool
// ladder's out-of-pool part, the toy boxes and the cockatoo's stand.
// TS_FOOTPRINT_TILES_OLD=1: the whole tile, as before.
// (Built once a tick a storey with the rest of `kept` below: nothing here runs per plan but the
// handful of objects take_off gives back.)
int blocked_tiles(const Entity &e, int grid_size, int (&tx)[16], int (&ty)[16])
{
    static const bool whole_tile = TS_ENV("TS_FOOTPRINT_TILES_OLD") != nullptr;
    const int x = e.tile_x(), y = e.tile_y();
    if (whole_tile) {
        if (x < 0 || y < 0 || x >= grid_size || y >= grid_size)
            return 0;
        tx[0] = x, ty[0] = y;
        return 1;
    }
    const Footprint f = footprint(e, e.x16, e.y16, e.direction);
    const int x0 = f.x0, y0 = f.y0, x1 = f.x1, y1 = f.y1;
    if (x1 <= x0 || y1 <= y0)
        return 0;
    const int ax = std::max(0, x0 / 16), bx = std::min(grid_size - 1, x1 / 16);
    const int ay = std::max(0, y0 / 16), by = std::min(grid_size - 1, y1 / 16);
    int n = 0;
    for (int t = ay; t <= by && n < 16; t++)
        for (int s = ax; s <= bx && n < 16; s++) {
            const int cx = s * 16 + 8, cy = t * 16 + 8;   // the tile's centre, where a way over tiles passes
            if (cx >= x0 && cx < x1 && cy >= y0 && cy < y1)
                tx[n] = s, ty[n] = t, n++;
        }
    return n;
}

// An object the flags put in the way is asked once more before it counts as an obstacle: its own
// "allow intersection" routine, entry 5, and a yes leaves it out of this walker's way. The exe's
// planner asks, so does its
// one-object test and the walk's own collision test, which runs the
// mover's own routine as well. All three pass the walker's id as the
// stack object and no parameters.
// The game leans on it for the tiles an object keeps for the Sims who work or play in them. Asked
// over the 81 lots (TS_ENTRY5_LIST=1: who has the routine, and what it answers), the ones that let
// somebody through are the bars', the food counters' and carts' and the front desks' Reserve tiles,
// the dining podiums' back tile, the restaurants' expensive tables, the snow and water balloon
// forts' spacers, the movie, soap opera, photo shoot and music video sets, the oxygen bar, the prize
// booths, the pool slide's water tiles and the pool ladder in the pool; at lot 27's restaurant the
// bar's two Reserve tiles and the podium's back tile let the staff through and turned the guests
// down. Ours asked nobody, so with the flags' rule above now shutting those reserve tiles the staff
// were shut out of the tiles they stand on. TS_ENTRY5_OLD=1: not asked, as before.
// The answers are kept for the tick: a walker plans several times a tick and a plan looks at every
// object in the room, so a tree run per object per plan would be far too slow. Only the objects that
// name a routine for entry 5 are asked at all, a handful of the lot's 650.
bool lets_walk_through(Vm &vm, const Entity &obstacle, const Entity &walker)
{
    static const bool old = TS_ENV("TS_ENTRY5_OLD") != nullptr;
    if (old || obstacle.person || obstacle.entry_points.size() <= 5 || obstacle.entry_points[5].action < 256)
        return false;
    static struct {
        const Vm *vm = nullptr;
        uint32_t ticks = 0;
        uint64_t edits = 0;
        std::vector<std::pair<uint32_t, bool>> said;   // the obstacle and the walker, and the answer
    } kept;
    if (kept.vm != &vm || kept.ticks != vm.ticks || kept.edits != vm.edits) {
        kept.vm = &vm;
        kept.ticks = vm.ticks;
        kept.edits = vm.edits;
        kept.said.clear();
    }
    const uint32_t key = uint32_t(uint16_t(obstacle.id)) << 16 | uint16_t(walker.id);
    for (const auto &s : kept.said)
        if (s.first == key)
            return s.second;
    const bool yes = const_cast<Entity &>(obstacle).run_entry(vm, 5, true, int16_t(walker.id), nullptr);
    kept.said.push_back({ key, yes });
    if (TS_ENV("TS_ENTRY5_LIST")) {   // debug: which objects in the way have the routine, and what it says
        static std::set<std::string> told;
        const std::string what = (obstacle.info ? obstacle.info->label : std::string("?")) +
                                 (yes ? ": lets a walker through" : ": in the way all the same");
        if (told.insert(what).second)
            std::printf("entry 5: %s\n", what.c_str());
    }
    return yes;
}

// Whether a step from (x, y) by (dx, dy) (one of the 4 directions) crosses a wall.
bool crosses_wall(const Grid &g, int x, int y, int dx, int dy)
{
    if (dx == -1)
        return g.wall_x[g.at(x, y)];
    if (dx == 1)
        return g.wall_x[g.at(x + 1, y)];
    if (dy == -1)
        return g.wall_y[g.at(x, y)];
    return g.wall_y[g.at(x, y + 1)];
}

// `objects_block` false: walls and water only (a Sim boxed in by objects stepping out).
Grid make_grid(Vm &vm, const Entity &walker, int level, int goal_x, int goal_y, const Entity *target = nullptr,
               bool objects_block = true, bool people_block = true, bool target_free = false, bool off_standing = true)
{
    const auto t0 = ts::FastClock::now();
    // The object the walker stands on, if any: its parts don't block the way off it.
    const Entity *standing_on = nullptr;
    for (auto &up : vm.entities)
        if (!up->dead && !up->person && up->in_world() && !up->container && up->level == walker.level &&
            up->tile_x() == walker.tile_x() && up->tile_y() == walker.tile_y() && !up->group.empty() &&
            !(up->entry_points.size() > 15 && up->entry_points[15].action != 0)) {   // (not stairs: just off them, the
                                                                                     // whole staircase went see-through: the maid walked through it)
            standing_on = up.get();
            break;
        }
    Grid g;
    // The whole 64x64 array: the street and its pavement lie past the lot's own size, and
    // Sims walk there to cars (a cab's door on the street at y 53 of House05, size 52).
    g.size = kLotArraySize;
    const size_t n = size_t(g.size) * size_t(g.size);
    const int lot_level = level - 1;
    if (lot_level < 0 || lot_level >= kLotLevels || vm.lot.walls[lot_level].empty()) {
        g.solid.assign(n, 0);
        g.wall_x.assign(n + size_t(g.size) + 1, 0);
        g.wall_y.assign(n + size_t(g.size) + 1, 0);
        return g;
    }
    // A swimmer keeps to the water, everyone else to dry land (ladders and diving
    // boards are the way between, as portals).
    const int swimming = vm.water_walker(walker);
    // What every plan this tick on this storey shares, made once: the walls and water, doors
    // opening their wall, and how many solid objects stand on each tile. Each plan copies it and
    // takes off what doesn't block its walker (the goal, the object it's going to use, the one it
    // stands on). Made for every plan, with 650 objects at Solana it was most of a plan's 25-35 ms
    // on the Vita (the chef's every few seconds).
    static struct {
        const Vm *vm = nullptr;
        int level = -1;
        uint32_t ticks = 0, lot_version = 0;
        uint64_t edits = 0;
        int swimming = 0;
        std::vector<uint8_t> solid, wall_x, wall_y, blockers;
        std::vector<int16_t> asked;   // the ones in the way that name a routine for entry 5 (lets_walk_through)
    } kept;
    if (kept.vm != &vm || kept.level != level || kept.ticks != vm.ticks || kept.lot_version != vm.lot_version ||
        kept.edits != vm.edits || kept.swimming != swimming) {
        kept.vm = &vm;
        kept.level = level;
        kept.ticks = vm.ticks;
        kept.lot_version = vm.lot_version;
        kept.edits = vm.edits;
        kept.swimming = swimming;
        kept.solid.assign(n, 0);
        kept.wall_x.assign(n + size_t(g.size) + 1, 0);
        kept.wall_y.assign(n + size_t(g.size) + 1, 0);
        kept.blockers.assign(n, 0);
        kept.asked.clear();
        const std::vector<uint8_t> piers = walkable_water(vm, level);
        // Walls, by the edge they stand on.
        for (int y = 0; y < g.size; y++)
            for (int x = 0; x < g.size; x++) {
                const WallTile &w = vm.lot.wall(x, y, lot_level);
                if (w.segments & WallTopLeft)
                    kept.wall_x[g.at(x, y)] = 1;
                if (w.segments & WallTopRight)
                    kept.wall_y[g.at(x, y)] = 1;
                if ((w.segments & WallBottomRight) && x + 1 < g.size)
                    kept.wall_x[g.at(x + 1, y)] = 1;
                if ((w.segments & WallBottomLeft) && y + 1 < g.size)
                    kept.wall_y[g.at(x, y + 1)] = 1;
                if (w.segments & (WallHorizontalDiag | WallVerticalDiag))
                    kept.solid[g.at(x, y)] = 1;
                if (water_blocks(vm.lot.floor(x, y, lot_level), swimming, piers[size_t(x + y * kLotArraySize)]))
                    kept.solid[g.at(x, y)] = 1;
            }
        // Doors open their wall; solid objects are counted on their tile.
        for (auto &up : vm.entities) {
            const Entity &e = *up;
            if (e.dead || e.person || !e.in_world() || e.container || e.level != level)
                continue;
            const int x = e.tile_x(), y = e.tile_y();
            if (!g.in(x, y))
                continue;
            const uint16_t flags2 = uint16_t(e.value(VarFlagField2));
            if (flags2 & kArchitecturalDoor) {
                const int placement = e.value(VarWallPlacementFlags);
                const int facing = (e.direction / 2) % 4;
                for (int k = 0; k < 4; k++) {
                    if (!(placement & (1 << k)))
                        continue;
                    switch ((facing + k) % 4) {
                    case 0: kept.wall_y[g.at(x, y)] = 0; break;
                    case 1: if (x + 1 < g.size) kept.wall_x[g.at(x + 1, y)] = 0; break;
                    case 2: if (y + 1 < g.size) kept.wall_y[g.at(x, y + 1)] = 0; break;
                    case 3: kept.wall_x[g.at(x, y)] = 0; break;
                    }
                }
                continue;
            }
            if (blocks_walking(e)) {
                // Who to ask about this walker when a plan is made (its answer can't be shared between
                // walkers, so the count above is of all of them and each plan takes its own off below).
                if (e.entry_points.size() > 5 && e.entry_points[5].action >= 256)
                    kept.asked.push_back(int16_t(e.id));
                int tx[16], ty[16];
                const int n_tiles = blocked_tiles(e, g.size, tx, ty);
                for (int k = 0; k < n_tiles; k++)
                    if (kept.blockers[g.at(tx[k], ty[k])] < 255)
                        kept.blockers[g.at(tx[k], ty[k])]++;
            }
        }
    }
    g.solid = kept.solid;
    g.wall_x = kept.wall_x;
    g.wall_y = kept.wall_y;
    if (objects_block) {
        std::vector<uint8_t> blockers = kept.blockers;
        // The ones whose own routine lets this walker through (lets_walk_through, above): off this
        // walker's grid, as the exe's planner leaves them out of its obstacle list.
        std::vector<int16_t> freed;
        for (const int16_t id : kept.asked) {
            const Entity *e = vm.entity(id);
            if (!e || e->dead || e->person || !e->in_world() || e->container || e->level != level ||
                !blocks_walking(*e) || !lets_walk_through(vm, *e, walker))
                continue;
            freed.push_back(id);
            int tx[16], ty[16];   // the same tiles the count was made from
            const int n_tiles = blocked_tiles(*e, g.size, tx, ty);
            for (int k = 0; k < n_tiles; k++)
                if (blockers[g.at(tx[k], ty[k])] > 0)
                    blockers[g.at(tx[k], ty[k])]--;
        }
        // What we are going to use, and what we are getting off (a bed): not in the way.
        auto take_off = [&](const Entity *of) {
            if (!of)
                return;
            auto one = [&](const Entity &e) {
                if (e.dead || e.person || !e.in_world() || e.container || e.level != level || !blocks_walking(e) ||
                    std::find(freed.begin(), freed.end(), int16_t(e.id)) != freed.end())   // (off already, just above)
                    return;
                int tx[16], ty[16];   // the same tiles the count above was made from
                const int n_tiles = blocked_tiles(e, g.size, tx, ty);
                for (int k = 0; k < n_tiles; k++)
                    if (blockers[g.at(tx[k], ty[k])] > 0)
                        blockers[g.at(tx[k], ty[k])]--;
            };
            one(*of);
            for (const Entity *part : of->group)
                if (part && part != of)
                    one(*part);
        };
        // The object walked to stays in the way (only the goal's own tile opens, below): with all of
        // it taken off, a Sim going to the far side of a bed crossed the bed (Bella at the Goths',
        // Deedee at the Bobs', 2026-11-02). `target_free`: the way there can't be found otherwise.
        static const bool old_target = TS_ENV("TS_ROUTE_OLD") != nullptr;   // debug: the old way, to compare runs
        if (target_free || old_target)
            take_off(target);
        if (off_standing && ((!target_free && !old_target) || standing_on != target))
            take_off(standing_on);
        for (size_t i = 0; i < n; i++)
            if (blockers[i])
                g.solid[i] = 1;
        // Doors shut for this walk (their portal code failed it: use_door): not a way through.
        for (int16_t id : walker.route.shut_doors)
            if (const Entity *d = vm.entity(id)) {
                auto shut = [&](const Entity &part) {
                    if (part.level == level && g.in(part.tile_x(), part.tile_y()))
                        g.solid[g.at(part.tile_x(), part.tile_y())] = 1;
                };
                shut(*d);
                for (const Entity *part : d->group)
                    if (part)
                        shut(*part);
            }
        if (g.in(goal_x, goal_y))   // where we are going, even if something is there (a chair)
            g.solid[g.at(goal_x, goal_y)] = kept.solid[g.at(goal_x, goal_y)];
    }
    // Other Sims fill their tile too, as the original's planner counts them (and its
    // one-object test): within three tiles of the walker, in the same room, walking or not; not
    // seated or held (their seat or slot counts), nor ghosts, nor the one we go to, nor one
    // already overlapping the walker. Sims further off are met on the way (see walk_blocked).
    static const bool people_pass = TS_ENV("TS_PEOPLE_PASS") != nullptr;   // debug: the old way, Sims through Sims
    const uint16_t walker_room = vm.room_at(walker.level, walker.tile_x(), walker.tile_y());
    if (objects_block && people_block && !people_pass)
        for (auto &up : vm.entities) {
            const Entity &e = *up;
            if (e.dead || !e.person || !e.in_world() || e.container || e.level != level || &e == &walker ||
                &e == target || is_ghost(e) || &e == vm.route_ignore_person)
                continue;
            const float ddx = float(e.x16 - walker.x16) / 16, ddy = float(e.y16 - walker.y16) / 16;
            // The one the walk is blocked by counts wherever it stands (a doorway's tile is the other
            // room's): planned again without it, the way led back to the same door and the walker
            // went round in circles instead of taking the longer way (the 2026-11-01 report).
            const bool blocker = walker.route.blocked_by != 0 && walker.route.blocked_by == e.id;
            if (!blocker && (ddx * ddx + ddy * ddy > 9.0f || (std::abs(e.x16 - walker.x16) < 6 && std::abs(e.y16 - walker.y16) < 6) ||
                             vm.room_at(e.level, e.tile_x(), e.tile_y()) != walker_room))
                continue;
            const int x = e.tile_x(), y = e.tile_y();
            if (!g.in(x, y) || (x == goal_x && y == goal_y) || (x == walker.tile_x() && y == walker.tile_y()))
                continue;
            g.solid[g.at(x, y)] = 1;
        }
    vm.route_grid_ms += std::chrono::duration<double, std::milli>(ts::FastClock::now() - t0).count();
    return g;
}

} // namespace

// Water, to the planners: the pool (kFloorPool) is a swimmer's and only a swimmer's; the Water
// Tool's water (kFloorWater: Vacation's lakes and ponds) nobody swims in, and a walker crosses it only
// on something placed in the water to be walked on (the fishing pier's parts: placement flags "on
// water" or "requires water", not in the way of walking). Ours took the pond for a pool: a Sim at the
// pier's end was a swimmer, swam on the spot and could plan no way back to land (lot 40, Mortimer:
// "Goto Shack" failed 78 times, 2026-11-06), and nobody could walk out on the pier at all.
// TS_LAKE_OLD=1: the pond as a pool, as before.
std::vector<uint8_t> walkable_water(const Vm &vm, int level)
{
    constexpr int kOnWater = 1 << 2, kRequireWater = 1 << 13;   // (buy.cpp's placement flags)
    std::vector<uint8_t> on(size_t(kLotArraySize) * kLotArraySize, 0);
    static const bool lake_old = TS_ENV("TS_LAKE_OLD") != nullptr;
    if (lake_old)
        return on;
    for (auto &up : vm.entities) {
        const Entity &e = *up;
        if (e.dead || e.person || !e.in_world() || e.container || e.level != level)
            continue;
        const int x = e.tile_x(), y = e.tile_y();
        if (x < 0 || y < 0 || x >= kLotArraySize || y >= kLotArraySize)
            continue;
        if ((e.value(VarPlacementFlags) & (kOnWater | kRequireWater)) && !blocks_walking(e))
            on[size_t(x + y * kLotArraySize)] = 1;
    }
    return on;
}

// Solid to this walker for its water: a swimmer keeps to the water, a walker to land (and piers).
// `swimming` as Vm::water_walker gives it: 0 a walker, 1 a swimmer, 2 an animal in a pool's water, to
// whom no water and no land is solid, so that it walks out.
bool water_blocks(uint16_t floor, int swimming, bool pier)
{
    static const bool lake_old = TS_ENV("TS_LAKE_OLD") != nullptr;
    if (swimming == 2)
        return false;
    if (floor == kFloorPool)
        return !swimming;
    if (floor == kFloorWater)
        return lake_old ? !swimming : swimming || !pier;
    return swimming != 0;
}

// The rest of a walk under way crosses something built across it since it was planned (Vm::lot_version moved
// on): water solid to its walker, a wall, or a diagonal wall's tile. The planner's own grid of walls and water
// (doors opening their walls, as for any plan; no objects, no people), the way walked tile by tile, sampled
// every half tile from where the walker stands: a tile entered that is solid, or a wall edge crossed. A step
// across a corner is blocked only if both ways round it are. The walker's own tile is not counted.
// (The walk under way, not a new one: what a plan made now would see is the planner's own business.)
bool path_crosses_new_obstacle(Vm &vm, const Entity &walker)
{
    const auto &route = walker.route;
    const int level = walker.level, lot_level = level - 1;
    if (route.next >= route.path.size() || lot_level < 0 || lot_level >= kLotLevels || vm.lot.walls[size_t(lot_level)].empty())
        return false;
    const Grid g = make_grid(vm, walker, level, -1, -1, nullptr, false, false, false, false);
    auto solid = [&](int x, int y) { return g.in(x, y) && g.solid[g.at(x, y)]; };
    auto blocked = [&](int x, int y, int dx, int dy) {
        if (!g.in(x, y) || !g.in(x + dx, y + dy))
            return false;
        if (dx != 0 && dy != 0) {
            const bool one = crosses_wall(g, x, y, dx, 0) || solid(x + dx, y) || crosses_wall(g, x + dx, y, 0, dy);
            const bool other = crosses_wall(g, x, y, 0, dy) || solid(x, y + dy) || crosses_wall(g, x, y + dy, dx, 0);
            return one && other;
        }
        return crosses_wall(g, x, y, dx, dy);
    };
    const int own_x = walker.tile_x(), own_y = walker.tile_y();
    int cx = own_x, cy = own_y;
    double x = walker.x16, y = walker.y16;
    for (size_t k = route.next; k < route.path.size(); k++) {
        const double tx = route.path[k].first, ty = route.path[k].second;
        const int steps = std::max(1, int(std::hypot(tx - x, ty - y) / 8.0));
        for (int s = 1; s <= steps; s++) {
            const int px = int((x + (tx - x) * s / steps) / 16), py = int((y + (ty - y) * s / steps) / 16);
            if (px == cx && py == cy)
                continue;
            // From tile to tile, one step at a time (a half-tile sample moves at most one tile each way).
            while (cx != px || cy != py) {
                const int dx = px > cx ? 1 : px < cx ? -1 : 0, dy = py > cy ? 1 : py < cy ? -1 : 0;
                if (blocked(cx, cy, dx, dy) || (!(cx + dx == own_x && cy + dy == own_y) && solid(cx + dx, cy + dy)))
                    return true;
                cx += dx, cy += dy;
            }
        }
        x = tx, y = ty;
    }
    return false;
}

// In the way of a walking Sim, as the exe asks it. Every place that asks reads object data 8 the
// same way: the walk's own collision test (reached from a step
// of the walk through the walker's placement test), the route planner's obstacle list,
// its one-object test
// and "what on this tile is in the way". A flat object (zero
// extent, bit 2) is in the way only when it says people may not walk through it (bit 1); anything
// else is in the way unless it allows them (bit 4). Nothing in the exe tests "can walk" (bit 3),
// and no object in the game ever sets or clears it (every Flags write in Objects.far and the seven
// expansions: bits 1, 2, 4, 5, 9, 10, 11, 12 and 13 only), so taking it out changes nothing by itself.
// Ours let every zero-extent object through, and the game's code sets bit 1 together with bit 2 on
// the things it means nobody to cross: the bar's and the beach bar's own tiles (Bar init Common),
// the gypsy's register (CashRegisterGypsy), the child's stepstool, the clock posts, the pet reserve
// tiles (BunnyRabbit/Snake/Toad "init - reserve"), the pedestrian markers (NeighborhoodPedMarker
// and VacationPedMarker Init), the fishing pier's roped water, the pool slide's first water tile,
// the spa steamer's dead part and Studio Town's "Tree No Walk" set piece. Sims walked over all of
// those. TS_FOOTPRINT_FLAGS_OLD=1: the old test (zero extent, can-walk or allow-intersection pass).
//
// Doors and windows are left out before the flags are looked at, which the exe does not do: its
// door objects set allow-intersection in their own init (Doors init common) and its windows are
// zero-extent without bit 1, so for the game's own doors and windows this test says the same thing
// either way. A few expansions' window trees (Windows6, WindowsMagic, WindowsSuperstar,
// WindowsUnleashed "Init & Load flags") can leave bit 1 on, and a window that blocked would shut
// its whole tile inside the wall here, so this stays until the planner's tiles are the exe's boxes.
bool blocks_walking(const Entity &e)
{
    const uint16_t flags2 = uint16_t(e.value(VarFlagField2));
    if (flags2 & (kArchitecturalDoor | kArchitecturalWindow))
        return false;
    const uint16_t flags = uint16_t(e.value(VarFlags));
    static const bool flags_old = TS_ENV("TS_FOOTPRINT_FLAGS_OLD") != nullptr;
    if (flags_old)
        return !(flags & (FlagHasZeroExtent | kFlagCanWalk | kFlagAllowPersonIntersection));
    if (flags & FlagHasZeroExtent)
        return (flags & kFlagDisallowPersonIntersection) != 0;
    return !(flags & kFlagAllowPersonIntersection);
}

std::string route_map(Vm &vm, const Entity &walker, int level, int x0, int y0, int x1, int y1)
{
    // Two characters a tile: the tile ('#' solid, '.' free), then its west edge ('|' wall).
    // Rows alternate: the north edges ('-' wall), then the tiles.
    Grid g = make_grid(vm, walker, level, -1, -1);
    std::string out;
    for (int y = y0; y <= y1; y++) {
        std::string edges = "    ", tiles = std::to_string(y);
        while (tiles.size() < 4)
            tiles += ' ';
        for (int x = x0; x <= x1; x++) {
            if (!g.in(x, y)) {
                edges += "  ";
                tiles += "  ";
                continue;
            }
            edges += g.wall_y[g.at(x, y)] ? "--" : "  ";
            tiles += g.wall_x[g.at(x, y)] ? '|' : ' ';
            const uint16_t floor = level >= 1 && level <= kLotLevels ? vm.lot.floor(x, y, level - 1) : 0;
            const bool water = floor == kFloorPool || floor == kFloorWater;   // '~' water, '=' water in the way
            tiles += g.solid[g.at(x, y)] ? (water ? '=' : '#') : (water ? '~' : '.');
        }
        out += edges + "\n" + tiles + "\n";
    }
    return out;
}

std::vector<float> walk_costs(Vm &vm, const Entity &walker, const std::vector<std::pair<int, int>> &tiles,
                              const Entity *target)
{
    std::vector<float> out(tiles.size(), 1e30f);
    if (tiles.empty())
        return out;
    if (is_ghost(walker) && !TS_ENV("TS_GHOST_ROUTE_OLD")) {   // straight there (find_path)
        for (size_t i = 0; i < tiles.size(); i++) {
            const float dx = float(tiles[i].first - walker.tile_x()), dy = float(tiles[i].second - walker.tile_y());
            out[i] = std::sqrt(dx * dx + dy * dy);
        }
        return out;
    }
    return walk_costs_from(vm, walker, walker.level, walker.tile_x(), walker.tile_y(), tiles, target);
}

std::vector<float> walk_costs_from(Vm &vm, const Entity &walker, int level, int sx, int sy,
                                   const std::vector<std::pair<int, int>> &tiles, const Entity *target)
{
    std::vector<float> out(tiles.size(), 1e30f);
    if (tiles.empty())
        return out;
    Grid g = make_grid(vm, walker, level, -1, -1, target);
    const auto t_search = ts::FastClock::now();
    vm.route_plans++;
    if (!g.in(sx, sy))
        return out;
    for (const auto &[x, y] : tiles)
        if (g.in(x, y))
            g.solid[g.at(x, y)] = 0;   // the spots were checked free for standing on
    g.solid[g.at(sx, sy)] = 0;
    const size_t n = size_t(g.size) * size_t(g.size);
    std::vector<float> cost(n, 1e30f);
    static const int kDirs[8][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 }, { 1, 1 }, { 1, -1 }, { -1, 1 }, { -1, -1 } };
    auto can_step = [&](int x, int y, const int d[2]) {
        const int nx = x + d[0], ny = y + d[1];
        if (!g.in(nx, ny) || g.solid[g.at(nx, ny)])
            return false;
        if (d[0] != 0 && d[1] != 0) {
            if (g.solid[g.at(nx, y)] || g.solid[g.at(x, ny)])
                return false;
            return !(crosses_wall(g, x, y, d[0], 0) || crosses_wall(g, nx, y, 0, d[1]) || crosses_wall(g, x, y, 0, d[1]) ||
                     crosses_wall(g, x, ny, d[0], 0));
        }
        return !crosses_wall(g, x, y, d[0], d[1]);
    };
    // Only as far as needed: stop once every spot is settled (or 4000 tiles were looked at).
    std::vector<char> wanted(n, 0);
    size_t left = 0;
    for (const auto &[x, y] : tiles)
        if (g.in(x, y) && !wanted[g.at(x, y)]) {
            wanted[g.at(x, y)] = 1;
            left++;
        }
    using Node = std::pair<float, int>;
    std::priority_queue<Node, std::vector<Node>, std::greater<Node>> open;
    cost[g.at(sx, sy)] = 0;
    open.push({ 0.0f, int(g.at(sx, sy)) });
    int settled = 0;
    while (!open.empty() && left > 0 && settled < 4000) {
        const auto [c0, i] = open.top();
        open.pop();
        if (c0 > cost[size_t(i)] + 1e-3f)
            continue;
        settled++;
        if (wanted[size_t(i)]) {
            wanted[size_t(i)] = 0;
            left--;
        }
        const int x = i % g.size, y = i / g.size;
        for (const auto &d : kDirs) {
            if (!can_step(x, y, d))
                continue;
            const size_t ni = g.at(x + d[0], y + d[1]);
            const float c = c0 + ((d[0] != 0 && d[1] != 0) ? 1.4142f : 1.0f);
            if (c < cost[ni]) {
                cost[ni] = c;
                open.push({ c, int(ni) });
            }
        }
    }
    for (size_t k = 0; k < tiles.size(); k++)
        if (g.in(tiles[k].first, tiles[k].second))
            out[k] = cost[g.at(tiles[k].first, tiles[k].second)];
    vm.route_search_ms += std::chrono::duration<double, std::milli>(ts::FastClock::now() - t_search).count();
    return out;
}

// ---- the planner in sixteenths (TS_ROUTE_RECT) ------------------------------------------------
//
// The original's planner (FreeSO's VMRectRouter is the same idea): the
// obstacles of the walker's room as rectangles in sixteenths, the free space between them cut into
// rectangles as the search goes (rect_router.h). What becomes an obstacle, as the exe builds its
// lists (the walls, then the objects and people):
//  - walls: lines on the tile edges (and a diagonal wall as four boxes), grown by 3 each way (as
//    FreeSO; the exe's own figure read as 7 is uncertain, and 7 failed 29% more
//    walks on the 81-lot survey, 2026-11-06: TS_RECT_WALL_GROW=<n> to try others), none where a
//    door opens the edge;
//  - the room's fence: its tiles' bounding box grown one tile, and every tile inside that box
//    belonging to another room (a door's tile excepted), grown by 3;
//  - objects: each part's footprint (OBJD tile width and footprint mask), grown by
//    3 (half a Sim's box); not doors, windows, allow-intersection ones, nor flat ones that don't
//    say people may not cross them (blocks_walking); a door the walk found shut (shut_doors) as
//    its footprint;
//  - people: in the room within three tiles, standing (not seated, held, a ghost, the target or
//    the one the plan is asked to ignore): their box grown by 3;
//  - water for a walker, land for a swimmer: the tiles.
// An obstacle strictly containing the start or the goal is left out (the exe skips those
// overlapping the walker's own rect; a spot within the object's own footprint is reachable across
// it, as the tile planner's "across" grid). Rooms: this plans within the walker's room; a walk to
// another room takes its rooms and doors from the tile planner and each room's stretch from here
// (rect_join, below).
namespace {

int rect_wall_grow()
{
    static const int grow = [] {
        const char *v = TS_ENV("TS_RECT_WALL_GROW");
        return v ? std::clamp(std::atoi(v), 0, 8) : 3;
    }();
    return grow;
}

// 0: not for this planner (another room, a ghost, no walls); 1: a path; -1: none found.
// A room's obstacles that only build/buy mode changes (Vm::lot_version, Vm::edits): its tiles'
// bounding box grown one tile, the fence on that ring, walls (none where a door opens the edge),
// other rooms' tiles (door tiles excepted) and water. Made the first time a room is planned in and
// kept till the lot changes.
struct RoomObstacles {
    int level = 0;
    uint16_t room = 0;
    int swimming = 0;
    int tx0 = 0, ty0 = 0, tx1 = 0, ty1 = 0, tiles = 0;
    RRect bounds;
    std::vector<std::pair<RRect, char>> rects;
    RectLayer layer;   // the same, indexed once for the router
};

const RoomObstacles *room_obstacles(Vm &vm, int level, uint16_t room, int swimming)
{
    static struct {
        const Vm *vm = nullptr;
        uint32_t lot_version = 0;
        uint64_t edits = 0;
        int wgrow = -1;
        std::vector<std::unique_ptr<RoomObstacles>> rooms;
    } kept;
    const int wgrow = rect_wall_grow();
    if (kept.vm != &vm || kept.lot_version != vm.lot_version || kept.edits != vm.edits || kept.wgrow != wgrow) {
        kept.vm = &vm;
        kept.lot_version = vm.lot_version;
        kept.edits = vm.edits;
        kept.wgrow = wgrow;
        kept.rooms.clear();
    }
    for (const auto &r : kept.rooms)
        if (r->level == level && r->room == room && r->swimming == swimming)
            return r.get();
    const int lot_level = level - 1, size = kLotArraySize, grow = 3;
    auto made = std::make_unique<RoomObstacles>();
    RoomObstacles &o = *made;
    o.level = level, o.room = room, o.swimming = swimming;
    int tx0 = size, ty0 = size, tx1 = -1, ty1 = -1;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++)
            if (vm.room_at(level, x, y) == room) {
                tx0 = std::min(tx0, x), ty0 = std::min(ty0, y), tx1 = std::max(tx1, x), ty1 = std::max(ty1, y);
                o.tiles++;
            }
    if (tx1 < 0)
        return nullptr;
    tx0 = std::max(0, tx0 - 1), ty0 = std::max(0, ty0 - 1), tx1 = std::min(size - 1, tx1 + 1), ty1 = std::min(size - 1, ty1 + 1);
    o.tx0 = tx0, o.ty0 = ty0, o.tx1 = tx1, o.ty1 = ty1;
    const RRect bounds{ tx0 * 16 - 16, ty0 * 16 - 16, (tx1 + 1) * 16 + 16, (ty1 + 1) * 16 + 16 };
    o.bounds = bounds;
    auto add = [&](RRect r, char kind) { o.rects.push_back({ r, kind }); };
    add({ bounds.x0, bounds.y0, bounds.x1, bounds.y0 + 16 }, 'F');
    add({ bounds.x0, bounds.y1 - 16, bounds.x1, bounds.y1 }, 'F');
    add({ bounds.x0, bounds.y0, bounds.x0 + 16, bounds.y1 }, 'F');
    add({ bounds.x1 - 16, bounds.y0, bounds.x1, bounds.y1 }, 'F');
    // Doors' open edges and tiles (as make_grid reads them).
    std::vector<uint8_t> door_tile(size_t(size) * size, 0), open_x(size_t(size) * size + size + 1, 0), open_y(size_t(size) * size + size + 1, 0);
    auto at = [size](int x, int y) { return size_t(x + y * size); };
    for (auto &up : vm.entities) {
        const Entity &e = *up;
        if (e.dead || e.person || !e.in_world() || e.container || e.level != level)
            continue;
        const int x = e.tile_x(), y = e.tile_y();
        if (x < 0 || y < 0 || x >= size || y >= size)
            continue;
        if (!(uint16_t(e.value(VarFlagField2)) & kArchitecturalDoor))
            continue;
        door_tile[at(x, y)] = 1;
        const int placement = e.value(VarWallPlacementFlags);
        const int facing = (e.direction / 2) % 4;
        for (int k = 0; k < 4; k++) {
            if (!(placement & (1 << k)))
                continue;
            switch ((facing + k) % 4) {
            case 0: open_y[at(x, y)] = 1; break;
            case 1: if (x + 1 < size) open_x[at(x + 1, y)] = 1; break;
            case 2: if (y + 1 < size) open_y[at(x, y + 1)] = 1; break;
            case 3: open_x[at(x, y)] = 1; break;
            }
        }
    }
    // Walls, other rooms' tiles and water within the box.
    const std::vector<uint8_t> piers = walkable_water(vm, level);
    for (int y = ty0; y <= ty1; y++)
        for (int x = tx0; x <= tx1; x++) {
            const int px = x * 16, py = y * 16;
            if (vm.room_at(level, x, y) != room) {
                if (!door_tile[at(x, y)])
                    add({ px - grow, py - grow, px + 16 + grow, py + 16 + grow }, 'R');
                continue;
            }
            if (water_blocks(vm.lot.floor(x, y, lot_level), swimming, piers[size_t(x + y * kLotArraySize)]))
                add({ px, py, px + 16, py + 16 }, 'A');
            const WallTile &w = vm.lot.wall(x, y, lot_level);
            if (!w.segments)
                continue;
            if ((w.segments & WallTopLeft) && !open_x[at(x, y)])
                add({ px - wgrow, py - wgrow, px + wgrow, py + 16 + wgrow }, 'W');
            if ((w.segments & WallTopRight) && !open_y[at(x, y)])
                add({ px - wgrow, py - wgrow, px + 16 + wgrow, py + wgrow }, 'W');
            if ((w.segments & WallBottomRight) && !(x + 1 < size && open_x[at(x + 1, y)]))
                add({ px + 16 - wgrow, py - wgrow, px + 16 + wgrow, py + 16 + wgrow }, 'W');
            if ((w.segments & WallBottomLeft) && !(y + 1 < size && open_y[at(x, y + 1)]))
                add({ px - wgrow, py + 16 - wgrow, px + 16 + wgrow, py + 16 + wgrow }, 'W');
            const int dg = wgrow - 3;   // (the boxes below are FreeSO's, grown 3 already)
            if (w.segments & WallHorizontalDiag)   // (FreeSO VMRoomMap: four 6x6 boxes stepping 4)
                for (int k = 0; k < 4; k++)
                    add({ px + 11 - 4 * k - dg, py - 1 + 4 * k - dg, px + 17 - 4 * k + dg, py + 5 + 4 * k + dg }, 'W');
            if (w.segments & WallVerticalDiag)
                for (int k = 0; k < 4; k++)
                    add({ px - 1 + 4 * k - dg, py - 1 + 4 * k - dg, px + 5 + 4 * k + dg, py + 5 + 4 * k + dg }, 'W');
        }
    o.layer.build(bounds, o.rects);
    kept.rooms.push_back(std::move(made));
    return kept.rooms.back().get();
}

int rect_plan(Vm &vm, const Entity &walker, int from_x16, int from_y16, int16_t to_x16, int16_t to_y16,
              std::vector<std::pair<int16_t, int16_t>> &out, const Entity *target)
{
    static RectRouter router;   // (its storage kept between plans)
    static const bool prof = TS_ENV("TS_RECT_PROF") != nullptr;   // debug: where a plan's time goes
    static double prof_ms[4] = {};
    static long prof_n = 0, prof_obst = 0, prof_exp = 0;
    const auto p0 = ts::FastClock::now();
    auto since = [](ts::FastClock::time_point t) { return std::chrono::duration<double, std::milli>(ts::FastClock::now() - t).count(); };
    const int level = walker.level, lot_level = level - 1;
    if (lot_level < 0 || lot_level >= kLotLevels || vm.lot.walls[lot_level].empty())
        return 0;
    const int stx = from_x16 / 16, sty = from_y16 / 16, gtx = to_x16 / 16, gty = to_y16 / 16;
    const int size = kLotArraySize;
    if (stx < 0 || sty < 0 || gtx < 0 || gty < 0 || stx >= size || sty >= size || gtx >= size || gty >= size)
        return 0;
    const uint16_t room = vm.room_at(level, stx, sty);
    if (room == 0 || vm.room_at(level, gtx, gty) != room)
        return 0;
    const int swimming = vm.water_walker(walker);
    const int grow = 3;
    // What doesn't move between build/buy edits: the room's bounds and tiles, its fence, walls,
    // other rooms' tiles and water, made once a room and kept (made for every plan it was three
    // quarters of a plan's time, 6-9 ms a plan on the Vita downtown).
    const RoomObstacles *fixed = room_obstacles(vm, level, room, swimming);
    if (!fixed)
        return 0;
    const int tx0 = fixed->tx0, ty0 = fixed->ty0, tx1 = fixed->tx1, ty1 = fixed->ty1, tiles = fixed->tiles;
    const RRect bounds = fixed->bounds;
    const double p_setup = prof ? since(p0) : 0;
    const auto p1 = ts::FastClock::now();
    const int sx = from_x16, sy = from_y16, gx = to_x16, gy = to_y16;
    router.begin(bounds, &fixed->layer);
    // An obstacle the walker stands in or goes into: cut back by its grown margin so the point is on
    // its edge, and left out only if the point is inside the thing itself (a spot within an object's
    // own footprint, reached across it). Ours left every such obstacle out whole: a Sim standing
    // within 3 sixteenths of a counter, or of a wall, was routed straight through it (Store Clerk
    // Ian inside the pet shop's counter, the user's report, 2026-11-06). Off for now (TS_RECT_CLEAR=1:
    // on): Ian's case turned out the game's own (the register clerk's "goto relative" location -2 is
    // the register's own tile, on the counter, in the exe too), and with it failed walks
    // rose 7% on the survey with no fewer walks into solid objects (run_vm TS_OVERLAP=4).
    static const bool clear_old = TS_ENV("TS_RECT_CLEAR") == nullptr;
    const int margin = clear_old ? 0 : std::max(grow, rect_wall_grow());
    router.clear_fixed_at(sx, sy, gx, gy, margin);
    // Another Sim the walker stands within the grown margin of (closer than two boxes and the grow):
    // only the margin is given up, back to where the walker stands; the Sim still stands there. Left
    // out whole (margin 0), the plan ran a sixteenth or two past them, where the walk's own test (the
    // two boxes) stops the walker: planned again the same way, for ever (lot 26's diner, 2026-11-14:
    // a guest beside the waiter in the aisle, both waiting on each other for hours). TS_PERSON_CLEAR_OLD=1:
    // as before.
    static const bool person_clear_old = TS_ENV("TS_PERSON_CLEAR_OLD") != nullptr;
    const int person_margin = person_clear_old ? margin : std::max(margin, grow);
    auto add = [&](RRect r, char kind) {
        const int m = kind == 'P' ? person_margin : margin;
        if (!RectRouter::clear_point(r, sx, sy, m) || !RectRouter::clear_point(r, gx, gy, m))
            return;   // (deep inside it: not in the way)
        router.add_obstacle(r, kind);
    };
    // The doors this walk found shut: solid.
    for (const int16_t id : walker.route.shut_doors)
        if (const Entity *d = vm.entity(id); d && !d->dead && d->in_world() && d->level == level) {
            const int x = d->tile_x(), y = d->tile_y();
            if (x >= tx0 && y >= ty0 && x <= tx1 && y <= ty1)
                add({ x * 16 - grow, y * 16 - grow, x * 16 + 16 + grow, y * 16 + 16 + grow }, 'D');
        }
    // Objects and people.
    const Entity *ignored = vm.route_ignore_person;
    static const bool penalty_off = TS_ENV("TS_ROUTE_PENALTY") == nullptr;   // (off by default: below)
    static std::vector<RRect> penalties;   // (passable at a cost: below)
    penalties.clear();
    for (auto &up : vm.entities) {
        const Entity &e = *up;
        if (e.dead || !e.in_world() || e.container || e.level != level || &e == &walker)
            continue;
        const int x = e.tile_x(), y = e.tile_y();
        if (x < tx0 || y < ty0 || x > tx1 || y > ty1)
            continue;
        if (e.person) {
            if (&e == target || is_ghost(e) || &e == ignored)
                continue;
            const bool blocker = walker.route.blocked_by != 0 && walker.route.blocked_by == e.id;
            const float ddx = float(e.x16 - sx) / 16, ddy = float(e.y16 - sy) / 16;
            if (!blocker && (ddx * ddx + ddy * ddy > 9.0f || vm.room_at(level, x, y) != room))
                continue;
            const Footprint b = person_box(e, e.x16, e.y16);
            add({ b.x0 - grow, b.y0 - grow, b.x1 + grow, b.y1 + grow }, 'P');
            continue;
        }
        if (!blocks_walking(e)) {
            // Passable but with a route penalty (object data 10: a flood, a puddle): the exe adds it at
            // cost 10 (the impassable at 0x7fffffff), below.
            // (Not doors and windows: their parts carry 1 too, but the exe's loop leaves portals out
            // before it looks; counted, every doorway cost 10 and failed walks rose 11%.)
            if (!penalty_off && e.value(VarRoutePenalty) != 0 &&
                !(uint16_t(e.value(VarFlagField2)) & (kArchitecturalDoor | kArchitecturalWindow))) {
                const Footprint f = footprint(e, e.x16, e.y16, e.direction);
                const RRect pr{ f.x0 - grow, f.y0 - grow, f.x1 + grow, f.y1 + grow };
                if (!pr.inside(sx, sy) && !pr.inside(gx, gy))
                    penalties.push_back(pr);
                if (TS_ENV("TS_PENALTY_LIST")) {   // debug: which objects carry a route penalty (once each)
                    static std::set<std::string> told;
                    if (e.info && told.insert(e.info->label).second)
                        std::printf("route penalty %d: %s\n", int(e.value(VarRoutePenalty)), e.info->label.c_str());
                }
            }
            continue;
        }
        if (lets_walk_through(vm, e, walker))   // its own routine lets this walker through: not an obstacle
            continue;
        const Footprint f = footprint(e, e.x16, e.y16, e.direction);
        add({ f.x0 - grow, f.y0 - grow, f.x1 + grow, f.y1 + grow }, 'O');
    }
    const int budget = std::min(1000, tiles + 50);   // (the exe's roomTiles x goals + 50, one goal here)
    const double p_obst = prof ? since(p1) : 0;
    const auto p2 = ts::FastClock::now();
    RectRouter::Result r = router.route(sx, sy, gx, gy, walker.direction, budget, out);
    // The penalties as the exe weighs them: a way through one costs 10 a unit inside it. Ours plans
    // without them (above), and if that way crosses one, again with them solid; the way round is
    // taken when it costs no more: its length against the direct one's plus 9 for every unit of the
    // direct one inside them. (The planner itself has no costs; the two plans give the same choice
    // for one penalty area, and only rooms with a flood or a puddle in them plan twice.)
    // Off by default (TS_ROUTE_PENALTY=1: on): with it, failed walks rose 6-7% on the survey (3375 ->
    // 3585, both seeds; Sims meeting on the ways round tree canopies, newspapers and trash piles; the
    // way round taken in 17 plans of 3333 at lot 28, 138 of 1601 at lot 73). The exe's own regions
    // cost 10 inside one search, which this two-plan stand-in only approximates.
    if (r == RectRouter::Result::Found && !penalties.empty()) {
        auto polyline = [&](const std::vector<std::pair<int16_t, int16_t>> &path, double &inside) {
            double total = 0;
            inside = 0;
            double px = sx, py = sy;
            for (const auto &[wx, wy] : path) {
                const double qx = wx, qy = wy, len = std::hypot(qx - px, qy - py);
                total += len;
                for (const RRect &pr : penalties) {   // the segment's part inside (Liang-Barsky)
                    double t0 = 0, t1 = 1;
                    const double dx = qx - px, dy = qy - py;
                    const double p[4] = { -dx, dx, -dy, dy }, q[4] = { px - pr.x0, pr.x1 - px, py - pr.y0, pr.y1 - py };
                    bool out_of = false;
                    for (int k = 0; k < 4 && !out_of; k++) {
                        if (p[k] == 0) {
                            out_of = q[k] < 0;
                            continue;
                        }
                        const double t = q[k] / p[k];
                        if (p[k] < 0)
                            t0 = std::max(t0, t);
                        else
                            t1 = std::min(t1, t);
                        out_of = t0 > t1;
                    }
                    if (!out_of)
                        inside += (t1 - t0) * len;
                }
                px = qx, py = qy;
            }
            return total;
        };
        double inside_direct = 0;
        const double direct = polyline(out, inside_direct);
        if (inside_direct > 0) {
            for (const RRect &pr : penalties)
                router.add_obstacle(pr, 'C');
            std::vector<std::pair<int16_t, int16_t>> round;
            if (router.route(sx, sy, gx, gy, walker.direction, budget, round) == RectRouter::Result::Found) {
                double unused = 0;
                const bool take = polyline(round, unused) <= direct + 9.0 * inside_direct;
                if (TS_ENV("TS_PENALTY_LIST"))   // debug
                    std::printf("route penalty: #%d %s the way round\n", int(walker.id), take ? "takes" : "refuses");
                if (take)
                    out.swap(round);
            }
        }
    }
    if (prof) {
        prof_ms[0] += p_setup, prof_ms[1] += p_obst, prof_ms[2] += since(p2);
        prof_n++, prof_obst += long(router.obstacles()), prof_exp += router.expanded();
        if (prof_n % 500 == 0)
            std::printf("rect prof: %ld plans: setup %.3f, obstacles %.3f, search %.3f ms a plan; %.0f obstacles, %.0f expanded a plan\n", prof_n,
                        prof_ms[0] / prof_n, prof_ms[1] / prof_n, prof_ms[2] / prof_n, double(prof_obst) / prof_n, double(prof_exp) / prof_n);
    }
    static const char *dump = TS_ENV("TS_RECT_DUMP");   // debug: 1 the plans that fail, 2 every plan
    if (dump && (dump[0] == '2' || r != RectRouter::Result::Found)) {
        const RRect win{ std::max(bounds.x0, std::min(sx, gx) - 48), std::max(bounds.y0, std::min(sy, gy) - 48),
                         std::min(bounds.x1, std::max(sx, gx) + 48), std::min(bounds.y1, std::max(sy, gy) + 48) };
        std::printf("rect plan #%d (%d, %d) -> (%d, %d) room %d: %s, %lu obstacles, %d expanded, %lu free rects\n%s", int(walker.id),
                    sx, sy, gx, gy, int(room), r == RectRouter::Result::Found ? "found" : r == RectRouter::Result::Budget ? "budget" : "no path",
                    (unsigned long)router.obstacles(), router.expanded(), (unsigned long)router.free_rects(), router.dump(win, 2).c_str());
        std::printf("  tiles (%d, %d)-(%d, %d), swimming %d: ~ water, . land, r another room\n", tx0, ty0, tx1, ty1, int(swimming));
        for (int y = ty0; y <= ty1; y++) {
            std::printf("  %3d ", y);
            for (int x = tx0; x <= tx1; x++) {
                const uint16_t fl = vm.lot.floor(x, y, lot_level);
                std::putchar(vm.room_at(level, x, y) != room ? 'r' : (fl == kFloorPool || fl == kFloorWater) ? '~' : '.');
            }
            std::putchar('\n');
        }
    }
    return r == RectRouter::Result::Found ? 1 : -1;
}

// A walk to another room: the tile planner's way picks the rooms and the doors (its steps across a
// door edge are what the walk's door_ahead turns into the door's own routine); each stretch of it
// within one room, from where the walk comes into the room to the tile centre it leaves by, is
// planned again in sixteenths. A stretch the planner can't find keeps the tile planner's steps.
// (The exe plans room by room the same way: the room route, then the room's own
// plan to the portal.)
// `strict`: the tile planner's way was found with objects left out (only to choose the rooms and
// doors: the walker stands where whole tiles of objects box it in, though the sixteenths leave a way
// out, the parked cars of Studio Town's lot 84); every stretch must then be planned in sixteenths, and
// the whole fails (false) if one can't be.
bool rect_join(Vm &vm, const Entity &walker, std::vector<std::pair<int16_t, int16_t>> &out, const Entity *target,
               bool strict = false)
{
    if (out.size() < 2 && !strict)
        return true;
    const int level = walker.level;
    auto room_of = [&](int x16, int y16) { return vm.room_at(level, x16 / 16, y16 / 16); };
    std::vector<std::pair<int16_t, int16_t>> joined, stretch;
    joined.reserve(out.size() * 2);
    int cx = walker.x16, cy = walker.y16;
    size_t k = 0;
    while (k < out.size()) {
        const uint16_t room = room_of(cx, cy);
        if (room == 0 || room_of(out[k].first, out[k].second) != room) {   // a step across a door
            joined.push_back(out[k]);
            cx = out[k].first, cy = out[k].second;
            k++;
            continue;
        }
        size_t e = k;
        while (e + 1 < out.size() && room_of(out[e + 1].first, out[e + 1].second) == room)
            e++;
        stretch.clear();
        const int r = e > k || strict ? rect_plan(vm, walker, cx, cy, out[e].first, out[e].second, stretch, target) : 0;
        if (r == 1)
            joined.insert(joined.end(), stretch.begin(), stretch.end());
        else {
            if (r == -1)
                vm.route_rect_failed++;
            if (strict)
                return false;
            joined.insert(joined.end(), out.begin() + long(k), out.begin() + long(e) + 1);
        }
        cx = out[e].first, cy = out[e].second;
        k = e + 1;
    }
    out.swap(joined);
    return true;
}

} // namespace

bool find_path(Vm &vm, const Entity &walker, int16_t to_x16, int16_t to_y16,
               std::vector<std::pair<int16_t, int16_t>> &out, const Entity *target)
{
    out.clear();
    const int sx = walker.tile_x(), sy = walker.tile_y();
    const int gx = to_x16 / 16, gy = to_y16 / 16;
    // A ghost: no obstacles at all on its storey, walls, objects or people, as the exe's planner
    // has none for one (its lists empty for a ghost walker): straight there. Ours routed
    // ghosts as the living, and one boxed in by a Sim in a small bathroom failed over and over (the
    // Goths' at night; the routing audit, 2026-11-04). TS_GHOST_ROUTE_OLD=1: as before.
    static const bool ghost_old = TS_ENV("TS_GHOST_ROUTE_OLD") != nullptr;
    if (is_ghost(walker) && !ghost_old) {
        out.push_back({ to_x16, to_y16 });
        return true;
    }
    // The planner in sixteenths (above); a plan it can't find (or isn't for) falls to the tile
    // planner. On since 2026-11-06 (the 81-lot survey: failed walks 5275 -> 4203, "no way" 976 ->
    // 171, starts +2.8%); TS_ROUTE_RECT=0: the tile planner alone, as before.
    static const bool rect_on = TS_ENV("TS_ROUTE_RECT") == nullptr || TS_ENV("TS_ROUTE_RECT")[0] != '0';
    if (rect_on) {
        const auto t_rect = ts::FastClock::now();
        const int r = rect_plan(vm, walker, walker.x16, walker.y16, to_x16, to_y16, out, target);
        vm.route_rect_ms += std::chrono::duration<double, std::milli>(ts::FastClock::now() - t_rect).count();
        if (r == 1) {
            vm.route_plans++;
            walker.route.plan_kind = 3;
            walker.route.plan_x = int16_t(walker.tile_x()), walker.route.plan_y = int16_t(walker.tile_y());
            return true;
        }
        if (r == -1)
            vm.route_rect_failed++;
        out.clear();
    }
    // The object underfoot stays in the way if there's a way off it without crossing it (below): a Sim
    // up from a chair pulled in, on the table's tile, had the whole table to walk over.
    Grid g = make_grid(vm, walker, walker.level, gx, gy, target, true, true, false, false);
    const auto t_search = ts::FastClock::now();
    vm.route_plans++;
    struct Timed {   // (the search's time, whichever way out)
        Vm &vm;
        ts::FastClock::time_point t;
        ~Timed() { vm.route_search_ms += std::chrono::duration<double, std::milli>(ts::FastClock::now() - t).count(); }
    } timed{ vm, t_search };
    if (!g.in(sx, sy) || !g.in(gx, gy)) {
        out.push_back({ to_x16, to_y16 });   // off the grid: just go
        return true;
    }
    if (sx == gx && sy == gy) {
        out.push_back({ to_x16, to_y16 });
        return true;
    }
    const size_t n = size_t(g.size) * size_t(g.size);
    std::vector<float> cost;
    std::vector<int> from;
    static const int kDirs[8][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 }, { 1, 1 }, { 1, -1 }, { -1, 1 }, { -1, -1 } };
    auto can_step = [&](const Grid &gr, int x, int y, const int d[2]) {
        const int nx = x + d[0], ny = y + d[1];
        if (!gr.in(nx, ny) || gr.solid[gr.at(nx, ny)])
            return false;
        if (d[0] != 0 && d[1] != 0) {
            // A diagonal needs both of its corners free and no wall on either way round.
            if (gr.solid[gr.at(nx, y)] || gr.solid[gr.at(x, ny)])
                return false;
            return !(crosses_wall(gr, x, y, d[0], 0) || crosses_wall(gr, nx, y, 0, d[1]) ||
                     crosses_wall(gr, x, y, 0, d[1]) || crosses_wall(gr, x, ny, d[0], 0));
        }
        return !crosses_wall(gr, x, y, d[0], d[1]);
    };
    // A goal in the walker's own room: a way within the room, through no door. The exe's router
    // takes the room route (portals: doors, stairs) only when the goal's room isn't the walker's
    // (its state 2: the goal's room against the walker's own); in the same room it
    // plans the room's own way (state 1). Ours planned over the whole storey and went out by one
    // door and in by another round furniture: a vacation director pacing her room was led into a
    // 4x4 room beside it and stuck there for good (lot 48).
    // Off for now (TS_ROOM_ROUTE=1: on): on its own it took the detours that were hiding how soon
    // ours gives up behind another walker, and the survey's failed walks went up 11% (5211 -> 5812,
    // pets crowding each other: "blocked, plans again, gives up"). To go on with the crowd fixed.
    // On since 2026-11-05 (TS_ROOM_ROUTE_OFF=1: off): John on his way to the toilet with Linda at the
    // sink went in by the living room's door, planned round her out through it and the bedroom, and
    // out there, with her in another room and not counted, in again: for ever (the user's report).
    // With the room's own way he asks her to move, as the original. The 81-lot survey (seed 1):
    // failed walks 6967 -> 7040, starts +0.9%, ended false -1.6%; worse at lot 56 (pets' "move
    // from filled tile") and 74 (a cafe door's queue), better at 21 and 75.
    static const bool room_route = TS_ENV("TS_ROOM_ROUTE_OFF") == nullptr;
    const uint16_t start_room = vm.room_at(walker.level, sx, sy);
    const bool same_room = room_route && start_room != 0 && start_room == vm.room_at(walker.level, gx, gy);
    auto search = [&](Grid &gr) {
        if (same_room)
            for (int y = 0; y < gr.size; y++)
                for (int x = 0; x < gr.size; x++)
                    if (vm.room_at(walker.level, x, y) != start_room)
                        gr.solid[gr.at(x, y)] = 1;
        gr.solid[gr.at(sx, sy)] = 0;   // we are standing here, whatever is here
        gr.solid[gr.at(gx, gy)] = 0;
        cost.assign(n, 1e30f);
        from.assign(n, -1);
        using Node = std::pair<float, int>;
        std::priority_queue<Node, std::vector<Node>, std::greater<Node>> open;
        auto h = [&](int x, int y) {
            const int dx = std::abs(x - gx), dy = std::abs(y - gy);
            return float(std::max(dx, dy)) + 0.4142f * float(std::min(dx, dy));
        };
        cost[gr.at(sx, sy)] = 0;
        open.push({ h(sx, sy), int(gr.at(sx, sy)) });
        while (!open.empty()) {
            const auto [f, i] = open.top();
            open.pop();
            const int x = i % gr.size, y = i / gr.size;
            if (x == gx && y == gy)
                return true;
            if (f - h(x, y) > cost[size_t(i)] + 1e-3f)
                continue;   // a stale entry
            for (const auto &d : kDirs) {
                if (!can_step(gr, x, y, d))
                    continue;
                const int nx = x + d[0], ny = y + d[1];
                const float c = cost[size_t(i)] + ((d[0] != 0 && d[1] != 0) ? 1.4142f : 1.0f);
                const size_t ni = gr.at(nx, ny);
                if (c < cost[ni]) {
                    cost[ni] = c;
                    from[ni] = i;
                    open.push({ c + h(nx, ny), int(ni) });
                }
            }
        }
        return false;
    };
    bool found = search(g);
    walker.route.plan_kind = 0;
    walker.route.plan_x = int16_t(sx), walker.route.plan_y = int16_t(sy);
    if (!found) {   // off a bed, across it if that's the only way
        Grid off = make_grid(vm, walker, walker.level, gx, gy, target);
        found = search(off);
        if (found)
            g = std::move(off);
    }
    if (!found && target) {   // reached only across the object itself (a spot within its own tiles)
        Grid across = make_grid(vm, walker, walker.level, gx, gy, target, true, true, true);
        found = search(across);
        if (found) {
            g = std::move(across);
            walker.route.plan_kind = 1;
        }
    }
    if (!found && TS_ENV("TS_ROUTE_OLD")) {   // debug: the old way, through Sims standing in the way
        Grid through = make_grid(vm, walker, walker.level, gx, gy, target, true, false);
        found = search(through);
        if (found)
            g = std::move(through);
    }
    // (A way only through Sims standing in it, on a landing or in a doorway, used to be taken as if
    // they weren't there. Not any more: Sims walked through each other instead of waiting or going
    // round, the user saw, 2026-11-02. Now the walk fails as the original's does and the game's
    // own code asks the one in the way to move, waits, or tries another spot.)
    // A walk to another room with the planner in sixteenths: no way over whole tiles may still be a way
    // in sixteenths. The rooms and doors from a plan with objects left out, each room's stretch then
    // planned in sixteenths (rect_join, strict). TS_RECT_SEQ_OFF=1: not tried.
    static const bool seq_off = TS_ENV("TS_RECT_SEQ_OFF") != nullptr;
    const bool cross_room = start_room != 0 && start_room != vm.room_at(walker.level, gx, gy);
    if (!found && rect_on && !seq_off && cross_room) {
        Grid rooms_only = make_grid(vm, walker, walker.level, gx, gy, target, false);
        if (search(rooms_only)) {
            std::vector<int> steps;
            for (int i = int(rooms_only.at(gx, gy)); i != -1 && i != int(rooms_only.at(sx, sy)); i = from[size_t(i)])
                steps.push_back(i);
            std::reverse(steps.begin(), steps.end());
            for (size_t k = 0; k + 1 < steps.size(); k++)
                out.push_back({ int16_t((steps[k] % rooms_only.size) * 16 + 8), int16_t((steps[k] / rooms_only.size) * 16 + 8) });
            out.push_back({ to_x16, to_y16 });
            const auto t_join = ts::FastClock::now();
            const bool joined = rect_join(vm, walker, out, target, true);
            vm.route_rect_ms += std::chrono::duration<double, std::milli>(ts::FastClock::now() - t_join).count();
            if (joined) {
                walker.route.plan_kind = 4;
                return true;
            }
            out.clear();
        }
    }
    if (!found) {
        // Boxed in by objects (a dozen tiles or fewer within reach, walls aside): the
        // game's own placement can wall a Sim in (Makin' Magic's parcel and its contents
        // round a porch bench), and with nobody to move things they'd starve. They may
        // step through objects, never walls, to get out. A safety net of this engine.
        // Objects only: counted with the Sims in the way, someone in a small room's doorway made
        // the room a box, and the walker went over the bed (the 2026-11-02 reports). That's a
        // walk that fails, for the game's code to wait or ask them to move.
        Grid boxed = make_grid(vm, walker, walker.level, gx, gy, target, true, false);
        boxed.solid[boxed.at(sx, sy)] = 0;
        std::vector<char> seen(n, 0);
        std::vector<int> stack{ int(g.at(sx, sy)) };
        seen[g.at(sx, sy)] = 1;
        int reached = 0;
        while (!stack.empty() && reached <= 12) {
            const int i = stack.back();
            stack.pop_back();
            reached++;
            for (const auto &d : kDirs)
                if (can_step(boxed, i % g.size, i / g.size, d)) {
                    const size_t ni = g.at(i % g.size + d[0], i / g.size + d[1]);
                    if (!seen[ni]) {
                        seen[ni] = 1;
                        stack.push_back(int(ni));
                    }
                }
        }
        if (reached <= 12) {
            Grid open_grid = make_grid(vm, walker, walker.level, gx, gy, target, false);
            found = search(open_grid);
            if (found) {
                g = std::move(open_grid);
                walker.route.plan_kind = 2;
            }
        }
    }
    if (!found)
        return false;
    // Back from the goal: tile centres, then the exact spot.
    std::vector<int> tiles;
    for (int i = int(g.at(gx, gy)); i != -1 && i != int(g.at(sx, sy)); i = from[size_t(i)])
        tiles.push_back(i);
    std::reverse(tiles.begin(), tiles.end());
    for (size_t k = 0; k + 1 < tiles.size(); k++)
        out.push_back({ int16_t((tiles[k] % g.size) * 16 + 8), int16_t((tiles[k] / g.size) * 16 + 8) });
    out.push_back({ to_x16, to_y16 });
    static const bool join_off = TS_ENV("TS_RECT_JOIN_OFF") != nullptr;   // debug: across rooms the tile planner's steps only
    if (rect_on && !join_off && walker.route.plan_kind == 0 && start_room != 0 && start_room != vm.room_at(walker.level, gx, gy)) {
        const auto t_join = ts::FastClock::now();
        rect_join(vm, walker, out, target);
        vm.route_rect_ms += std::chrono::duration<double, std::milli>(ts::FastClock::now() - t_join).count();
    }
    return true;
}

} // namespace ts::vm
