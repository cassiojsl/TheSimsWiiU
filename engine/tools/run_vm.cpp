// Runs a lot in the SimAntics VM without drawing it: creates its objects,
// runs their init code, ticks the simulation and reports what went wrong
// (primitives not ported yet, missing routines, errors), most frequent first.
//
//   run_vm <game dir> <House##.iff> [ticks] [cache file] [options]
//     objects                 list the objects there are to use, with their ids
//     calls                   count the routines entered
//     queue <id> <name>       have the selected Sim do the interaction of object <id> whose name has <name>
//     at <tick>               ... at that tick instead of at the start
//     by <sim id>             ... by that Sim instead of the selected one
//     select <sim id>         the selected Sim (whom `freewill 0` stills; the family's first otherwise)
//     entry <n>               the objects offering entry point n (20 flat surface, 25 eating surface, ...)
//     trace <ticks>           print the Sims' state every <ticks>
//     stalls <dir>            report Sims that look stuck (tools/stall_watch.h), a save of each in <dir> ("-" none)
//     save <tick> <file>      save the game then (for the viewer: TS_SAVE_DIR, named UserData_HouseNN.sav)
//     chaos <seed>            a player at random: every 20-80 game minutes a family Sim is given something
//                             from a pie menu, or (one time in four) one of its actions is cancelled
//     grid <level> <x0> <y0> <x1> <y1>   the router's map of that part of a storey
//     slots <id>              an object's SLOT entries
//     watch <routine name>    print every instruction that routine runs (the first 400)
//     watchid <id>            print every instruction that object runs
//     from <tick>, lines <n>  watch only from that tick on, at most n lines
//     catalog                 buy mode's catalogue, by category
//     buy <name|guid> <x> <y> [dir]   buy an object and place it (at the start; dir 0, 2, 4, 6)
//     move <id> <x> <y> [dir], sell <id>   move or sell an object of the lot
//     values                  every object's sale value
//     motive <id> <n> <v>, person <id> <n> <v>   set a Sim's motive or person data at the start
//     call <id> <routine> [at <tick>]   run an object's routine by name (its own or semi-global), as itself
//     spawn <guid hex> <x> <y> [at <tick>] [level <n>]   create an object (init and main run), as the game would
//     buildcat                build mode's catalogue, by kind
//     wall|unwall <x0> <y0> <x1> <y1> [level]   build or take down a straight wall between grid corners
//     floor <x0> <y0> <x1> <y1> <name|-> [level]   floor tiles (- erases)
//     paint <x> <y> <edge 0-3> <name> [level]   cover a wall face (seen from tile x, y)
#include <cstring>
#include <array>
#include <atomic>
#include <map>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <set>
#include <tuple>
#include <unordered_map>
#include <string>
#include <vector>

#include "audio/hit.h"
#include "audio/sound.h"
#include "core/strings.h"
#include "files/content.h"
#include "vm/fam_export.h"
#include "vm/footprint.h"
#include "vm/vm.h"
#include "files/install.h"
#include "world/characters.h"
#include "world/create_sim.h"
#include "world/hood_import.h"
#include "world/lot.h"
#include "render/lot_painter.h"
#include "world/roofs.h"
#include "world/rooms.h"
#include "world/interactions.h"
#include "stall_watch.h"

namespace {

// HIT's output, for a report: which samples and streams each event played, how
// long a sample lasts (its length in ticks, so programs that wait on it run on).
// TS_OVERLAP: walking Sims standing where they shouldn't, each time it starts: on a tile with
// something solid, or within a third of a tile of another Sim.
struct OverlapLog {
    struct Row {
        int times = 0;
        unsigned first = 0;
        int x = 0, y = 0;
    };
    std::map<std::string, Row> rows;
    std::map<int, std::pair<int, int>> on_tile;      // a Sim's last solid tile
    std::set<std::pair<int, int>> touching;
    static std::string doing(const ts::vm::Entity &e)
    {
        if (!e.thread || e.thread->stack.empty() || !e.thread->stack.back().routine)
            return "?";
        return e.thread->stack.back().routine->name;
    }
    void note(const std::string &key, unsigned tick, int x, int y)
    {
        Row &r = rows[key];
        if (!r.times++)
            r.first = tick, r.x = x, r.y = y;
    }
    // Mode 4: a walking Sim's middle strictly inside a solid object's own footprint (not a tile: the
    // object's footprint, as the exe's), counted each time it goes in; the walks in sixteenths judged
    // by what they cross. Cheap: the solid objects bucketed by tile once a check.
    std::map<int, int> inside_of;   // a Sim's object it's inside now (to count entries only)
    int inside_total = 0;
    void check_inside(ts::vm::Vm &vm)
    {
        std::unordered_map<int, std::vector<const ts::vm::Entity *>> by_tile;
        for (const auto &up : vm.entities)
            if (!up->person && !up->dead && up->in_world() && !up->container && ts::vm::blocks_walking(*up))
                by_tile[up->tile_x() + up->tile_y() * 64 + up->level * 4096].push_back(up.get());
        for (const auto &up : vm.entities) {
            const ts::vm::Entity *sim = up.get();
            if (!sim->person || sim->dead || !sim->in_world() || sim->container || sim->route.state != ts::vm::Entity::Route::Walking)
                continue;
            const ts::vm::Entity *in = nullptr;
            for (int dy = -1; dy <= 1 && !in; dy++)
                for (int dx = -1; dx <= 1 && !in; dx++) {
                    auto it = by_tile.find(sim->tile_x() + dx + (sim->tile_y() + dy) * 64 + sim->level * 4096);
                    if (it == by_tile.end())
                        continue;
                    for (const ts::vm::Entity *o : it->second) {
                        const ts::vm::Footprint f = ts::vm::footprint(*o, o->x16, o->y16, o->direction);
                        if (f.x0 < sim->x16 && sim->x16 < f.x1 && f.y0 < sim->y16 && sim->y16 < f.y1) {
                            in = o;
                            break;
                        }
                    }
                }
            auto it = inside_of.find(sim->id);
            if (in && (it == inside_of.end() || it->second != in->id)) {
                inside_total++;
                note(std::string("INSIDE: ") + (in->info ? in->info->label : std::string("?")) + " | " + doing(*sim) + " | " +
                         (sim->info ? sim->info->label : "?"),
                     unsigned(vm.ticks), sim->x16 / 16, sim->y16 / 16);
                if (std::getenv("TS_OVERLAP_PATH")) {   // debug: the walk that went in, waypoint by waypoint
                    const auto &rt = sim->route;
                    const ts::vm::Footprint f = ts::vm::footprint(*in, in->x16, in->y16, in->direction);
                    std::printf("inside: tick %u #%d in #%d (footprint %d,%d-%d,%d) at %.2f,%.2f, plan kind %d from %.2f,%.2f, target #%d, path:",
                                unsigned(vm.ticks), int(sim->id), int(in->id), f.x0, f.y0, f.x1, f.y1, sim->x16 / 16.0,
                                sim->y16 / 16.0, int(rt.plan_kind), rt.plan_x / 16.0, rt.plan_y / 16.0, int(rt.target_id));
                    for (const auto &[px, py] : rt.path)
                        std::printf(" %.2f,%.2f", px / 16.0, py / 16.0);
                    std::printf("\n");
                }
                inside_of[sim->id] = in->id;
            } else if (!in) {
                inside_of.erase(sim->id);
            }
        }
    }
    void check(ts::vm::Vm &vm)
    {
        if (std::getenv("TS_OVERLAP")[0] == '4') {
            check_inside(vm);
            return;
        }
        std::vector<const ts::vm::Entity *> sims;
        for (const auto &up : vm.entities)
            if (up->person && !up->dead && up->in_world() && !up->container && vm.on_lot(*up))
                sims.push_back(up.get());
        for (const ts::vm::Entity *sim : sims) {
            const bool walking = sim->route.state == ts::vm::Entity::Route::Walking;
            const std::pair<int, int> here(sim->tile_x(), sim->tile_y());
            const ts::vm::Entity *solid = nullptr;
            if (walking)
                for (const auto &up : vm.entities)
                    if (!up->person && !up->dead && up->in_world() && !up->container && up->level == sim->level &&
                        up->tile_x() == here.first && up->tile_y() == here.second && ts::vm::blocks_walking(*up)) {
                        solid = up.get();
                        break;
                    }
            if (solid) {
                auto it = on_tile.find(sim->id);
                if (it == on_tile.end() || it->second != here) {
                    const auto &rt = sim->route;
                    const bool goal = !rt.path.empty() && rt.path.back().first / 16 == here.first && rt.path.back().second / 16 == here.second;
                    const bool from = rt.plan_x == here.first && rt.plan_y == here.second;
                    static const char *const kKinds[3] = { "plain", "across", "net" };
                    if (from && std::getenv("TS_OVERLAP")[0] == '3')
                        std::printf("start #%d %s at %.2f %.2f (tile %d %d) dir %d on %s goal %.1f %.1f doing %s\n", int(sim->id), sim->info ? sim->info->label.c_str() : "?",
                                    sim->x16 / 16.0, sim->y16 / 16.0, here.first, here.second, int(sim->direction),
                                    solid->info ? solid->info->label.c_str() : "?", rt.path.empty() ? 0.0 : rt.path.back().first / 16.0,
                                    rt.path.empty() ? 0.0 : rt.path.back().second / 16.0, doing(*sim).c_str());
                    if (std::getenv("TS_OVERLAP")[0] != '2' || (!goal && !from))
                        note(std::string(goal ? "goal " : from ? "start " : "THROUGH ") + kKinds[rt.plan_kind & 3] + ": " +
                                 (solid->info ? solid->info->label : std::string("?")) + " | " + doing(*sim) + " | " + (sim->info ? sim->info->label : "?"),
                             unsigned(vm.ticks), here.first, here.second);
                    on_tile[sim->id] = here;
                }
            } else {
                on_tile.erase(sim->id);
            }
        }
        for (size_t i = 0; i < sims.size(); i++)
            for (size_t j = i + 1; j < sims.size(); j++) {
                const ts::vm::Entity &a = *sims[i], &b = *sims[j];
                const std::pair<int, int> pair(a.id, b.id);
                const int dx = a.x16 - b.x16, dy = a.y16 - b.y16;
                const bool near = a.level == b.level && dx * dx + dy * dy < 28;
                const bool moving = a.route.state == ts::vm::Entity::Route::Walking || b.route.state == ts::vm::Entity::Route::Walking;
                if (near && moving) {
                    if (touching.insert(pair).second)
                        note("sim: " + doing(a) + " | " + doing(b), unsigned(vm.ticks), a.x16 / 16, a.y16 / 16);
                } else if (!near) {
                    touching.erase(pair);
                }
            }
    }
    void print()
    {
        std::vector<std::pair<int, std::string>> order;
        for (const auto &[key, r] : rows)
            order.push_back({ -r.times, key });
        std::sort(order.begin(), order.end());
        std::printf("overlaps: %zu kinds, %d times inside a solid object\n", order.size(), inside_total);
        for (const auto &[n, key] : order) {
            const Row &r = rows[key];
            std::printf("  %5d  first tick %u at (%d, %d)  %s\n", r.times, r.first, r.x, r.y, key.c_str());
        }
    }
};

struct HitLog : ts::hit::Output {
    ts::SoundLibrary &lib;
    explicit HitLog(ts::SoundLibrary &l) : lib(l) {}
    const ts::hit::Engine *hit = nullptr;   // to ask which event's thread played a note
    std::map<std::string, std::map<std::string, int>> played;   // event -> file -> times
    std::map<uint32_t, int> left;   // handle -> ticks left
    uint32_t next = 1;
    uint32_t note(const std::string &file, uint16_t, bool loop, float, int) override
    {
        played[hit->running()][file]++;
        const auto pcm = lib.sample(file);
        left[next] = loop ? 1000000 : pcm ? int(pcm->samples.size() / size_t(pcm->channels) * 60 / size_t(pcm->rate)) + 1 : 1;
        return next++;
    }
    uint32_t stream(const std::string &path, uint16_t, float, int) override
    {
        played[hit->running()]["stream " + path.substr(path.find_last_of("/\\") + 1)]++;
        left[next] = 600;
        return next++;
    }
    bool playing(uint32_t h) const override
    {
        auto it = left.find(h);
        return it != left.end() && it->second > 0;
    }
    void stop(uint32_t h) override { left.erase(h); }
    void set_volume(uint32_t, float) override {}
    void tick()
    {
        for (auto &[h, n] : left)
            n--;
    }
};

const char *kMotives[] = { "happy life", "happy week", "happy day", "mood", "-", "energy", "comfort",
                           "hunger", "hygiene", "bladder", "-", "sleep", "-", "room", "social", "fun" };

std::string name_of(const ts::vm::Entity &e)
{
    if (!e.info)
        return "?";
    return e.info->name.empty() ? e.info->label : e.info->name;
}

void print_sims(ts::vm::Vm &vm, bool brief)
{
    for (auto &e : vm.entities) {
        if (!e->person)
            continue;
        const ts::vm::AnimState *a = e->current_animation();
        const std::string shown = a && a->anim ? a->anim->name
                                  : e->held.anim ? "(holding " + e->held.anim->name + ")"
                                                 : std::string("(no animation)");
        std::printf("%s%s #%d at (%.1f, %.1f) level %d facing %d, posture %d in #%d entry %d, %s frame %.0f\n", brief ? "  " : "\n",
                    (name_of(*e) + (e->dead ? " (removed)" : "")).c_str(), e->id, e->x16 / 16.0, e->y16 / 16.0, e->level, e->direction,
                    e->person_data[0], e->container ? e->container->id : 0, e->person_data[37], shown.c_str(),
                    a ? a->frame : e->held.frame);
        if (e->carry || (!e->slots.empty() && e->slots[0]))
            std::printf("    %s%s%s\n", e->carry ? "carry pose on" : "no carry pose",
                        !e->slots.empty() && e->slots[0] ? ", holding " : "",
                        !e->slots.empty() && e->slots[0] ? name_of(*e->slots[0]).c_str() : "");
        if (!brief) {
            const auto book = ts::vm::phone_book(vm, *e);
            std::vector<std::string> body = e->info ? ts::sim_body_strings(vm.content, *e->info) : std::vector<std::string>();
            std::printf("  person data 32-37: %d %d %d %d %d %d; 58 age %d, 65 sex %d, 60 skin %d (bodystring %s)\n",
                        e->person_data[32], e->person_data[33], e->person_data[34], e->person_data[35], e->person_data[36],
                        e->person_data[37], e->person_data[58], e->person_data[65], e->person_data[60],
                        body.size() > 14 ? body[14].c_str() : "-");
            if (e->person_data.size() > 55) {   // the interests the talk topics read (HDSI "SHD do I like topic?")
                std::printf("  interests (person 46-53, 13, 14, 16, 20, 26, 54, 55):");
                for (int k : { 46, 47, 48, 49, 50, 51, 52, 53, 13, 14, 16, 20, 26, 54, 55 })
                    std::printf(" %d", e->person_data[size_t(k)]);
                std::printf("\n");
            }
            std::printf("  person data 56/57 job %d level %d, 69 last work day %d (day %d)\n", e->person_data[56],
                        e->person_data[57], e->person_data[69], int(vm.globals[1]));
            if (e->person_data.size() > 61)
                std::printf("  family (61) %d; personality (2 3 5 6 7) %d %d %d %d %d; person 8 %d; code of %s\n", e->person_data[61],
                            e->person_data[2], e->person_data[3], e->person_data[5], e->person_data[6], e->person_data[7],
                            e->person_data[8], e->code.object ? e->code.object->where.c_str() : "?");
            std::printf("  neighbour %d; knows %zu:", e->person_data[31], book.size());
            const ts::Neighbor *me_n = vm.hood ? vm.hood->by_id(e->person_data[31]) : nullptr;
            for (const auto &[id, name] : book) {   // each: the neighbour id and the daily / lifetime scores
                int daily = 0, life = 0;
                if (me_n)
                    if (auto it = me_n->relationships.find(id); it != me_n->relationships.end()) {
                        daily = it->second.size() > 0 ? it->second[0] : 0;
                        life = it->second.size() > 1 ? it->second[1] : 0;
                    }
                std::printf(" %s (#%d %d/%d)", name.c_str(), id, daily, life);
            }
            std::printf("\n");
        }
        if (e->person_data[68] || e->person_data[84])
            std::printf("    ghost %d, living ghost %d\n", e->person_data[68], e->person_data[84]);
        if (brief) {
            std::printf("    motives:");
            for (int m : { 3, 5, 7, 9, 11 })
                std::printf(" %s %d", kMotives[m], e->motives[size_t(m)]);
            std::printf("\n");
        } else {
            std::printf("  motives:");
            for (int m : { 3, 5, 6, 7, 8, 9, 11, 13, 14, 15 })
                std::printf(" %s %d", kMotives[m], e->motives[size_t(m)]);
            std::printf("\n  job %d level %d performance %d, age %d, person type %d", e->person_data[56],
                        e->person_data[57], e->person_data[63], e->person_data[58], e->person_data[32]);
            std::printf("\n  personality %d %d %d %d %d %d", e->person_data[2], e->person_data[3], e->person_data[4],
                        e->person_data[5], e->person_data[6], e->person_data[7]);
            std::printf("\n  skills: cooking %d mechanical %d charisma %d body %d logic %d creativity %d", e->person_data[10],
                        e->person_data[12], e->person_data[11], e->person_data[17], e->person_data[18], e->person_data[15]);
            std::printf("\n  changing:");
            for (size_t m = 0; m < e->motive_changes.size(); m++)
                if (e->motive_changes[m].per_hour)
                    std::printf(" %s %+d/h up to %d", m < std::size(kMotives) ? kMotives[m] : "(other)", e->motive_changes[m].per_hour,
                                e->motive_changes[m].max);
            std::printf("\n");
        }
        std::printf("    stack:");
        for (auto &f : e->thread->stack)
            std::printf(" > %s", f.routine->name.c_str());
        if (e->thread->resting)
            std::printf(" (resting %d)", e->thread->resting);
        if (!e->thread->stack.empty())
            std::printf(" (at %d)", e->thread->stack.back().ip);
        std::printf("\n    queue:");
        for (auto &q : e->thread->queue)
            std::printf(" [%s p%d on #%d%s]", q.name.c_str(), q.priority, int(q.callee), q.cancelled ? " cancelled" : "");
        std::printf("\n    running priority %d, non-interruptible %d, interaction cancelled %d, input waiting %d",
                    e->person_data[33], e->person_data[71], int(e->flag(ts::vm::FlagInteractionCanceled)),
                    int(e->thread->input_waiting()));
        if (!e->slots.empty() && e->slots[0])
            std::printf("\n    holding: %s #%d", name_of(*e->slots[0]).c_str(), e->slots[0]->id);
        std::printf("\n");
    }
}

} // namespace

// Debug: every allocation counted (TS_BENCH_AUTONOMY prints how many a choice makes; a malloc and
// free cost the Vita 1 us).
static std::atomic<uint64_t> g_allocations{ 0 };
void *operator new(size_t n)
{
    g_allocations.fetch_add(1, std::memory_order_relaxed);
    if (void *p = std::malloc(n ? n : 1))
        return p;
    throw std::bad_alloc();
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, size_t) noexcept { std::free(p); }

int main(int argc, char **argv)
{
    if (argc < 3) {
        std::fprintf(stderr,
                     "usage: %s <game dir> <House##.iff> [ticks] [cache file] [objects] [calls] "
                     "[queue <id> <name>] [trace <ticks>]\n",
                     argv[0]);
        return 2;
    }
    const int ticks = argc > 3 ? std::atoi(argv[3]) : 300;
    // TS_LANGUAGE=<code>: the game's strings in that language (files/chunks.h; give it a cache file of
    // its own): a lot must run the same in every language (the data tables' check, 2026-11-16).
    if (const char *lang = std::getenv("TS_LANGUAGE"))
        ts::set_text_language(uint8_t(std::atoi(lang)));
    bool list_objects = false, count_calls = false;
    int export_family = 0;   // export: the family whose lot is written as a family file
    std::string export_to;
    int trace_every = 0, grid_level = 0, grid_box[4] = {};
    std::vector<int> slots_of;
    std::vector<std::string> watch;
    std::vector<int> menus_of;
    bool check_sounds = false;
    int goto_house = -1;   // `goto <house>`: the lot a travel chooser picks
    int quit_at = 0;       // `quit_at <tick>`: reopen home from its save then, as after quitting mid-trip
    int trip_house = 0, trip_at = -1;   // `trip <house> at <tick>`: the selected Sim to that lot then (no cab)
    struct Place {
        int sim, x, y, at;
        bool done = false;
        int level = 0;   // `place ... at <tick> level <n>`: on that storey (0: the one it's on)
    };
    int strand_sim = 0, strand_at = -1;   // `strand <sim id> at <tick>`: that Sim out of the world then, between interactions (as a
                                          // trip's script that ends false leaves them): the stranded Sim's rescue
    std::vector<Place> places;   // `place <sim id> <x> <y> at <tick>`: a standing Sim put on a tile then (its walk stopped)
    int start_hour = -1;   // `hour <0-23>`: the clock set first, as the set_hour cheat
    int start_money = -1;      // `money <n>`
    bool free_will_on = true;  // `freewill 0`
    int select_sim = 0;        // `select <id>`
    int rel_decay = 0;         // `decay <n>`
    int rel_gain = 1;          // `gain <n>`
    std::vector<std::array<int, 3>> rel_sets;   // `rel <from> <to> <value>`
    unsigned long seed = 0;    // `seed <n>`
    bool answer_no = false;    // `answer no`
    int home_house = 0;
    std::vector<uint8_t> home_save;
    bool reload = false;         // save, load into a fresh VM, run a game hour more
    std::vector<std::string> anim_names;   // animations whose length to print
    bool show_dialogs = false;   // print the game's dialogs, answering each with the first button
    int watch_from = 0;   // watch only from this tick on
    int watch_id = 0;
    int function_entry = -1;   // list the objects offering this entry point (20 = flat surface)
    struct Order {   // queue <id> <name> [at <tick>] [by <sim id>]
        int id = 0, at = 0;
        std::string name;
        int by = 0;
    };
    std::vector<Order> orders;
    StallWatch stalls;
    int save_at = 0;   // `save <tick> <file>`: the game saved then, as the viewer saves (TS_SAVE_DIR, UserData_HouseNN.sav)
    std::string save_to;
    bool stalls_on = false, chaos_on = false;
    std::mt19937 chaos_rng;
    int watch_lines = 400;
    int bill_days = 0;
    int plant_life = 0;
    bool critters = true;
    std::vector<int> ads_of;   // print autonomy's scores for these Sims at the end
    struct Set {
        bool motive;
        int id, index, value;
        bool attribute = false;   // attr <id> <index> <value>: an object's attribute (a toilet clogged: 2 = 1)
        bool data = false;        // data <id> <index> <value>: an object's data field (39 = 800: dirty)
    };
    std::vector<Set> sets;
    struct Given {
        int id, kind;
        uint32_t guid;
    };
    std::vector<Given> tokens_given;
    std::vector<Order> calls_to;   // call <id> <routine> [at <tick>]
    std::vector<Order> spawns;     // spawn: id = GUID, at = x, name = y
    std::vector<int> spawn_ticks;  // ... and when (0: at the start)
    std::vector<int> spawn_levels; // ... and on which storey (1 the ground floor)
    std::map<std::string, int> sound_events;   // event -> times asked for
    std::unique_ptr<ts::SoundLibrary> hit_library;   // with `sounds`: HIT runs the events
    std::unique_ptr<HitLog> hit_log;
    std::unique_ptr<ts::hit::Engine> hit;
    bool show_catalog = false, show_values = false, show_buildcat = false;
    struct BuildOrder {
        std::string kind, what;
        int v[4] = {};
        int level = 1;
    };
    std::vector<BuildOrder> builds;
    struct BuyOrder {   // buy / move / sell
        std::string kind, what;
        int x = 0, y = 0, dir = 0, level = 1;
    };
    std::vector<BuyOrder> buys;
    for (int i = 5; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "objects")
            list_objects = true;
        else if (a == "export" && i + 2 < argc) {   // export <family id> <out.FAM>: the lot written as the PC game's family file, at the end
            export_family = std::atoi(argv[++i]);
            export_to = argv[++i];
        }
        else if (a == "calls")
            count_calls = true;
        else if (a == "queue" && i + 2 < argc) {
            Order o;
            o.id = std::atoi(argv[++i]);
            o.name = argv[++i];
            orders.push_back(o);
        } else if (a == "save" && i + 2 < argc) {
            save_at = std::atoi(argv[++i]);
            save_to = argv[++i];
        } else if (a == "stalls" && i + 1 < argc) {
            stalls_on = true;
            stalls.dir = argv[++i];
            if (stalls.dir == "-")
                stalls.dir.clear();
        } else if (a == "chaos" && i + 1 < argc) {
            chaos_on = true;
            chaos_rng.seed(uint32_t(std::atoi(argv[++i])));
        } else if (a == "trace" && i + 1 < argc)
            trace_every = std::atoi(argv[++i]);
        else if (a == "reload")
            reload = true;
        else if (a == "catalog")
            show_catalog = true;
        else if (a == "buildcat")
            show_buildcat = true;
        else if ((a == "wall" || a == "unwall") && i + 4 < argc) {
            BuildOrder b{ a, "" };
            for (int k = 0; k < 4; k++)
                b.v[k] = std::atoi(argv[++i]);
            if (i + 1 < argc && std::isdigit(uint8_t(argv[i + 1][0])) && argv[i + 1][1] == 0)
                b.level = std::atoi(argv[++i]);
            builds.push_back(b);
        } else if (a == "terrain" && i + 5 < argc) {   // terrain <x0> <y0> <x1> <y1> raise|lower|level [times]: corners, as the tools
            BuildOrder b{ a, "" };
            for (int k = 0; k < 4; k++)
                b.v[k] = std::atoi(argv[++i]);
            b.what = argv[++i];
            if (i + 1 < argc && std::isdigit(uint8_t(argv[i + 1][0])))
                b.level = std::atoi(argv[++i]);   // (here: how many times)
            builds.push_back(b);
        } else if (a == "floor" && i + 5 < argc) {
            BuildOrder b{ a, "" };
            for (int k = 0; k < 4; k++)
                b.v[k] = std::atoi(argv[++i]);
            b.what = argv[++i];
            if (i + 1 < argc && std::isdigit(uint8_t(argv[i + 1][0])) && argv[i + 1][1] == 0)
                b.level = std::atoi(argv[++i]);
            builds.push_back(b);
        } else if (a == "paint" && i + 4 < argc) {
            BuildOrder b{ a, "" };
            for (int k = 0; k < 3; k++)
                b.v[k] = std::atoi(argv[++i]);
            b.what = argv[++i];
            if (i + 1 < argc && std::isdigit(uint8_t(argv[i + 1][0])) && argv[i + 1][1] == 0)
                b.level = std::atoi(argv[++i]);
            builds.push_back(b);
        }
        else if (a == "values")
            show_values = true;
        else if (a == "sell" && i + 1 < argc)
            buys.push_back({ a, argv[++i] });
        else if ((a == "buy" || a == "move") && i + 3 < argc) {
            BuyOrder b{ a, argv[i + 1] };
            b.x = std::atoi(argv[i + 2]);
            b.y = std::atoi(argv[i + 3]);
            i += 3;
            if (i + 1 < argc && std::isdigit(uint8_t(argv[i + 1][0])))
                b.dir = std::atoi(argv[++i]);
            buys.push_back(b);
        }
        else if (a == "spawn" && i + 3 < argc) {
            spawns.push_back({ int(std::strtoul(argv[i + 1], nullptr, 16)), std::atoi(argv[i + 2]), argv[i + 3] });
            spawn_ticks.push_back(0);
            spawn_levels.push_back(1);
            i += 3;
            if (i + 2 < argc && std::string(argv[i + 1]) == "at") {
                spawn_ticks.back() = std::atoi(argv[i + 2]);
                i += 2;
            }
            if (i + 2 < argc && std::string(argv[i + 1]) == "level") {   // (a Go Here marker upstairs: the stairs' tests)
                spawn_levels.back() = std::atoi(argv[i + 2]);
                i += 2;
            }
        } else if (a == "call" && i + 2 < argc) {
            calls_to.push_back({ std::atoi(argv[i + 1]), 0, argv[i + 2] });
            i += 2;
            if (i + 2 < argc && std::string(argv[i + 1]) == "at") {
                calls_to.back().at = std::atoi(argv[i + 2]);
                i += 2;
            }
        } else if (a == "token" && i + 3 < argc) {   // token <sim id> <kind> <guid hex>: in the Sim's inventory at the start
            tokens_given.push_back({ std::atoi(argv[i + 1]), std::atoi(argv[i + 2]), uint32_t(std::strtoul(argv[i + 3], nullptr, 16)) });
            i += 3;
        } else if ((a == "motive" || a == "person" || a == "attr" || a == "data") && i + 3 < argc) {
            sets.push_back({ a == "motive", std::atoi(argv[i + 1]), std::atoi(argv[i + 2]), std::atoi(argv[i + 3]), a == "attr",
                             a == "data" });
            i += 3;
        } else if (a == "ads" && i + 1 < argc)
            ads_of.push_back(std::atoi(argv[++i]));
        else if (a == "dialogs")
            show_dialogs = true;
        else if (a == "quit_at" && i + 1 < argc)
            quit_at = std::atoi(argv[++i]);
        else if (a == "place" && i + 5 < argc && std::string(argv[i + 4]) == "at") {
            places.push_back({ std::atoi(argv[i + 1]), std::atoi(argv[i + 2]), std::atoi(argv[i + 3]), std::atoi(argv[i + 5]) });
            i += 5;
            if (i + 2 < argc && std::string(argv[i + 1]) == "level") {
                places.back().level = std::atoi(argv[i + 2]);
                i += 2;
            }
        }
        else if (a == "strand" && i + 3 < argc && std::string(argv[i + 2]) == "at") {
            strand_sim = std::atoi(argv[i + 1]);
            strand_at = std::atoi(argv[i + 3]);
            i += 3;
        }
        else if (a == "trip" && i + 3 < argc && std::string(argv[i + 2]) == "at") {   // trip <house> at <tick>: the selected Sim there, as the Vita's `trip`
            trip_house = std::atoi(argv[i + 1]);
            trip_at = std::atoi(argv[i + 3]);
            i += 3;
        }
        else if (a == "hour" && i + 1 < argc)
            start_hour = std::atoi(argv[++i]);
        else if (a == "money" && i + 1 < argc)   // the family's funds set (the sweep buys everything)
            start_money = std::atoi(argv[++i]);
        else if (a == "freewill" && i + 1 < argc)   // 0: nobody acts on their own (the sweep's orders undisturbed)
            free_will_on = std::atoi(argv[++i]) != 0;
        else if (a == "select" && i + 1 < argc)
            select_sim = std::atoi(argv[++i]);
        else if (a == "decay" && i + 1 < argc)   // friendships fade: points a day (the viewer's option)
            rel_decay = std::atoi(argv[++i]);
        else if (a == "bills" && i + 1 < argc)   // bills <days>: the Bills modifier (0 the original's 3, 4-7, -1 off)
            bill_days = std::atoi(argv[++i]);
        else if (a == "plants" && i + 1 < argc)   // plants <n>: Plant life span (0 the original, 2, 5, -1 immortal)
            plant_life = std::atoi(argv[++i]);
        else if (a == "critters" && i + 1 < argc)   // critters 0: no raccoon or skunk made
            critters = std::atoi(argv[++i]) != 0;
        else if (a == "rel" && i + 3 < argc) {   // rel <from neighbour> <to neighbour> <daily score>: set before the run
            const int fr = std::atoi(argv[++i]), to = std::atoi(argv[++i]), val = std::atoi(argv[++i]);
            rel_sets.push_back({ fr, to, val });
        } else if (a == "gain" && i + 1 < argc)   // friendship gains: 1 as the original, 2 or 3 times (the viewer's modifier)
            rel_gain = std::atoi(argv[++i]);
        else if (a == "seed" && i + 1 < argc)   // the game's random numbers from another start (outcomes that vary)
            seed = std::strtoul(argv[++i], nullptr, 10);
        else if (a == "answer" && i + 1 < argc)   // answer no: dialogs' second button instead of the first
            answer_no = std::strcmp(argv[++i], "no") == 0;
        else if (a == "goto" && i + 1 < argc)
            goto_house = std::atoi(argv[++i]);
        else if (a == "anim" && i + 1 < argc)   // an animation's length: anim <name>
            anim_names.push_back(argv[++i]);
        else if (a == "sounds")
            check_sounds = true;
        else if (a == "lines" && i + 1 < argc)
            watch_lines = std::atoi(argv[++i]);
        else if (a == "from" && i + 1 < argc)
            watch_from = std::atoi(argv[++i]);
        else if (a == "entry" && i + 1 < argc)
            function_entry = std::atoi(argv[++i]);
        else if (a == "by" && i + 1 < argc && !orders.empty())
            orders.back().by = std::atoi(argv[++i]);
        else if (a == "at" && i + 1 < argc && !orders.empty())
            orders.back().at = std::atoi(argv[++i]);
        else if (a == "watchid" && i + 1 < argc)
            watch_id = std::atoi(argv[++i]);
        else if (a == "watch" && i + 1 < argc)
            watch.push_back(argv[++i]);
        else if (a == "slots" && i + 1 < argc)
            slots_of.push_back(std::atoi(argv[++i]));
        else if (a == "menus" && i + 1 < argc)   // the pie menu of an object for the selected Sim (the sweep)
            menus_of.push_back(std::atoi(argv[++i]));
        else if (a == "grid" && i + 5 < argc) {
            grid_level = std::atoi(argv[++i]);
            for (int k = 0; k < 4; k++)
                grid_box[k] = std::atoi(argv[++i]);
        }
    }

    std::string err;
    std::vector<uint8_t> bytes;
    auto lot = std::make_unique<ts::Lot>();
    if (!ts::read_file(argv[2], bytes) || !ts::load_lot(bytes.data(), bytes.size(), *lot, err)) {
        std::fprintf(stderr, "can't load lot %s: %s\n", argv[2], err.c_str());
        return 1;
    }
    ts::Content content;
    if (!(argc > 4 ? content.open(argv[1], argv[4], err) : content.open(argv[1], err))) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    if (const char *downloads = std::getenv("TS_DOWNLOADS"))   // added content (custom objects), as the viewer's folder for it
        std::printf("added content: %d objects from %s\n", content.add_folder(downloads), downloads);

    if (const char *scan = std::getenv("TS_ROOT_SCAN")) {   // debug: each animation's ROOT rotation (names starting with `scan`)
        ts::CharacterLibrary lib(content);
        for (const std::string &name : content.animation_names()) {
            if (name.rfind(scan, 0) != 0)
                continue;
            const ts::CharAnimation *a = lib.animation(name);
            if (!a)
                continue;
            for (const ts::AnimMotion &m : a->motions)
                if (m.bone == "ROOT" || m.bone == "root") {
                    std::printf("%-44s %3u frames r%d", name.c_str(), m.frames, int(m.has_rotation));
                    if (m.has_rotation && m.frames && m.first_rotation + m.frames <= a->rotations.size())
                        for (uint32_t f : { 0u, m.frames / 2, m.frames - 1 }) {
                            const auto &q = a->rotations[m.first_rotation + f];
                            std::printf("  (%6.3f %6.3f %6.3f %6.3f)", q.x, q.y, q.z, q.w);
                        }
                    std::printf("\n");
                }
        }
        return 0;
    }
    ts::Neighborhood hood;
    // The neighbourhood is the folder above Houses (UserData, UserData2, ...).
    std::string user_data = argv[2];
    for (int up = 0; up < 2; up++) {
        const size_t slash = user_data.find_last_of("/\\");
        user_data = slash == std::string::npos ? std::string(".") : user_data.substr(0, slash);
    }
    if (!ts::load_neighborhood(content, user_data, hood, err))
        std::fprintf(stderr, "no neighbourhood: %s\n", err.c_str());
    if (const char *hood_save = std::getenv("TS_LOAD_HOOD")) {   // debug: the viewer's neighbourhood save (families made in CAS, moves)
        std::vector<uint8_t> bytes;
        std::string hood_err;
        if (!ts::read_file(hood_save, bytes) || !ts::vm::load_hood(hood, bytes.data(), bytes.size(), hood_err))
            std::printf("can't load %s: %s\n", hood_save, hood_err.c_str());
        else
            std::printf("neighbourhood save %s loaded: travel family %d, sim %08x, transit %d, from house %d to %d\n", hood_save,
                        int(hood.travel.family), unsigned(hood.travel.sim_guid), int(hood.travel.transit), hood.travel.from_house,
                        hood.travel.to_house);
        for (const ts::MadeSim &m : hood.made)   // the Sims made in Create-A-Sim, as the viewer registers them
            ts::register_made(content, &hood, m);
    }
    // The families the game brings into a neighbourhood the first time it's shown (Unleashed's Kats,
    // Burbs, ...: world/hood_import.h), as the viewer brings them in (TS_IMPORTS=1 lists them,
    // TS_IMPORT_OFF=1 none). The engine's saves of this neighbourhood's lots are looked for beside
    // TS_LOAD_HOOD's file (a house with one isn't taken). TS_SAVE_HOOD=<file>: debug, the
    // neighbourhood's save written there once they're in (to load again: nothing comes in twice).
    {
        std::string saves;
        if (const char *hood_save = std::getenv("TS_LOAD_HOOD")) {
            saves = hood_save;
            const size_t slash = saves.find_last_of("/\\");
            saves = slash == std::string::npos ? std::string(".") : saves.substr(0, slash);
        }
        const std::string hood_name = user_data.substr(user_data.find_last_of("/\\") + 1);
        const ts::ImportResult imported = ts::import_families(content, hood, user_data, [&](int h) {
            if (saves.empty())
                return false;
            char name[40];
            std::snprintf(name, sizeof name, "_House%02d.sav", h);
            std::vector<uint8_t> probe;
            return ts::read_file(saves + "/" + hood_name + name, probe);
        });
        if (imported.families > 0)
            std::printf("families brought in: %d (%d Sims, %d into their houses), %.1f ms\n", imported.families, imported.sims,
                        imported.housed, imported.ms);
        if (const char *out = std::getenv("TS_SAVE_HOOD")) {
            std::vector<uint8_t> hood_bytes;
            FILE *f = ts::vm::save_hood(hood, hood_bytes) ? std::fopen(out, "wb") : nullptr;
            if (f) {
                std::fwrite(hood_bytes.data(), 1, hood_bytes.size(), f);
                std::fclose(f);
                std::printf("neighbourhood save written: %s, %lu bytes\n", out, (unsigned long)hood_bytes.size());
            }
        }
    }
    if (std::getenv("TS_CAREERS"))   // debug: each career level's uniform
        for (const ts::Career &c : hood.career_data)
            for (const auto &l : c.levels)
                std::printf("career %d %s / %s: uniform [%s] [%s] skin [%s]\n", int(c.id), c.name.c_str(), l.name.c_str(),
                            l.male_uniform.c_str(), l.female_uniform.c_str(), l.uniform_skin.c_str());
    if (std::getenv("TS_FAMILIES"))   // debug: each family, its house and members
        for (const ts::Family &f : hood.families) {
            if (f.id >= 2000 && !f.made)
                continue;
            std::printf("family %d %s: house %d, %lu members:", int(f.id), f.name.c_str(), f.house, (unsigned long)f.members.size());
            for (uint32_t g : f.members) {
                const ts::ObjectInfo *info = content.object(g);
                std::printf(" %08x %s;", unsigned(g), info ? info->label.c_str() : "?");
            }
            std::printf("\n");
        }
    if (std::getenv("TS_NEIGHBOURS"))   // debug: each neighbour's record: what the visitors' tests read (family 61, age 58, 65, 68)
        for (const ts::Neighbor &n : hood.neighbors) {
            const ts::ObjectInfo *info = content.object(n.guid);
            int home = 0, fam_id = 0;
            for (const ts::Family &f : hood.families)
                if (std::find(f.members.begin(), f.members.end(), n.guid) != f.members.end())
                    home = f.house, fam_id = f.id;
            auto pd = [&](size_t k) { return k < n.person_data.size() ? int(n.person_data[k]) : -999; };
            std::printf("neighbour %d %s (%08x %s): family of record %d house %d; person 61 %d, 58 %d, 65 %d, 68 %d, 32 %d; fame 80 %d, 81 %d, 82 %d; 59 %d, 74 %d, 79 %d; %lu data\n",
                        int(n.id), n.name.c_str(), unsigned(n.guid), info ? info->label.c_str() : "no object", fam_id, home, pd(61),
                        pd(58), pd(65), pd(68), pd(32), pd(80), pd(81), pd(82), pd(59), pd(74), pd(79),
                        (unsigned long)n.person_data.size());
            // (the personality, nice active playful outgoing neat, and the job: a townie's from its template's init)
            std::printf("  personality %d %d %d %d %d; job %d level %d; person 8 %d\n", pd(2), pd(3), pd(5), pd(6), pd(7), pd(56), pd(57), pd(8));
            if (!n.tokens.empty()) {   // (what they hold: a Magic Town townie's wand, a date, ...)
                std::printf("  tokens:");
                for (const ts::Token &t : n.tokens)
                    std::printf(" %d:%08x x%d", int(t.kind), unsigned(t.guid), int(t.count));
                std::printf("\n");
            }
        }
    // The house number from the file name (House05.iff -> 5).
    int house = 0;
    {
        std::string name = argv[2];
        size_t at = name.find_last_of("0123456789");
        size_t from = at;
        while (from != std::string::npos && from > 0 && std::isdigit(uint8_t(name[from - 1])))
            from--;
        if (at != std::string::npos)
            house = std::atoi(name.substr(from, at - from + 1).c_str());
    }
    // A house one of the families brought in took: its lot is the family's file (the exe moves the
    // .FAM to Houses/House##.iff; Neighborhood::house_files).
    auto house_file = [&](int number) {
        if (auto it = hood.house_files.find(number); it != hood.house_files.end())
            return it->second;
        char file[32];
        std::snprintf(file, sizeof file, "/Houses/House%02d.iff", number);
        return user_data + file;
    };
    if (auto it = hood.house_files.find(house); it != hood.house_files.end()) {
        *lot = ts::Lot();
        bytes.clear();
        if (!ts::read_file(it->second, bytes) || !ts::load_lot(bytes.data(), bytes.size(), *lot, err)) {
            std::fprintf(stderr, "can't load lot %s: %s\n", it->second.c_str(), err.c_str());
            return 1;
        }
        std::printf("house %d's lot is %s\n", house, it->second.c_str());
    }
    {
        size_t with = 0, links = 0;
        for (const ts::Neighbor &n : hood.neighbors) {
            with += !n.relationships.empty();
            links += n.relationships.size();
        }
        std::printf("neighbourhood relationships: %zu of %zu neighbours have some, %zu in all\n", with, hood.neighbors.size(), links);
    }
    std::printf("neighbourhood: %zu neighbours, %zu families, %zu careers (%zu read); house %d\n",
                hood.neighbors.size(), hood.families.size(), hood.careers.size(), hood.career_data.size(), house);

    if (const char *who = std::getenv("TS_LOOK_OF")) {   // debug: a neighbour's look, each part's meshes and textures as the painter finds them
        ts::CharacterLibrary lib(content);
        for (const auto &n : hood.neighbors) {
            const ts::ObjectInfo *ni = content.object(n.guid);
            const bool all = std::string(who) == "all";   // every neighbour, only what's missing
            if (all) {
                ts::SimLook look;
                if (!ni || !ts::read_sim_look(content, *ni, look))
                    continue;
                for (const ts::SimLook::Part &part : look.parts) {
                    for (const auto &[tag, tex] : part.textures)
                        if (!lib.texture(tex))
                            std::printf("missing: %s: part %s, %s texture %s\n", ni->label.c_str(), part.suit.c_str(), tag.c_str(), tex.c_str());
                    if (!lib.suit(part.suit))
                        std::printf("missing: %s: suit %s\n", ni->label.c_str(), part.suit.c_str());
                }
                continue;
            }
            if (n.name.find(who) == std::string::npos && (!ni || ni->label.find(who) == std::string::npos))
                continue;
            std::printf("look of %s (neighbour %d, guid %08x): %s\n", n.name.c_str(), int(n.id), unsigned(n.guid),
                        ni ? ni->label.c_str() : "no object");
            ts::SimLook look;
            if (!ni || !ts::read_sim_look(content, *ni, look)) {
                std::printf("  no look\n");
                continue;
            }
            std::printf("  skeleton %s\n", look.skeleton.c_str());
            for (const ts::SimLook::Part &part : look.parts) {
                std::printf("  part %s:", part.suit.c_str());
                for (const auto &[tag, tex] : part.textures)
                    std::printf(" %s=%s%s", tag.c_str(), tex.c_str(), lib.texture(tex) ? "" : " (NO TEXTURE)");
                const ts::Suit *suit = lib.suit(part.suit);
                std::printf("%s\n", suit ? "" : "  (NO SUIT)");
                if (suit)
                    for (const ts::SuitBinding &b : suit->bindings) {
                        const ts::CharMesh *mesh = lib.mesh(b.mesh);
                        std::printf("    mesh %s: %s, its texture %s%s\n", b.mesh.c_str(), mesh ? "found" : "NOT FOUND",
                                    mesh ? mesh->texture.c_str() : "-", mesh && !lib.texture(mesh->texture) ? " (NO TEXTURE)" : "");
                    }
            }
        }
    }
    if (std::getenv("SHOW_HOOD"))
        for (const auto &n : hood.neighbors) {
            const ts::ObjectInfo *ni = content.object(n.guid);
            std::printf("  neighbour %d %s guid %08x (%s), %zu relationships:", n.id, n.name.c_str(), n.guid,
                        ni ? ni->where.c_str() : "no object", n.relationships.size());
            for (const auto &[other, values] : n.relationships) {
                std::printf(" %d [", other);
                for (int16_t v : values)
                    std::printf(" %d", int(v));
                std::printf(" ]");
            }
            std::printf("\n    person data:");
            for (size_t k = 0; k < n.person_data.size() && k < 40; k++)
                std::printf(" %d", n.person_data[k]);
            std::printf("\n");
        }
    using clock = std::chrono::steady_clock;
    if (check_sounds) {
        hit_library = std::make_unique<ts::SoundLibrary>(content);
        hit_log = std::make_unique<HitLog>(*hit_library);
        hit = std::make_unique<ts::hit::Engine>(content, *hit_log);
        hit_log->hit = hit.get();
    }
    std::unique_ptr<OverlapLog> overlaps;
    if (std::getenv("TS_OVERLAP"))
        overlaps = std::make_unique<OverlapLog>();
    auto vm = std::make_unique<ts::vm::Vm>(content, *lot, &hood, house);
    vm->profile.on = std::getenv("TS_PROFILE") != nullptr;   // the primitives timed (printed at the end: TS_PROFILE=1)
    vm->kids_quick_meals = std::getenv("TS_KIDS_MEALS") != nullptr;   // the Gameplay modifiers of 2026-11-18, to try here
    vm->all_stations = std::getenv("TS_ALL_STATIONS") != nullptr;
    vm->dart_board_home = std::getenv("TS_DART_HOME") != nullptr;
    if (std::getenv("TS_FIXES_OFF"))   // the Community bug fixes switch off
        vm->community_fixes = false;
    if (std::getenv("TS_SUIT_AUDIT")) {
        // debug: every accessory the game's objects can put on a Sim (each file's STR# 304, "Suit
        // primitive strings", and global.iff's): is its suit found, and each of its meshes?
        ts::CharacterLibrary lib(content);
        std::map<std::string, std::string> names;   // folded name -> the first file using it
        auto add = [&](const ts::LoadedIff *file, const std::string &where) {
            for (const std::string &n : vm->strings(file, 304))
                if (!n.empty())
                    names.emplace(ts::fold_path(n), where);
        };
        add(vm->global_code.own, "global.iff");
        std::set<std::string> done;
        for (const auto &entry : content.objects().by_guid)
            if (done.insert(entry.second.where).second)
                add(content.load(entry.second.ref), entry.second.where);
        int missing = 0, no_mesh = 0;
        for (const auto &[name, where] : names) {
            const ts::Suit *s = lib.suit(name);
            if (!s) {
                missing++;
                std::printf("suit audit: no suit %s (%s)\n", name.c_str(), where.c_str());
                continue;
            }
            for (const ts::SuitBinding &b : s->bindings)
                if (const ts::CharMesh *m = lib.mesh(b.mesh)) {
                    if (!m->texture.empty() && !ts::iequals_path(m->texture, "x") && !lib.texture(m->texture))
                        std::printf("suit audit: %s: mesh %s: no texture %s (%s)\n", name.c_str(), b.mesh.c_str(), m->texture.c_str(),
                                    where.c_str());
                } else {
                    no_mesh++;
                    std::printf("suit audit: %s: no mesh %s (%s)\n", name.c_str(), b.mesh.c_str(), where.c_str());
                }
        }
        std::printf("suit audit: %zu names in %zu files, %d without a suit, %d meshes missing\n", names.size(), done.size(), missing,
                    no_mesh);
        return 0;
    }
    if (std::getenv("TS_GLOBALS")) {   // debug: the game globals as the lot starts
        std::printf("globals:");
        for (size_t k = 0; k < 48 && k < vm->globals.size(); k++)
            std::printf(" %zu=%d", k, int(vm->globals[k]));
        std::printf("\n");
    }
    // Lots left on a trip, by house number: kept as they were, to come back to.
    std::map<int, std::pair<std::unique_ptr<ts::Lot>, std::unique_ptr<ts::vm::Vm>>> parked;
    vm->count_calls = count_calls;
    for (const auto &r : rel_sets)
        if (vm->hood)
            if (ts::Neighbor *n = vm->hood->by_id(int16_t(r[0]))) {
                auto &vals = n->relationships[int16_t(r[1])];
                if (vals.size() < 2)   // (the daily score and the lifetime one: the socials look at both)
                    vals.resize(2, 0);
                vals[0] = vals[1] = int16_t(r[2]);
                std::printf("relationship %d -> %d set to %d\n", r[0], r[1], r[2]);
            }
    if (watch_from == 0) {
        vm->watch = watch;
        vm->watch_entity = watch_id;
    }
    vm->auto_answer = !show_dialogs;
    vm->watch_lines = watch_lines;
    if (std::getenv("TS_DEBUG_MENU"))   // the menus offer the game's debug interactions too (the garden plot's "Force Growth")
        vm->debug_menu = true;
    if (std::getenv("TS_MOVE_OBJECTS"))   // the move_objects cheat on (the buy and move orders' tests)
        vm->move_objects = true;
    if (start_money >= 0)
        vm->add_money(start_money - vm->budget());
    vm->free_will = free_will_on;
    vm->stray_pets = !std::getenv("TS_NO_STRAYS");   // the viewer's "Stray pets visit: no"
    vm->relationship_decay = rel_decay;
    vm->bill_days = bill_days;
    vm->plant_life = plant_life;
    vm->critters = critters;
    vm->relationship_gain = std::clamp(rel_gain, 1, 3);
    if (seed)
        vm->random_state = uint32_t(seed);
    vm->auto_answer_no = answer_no;
    if (start_hour >= 0 && start_hour < 24) {   // as the set_hour cheat
        vm->clock.hours = start_hour;
        vm->clock.minutes = 0;
        vm->clock.fraction = 0;
        vm->globals[0] = int16_t(start_hour);
        vm->globals[5] = 0;
    }
    auto t0 = clock::now();
    if (const char *save = std::getenv("TS_LOAD_SAVE")) {   // debug: from a save (the viewer's .sav) instead
        std::vector<uint8_t> bytes;
        std::string load_err;
        // (TS_LOAD_FRESH=1: as a trip to a lot built on loads it: nobody on it, its objects started afresh)
        const bool fresh_load = std::getenv("TS_LOAD_FRESH") != nullptr;
        if (!ts::read_file(save, bytes) || !ts::vm::load_state(*vm, bytes.data(), bytes.size(), load_err, !fresh_load, fresh_load)) {
            std::printf("can't load %s: %s\n", save, load_err.c_str());
            return 1;
        }
        if (std::getenv("TS_RESTORE_FAMILY")) {   // debug: as the viewer does on reopening a home (the Bobs, 2026-11-02)
            for (const ts::Family &fam : hood.families) {
                std::printf("family %d \"%s\" house %d members:", int(fam.id), fam.name.c_str(), fam.house);
                for (uint32_t g : fam.members)
                    std::printf(" %08x%s", unsigned(g), content.object(g) ? "" : "(no object)");
                std::printf("\n");
            }
            vm->end_trip_here();
            std::printf("restore_missing_family: %d built\n", vm->restore_missing_family());
        }
        if (const char *mover = std::getenv("TS_MOVE_IN_TWICE")) {   // debug: the move-in fault of before 2026-11-16, then its repair
            const int16_t family = int16_t(std::atoi(mover));
            if (ts::Family *f = hood.family_by_id(family))
                f->house = vm->house;
            auto count = [&] {
                int n = 0;
                for (auto &e : vm->entities)
                    n += e->person && !e->dead && e->info && hood.family_by_id(family) &&
                         std::count(hood.family_by_id(family)->members.begin(), hood.family_by_id(family)->members.end(), e->info->guid);
                return n;
            };
            std::printf("move in twice: %d of the family on the lot at first\n", count());
            std::printf("  restore_missing_family built %d\n", vm->restore_missing_family());
            vm->move_in(family);
            std::printf("  after the move in: %d (the fault made twice as many)\n", count());
            const int took = vm->remove_family_clones();
            std::printf("  remove_family_clones took %d: %d left\n", took, count());
        }
    } else {
        vm->load_lot();
        // TS_CLONE_FAMILY=1 (with TS_MOVE_IN_AGAIN=1): the move-in fault of before 2026-11-16 on a lot
        // from its file: the family living here made a second time, to play a lot with the clones.
        // TS_MOVE_IN_FROM=<house>: the family living in that house moved into this lot instead, a new household,
        // as the viewer does it on a lot from its file (in this run's memory only: nothing is written).
        if (const char *from = std::getenv("TS_MOVE_IN_FROM"))
            if (const ts::Family *lives = hood.family_in_house(std::atoi(from)))
                if (ts::Family *f = hood.family_by_id(lives->id)) {
                    f->house = house;
                    vm->set_family_global();
                    vm->move_in(f->id, true);
                    int people = 0;
                    for (const auto &e : vm->entities)
                        people += e->person && !e->dead && vm->resident(*e);
                    std::printf("move in: the %s family (%lu members) into house %d: %d of them on the lot, the clock %02d:%02d\n", f->name.c_str(),
                                (unsigned long)f->members.size(), house, people, vm->clock.hours, vm->clock.minutes);
                }
        if (std::getenv("TS_CLONE_FAMILY"))
            if (const ts::Family *f = hood.family_in_house(house)) {
                vm->move_in(f->id);
                for (const auto &e : vm->entities)
                    if (e->person && !e->dead && vm->resident(*e))
                        std::printf("clone test: #%d %s, neighbour %d\n", int(e->id), name_of(*e).c_str(), int(e->person_data[31]));
            }
    }
    // (After the lot or the save is there: before, nobody existed yet and the save then put its own
    // selected Sim and random state back, so `select` and `seed` did nothing; 2026-11-04 audit.)
    if (select_sim > 0 && vm->entity(int16_t(select_sim)))
        vm->choose(int16_t(select_sim));
    else if (select_sim > 0)
        std::printf("select: no #%d here\n", select_sim);
    if (seed && std::getenv("TS_LOAD_SAVE"))
        vm->random_state = uint32_t(seed);
    if (start_money >= 0 && vm->budget() != start_money)   // (`money`, again: a save loaded since has its family's own)
        vm->add_money(start_money - vm->budget());
    // Repair (2026-11-03): pets a test turned into people put back. TS_REPAIR_PETS="made:pet:60:65,..."
    // (GUIDs in hex, the pet's person data 60 and 65 as they were); each person goes, the pet stands
    // where they stood with its neighbour record, family place and data back; the lot's and the
    // neighbourhood's saves written to TS_REPAIR_OUT (UserData_HouseNN.sav, UserData_hood.sav).
    if (const char *repair = std::getenv("TS_REPAIR_PETS")) {
        std::string spec = repair;
        size_t at = 0;
        while (at < spec.size()) {
            size_t end = spec.find(',', at);
            if (end == std::string::npos)
                end = spec.size();
            unsigned made = 0, pet = 0;
            int pd60 = 0, pd65 = 0;
            if (std::sscanf(spec.substr(at, end - at).c_str(), "%x:%x:%d:%d", &made, &pet, &pd60, &pd65) == 4) {
                ts::vm::Entity *person = nullptr;
                for (auto &e : vm->entities)
                    if (!e->dead && e->info && e->info->guid == made)
                        person = e.get();
                ts::Neighbor *n = person ? hood.by_id(person->person_data[31]) : nullptr;   // (a record's GUID isn't saved: the pet's again)
                const ts::ObjectInfo *pet_info = content.object(pet);
                if (!person || !n || !pet_info) {
                    std::printf("repair: %08x: person %p neighbour %p pet object %p, skipped\n", made, (void *)person, (void *)n,
                                (void *)pet_info);
                } else {
                    n->guid = pet;
                    if (n->person_data.size() > 65) {
                        n->person_data[60] = int16_t(pd60);
                        n->person_data[65] = int16_t(pd65);
                    }
                    n->body.clear();
                    for (ts::Family &fam : hood.families)
                        std::replace(fam.members.begin(), fam.members.end(), uint32_t(made), uint32_t(pet));
                    auto &mc = vm->made_characters;
                    mc.erase(std::remove_if(mc.begin(), mc.end(), [&](const ts::MadeSim &m) { return m.guid == made; }), mc.end());
                    ts::vm::Entity *e = vm->create(*pet_info, person->tile_x(), person->tile_y(), person->level - 1, person->direction);
                    if (e) {
                        e->x16 = person->x16;
                        e->y16 = person->y16;
                        e->tokens = n->tokens;
                        e->run_entry(*vm, 0, true);
                        vm->refresh_people();
                        e->run_entry(*vm, 1, false);
                    }
                    std::printf("repair: %s #%d (%08x) -> %s #%d (%08x), neighbour %d, 60 %d 65 %d\n", name_of(*person).c_str(),
                                int(person->id), made, e ? name_of(*e).c_str() : "?", e ? int(e->id) : 0, pet, int(n->id), pd60, pd65);
                    vm->remove_now(*person);
                }
            }
            at = end + 1;
        }
        for (int k = 0; k < 30; k++)   // a second for the new ones' inits to settle, as a frame or two would
            vm->tick();
        vm->store_people();
        std::vector<uint8_t> lot_bytes, hood_bytes;
        auto write_all = [](const std::string &path, const std::vector<uint8_t> &bytes) {
            if (FILE *fp = std::fopen(path.c_str(), "wb")) {
                std::fwrite(bytes.data(), 1, bytes.size(), fp);
                std::fclose(fp);
            }
        };
        const char *out = std::getenv("TS_REPAIR_OUT");
        if (out && ts::vm::save_state(*vm, lot_bytes) && ts::vm::save_hood(hood, hood_bytes)) {
            char name[64];
            std::snprintf(name, sizeof name, "/UserData_House%02d.sav", vm->house);
            write_all(std::string(out) + name, lot_bytes);
            write_all(std::string(out) + "/UserData_hood.sav", hood_bytes);
            std::printf("repair: written %s%s (%zu bytes) and UserData_hood.sav (%zu bytes)\n", out, name, lot_bytes.size(),
                        hood_bytes.size());
        } else {
            std::printf("repair: not written (TS_REPAIR_OUT %s)\n", out ? out : "unset");
        }
    }
    int last_spawned = 0;   // (`queue -1 <name>`: the object spawned last, its id not known beforehand)
    auto spawn_now = [&](const Order &sp, int storey = 1) {
        if (const ts::ObjectInfo *info = content.object(uint32_t(sp.id))) {
            ts::vm::Entity *e = vm->create_with_parts(*info, sp.at, std::atoi(sp.name.c_str()), std::max(0, storey - 1), 4);
            for (ts::vm::Entity *part : e->group.empty() ? std::vector<ts::vm::Entity *>{ e } : e->group)
                part->run_entry(*vm, 0, true);
            for (ts::vm::Entity *part : e->group.empty() ? std::vector<ts::vm::Entity *>{ e } : e->group)
                part->run_entry(*vm, 1, false);
            last_spawned = e->id;
            std::printf("spawned %s as #%d\n", name_of(*e).c_str(), e->id);
        } else {
            std::printf("spawn: no object %08x\n", uint32_t(sp.id));
        }
    };
    for (size_t k = 0; k < spawns.size(); k++)
        if (spawn_ticks[k] == 0)
            spawn_now(spawns[k], spawn_levels[k]);
    for (const Set &st : sets)
        if (ts::vm::Entity *e = vm->entity(int16_t(st.id))) {
            if (st.data) {
                if (st.index >= 0 && st.index < 80)
                    e->set_value(st.index, int16_t(st.value));
            } else if (st.attribute) {
                if (st.index >= 0 && size_t(st.index) < e->attributes.size())
                    e->attributes[size_t(st.index)] = int16_t(st.value);
            } else if (st.motive && st.index >= 0 && st.index < 16)
                e->motives[size_t(st.index)] = int16_t(st.value);
            else if (!st.motive && st.index >= 0 && size_t(st.index) < e->person_data.size())
                e->person_data[size_t(st.index)] = int16_t(st.value);
        }
    for (const Given &g : tokens_given)
        if (ts::vm::Entity *e = vm->entity(int16_t(g.id))) {
            ts::Token tk;
            tk.kind = uint8_t(g.kind);
            tk.guid = g.guid;
            e->tokens.push_back(tk);
        }
    auto t1 = clock::now();

    auto queue_now = [&](const Order &o) {
        ts::vm::Entity *obj = vm->menu_owner(vm->entity(int16_t(o.id == -1 ? last_spawned : o.id)));
        ts::vm::Entity *sim = o.by ? vm->entity(int16_t(o.by)) : vm->selected();
        bool queued = false;
        // "#<n>": the object's interaction number n itself, its check and the menu's rules not asked
        // (the designers' Debug entries: the genie lamp's "Force Good/Bad" wishes, whose check is
        // always false).
        if (obj && sim && !o.name.empty() && o.name[0] == '#' && sim->thread) {
            ts::vm::QueuedAction a;
            if (obj->action(*vm, std::atoi(o.name.c_str() + 1), int16_t(obj->id), a)) {
                a.priority = ts::vm::PriorityUser;
                a.check = nullptr;   // (its check not run when it starts: the Force entries' says no always)
                sim->thread->enqueue(std::move(a));
                queued = true;
            }
        }
        if (obj && sim && !queued)
            for (const auto &entry : vm->pie_menu(*sim, *obj)) {
                std::printf("  menu: %s\n", entry.name.c_str());
                if (!queued && entry.name.find(o.name) != std::string::npos)
                    queued = vm->queue_interaction(*sim, *obj, entry.number, entry.param);
            }
        std::printf("%s \"%s\" on #%d for %s\n", queued ? "queued" : "couldn't queue", o.name.c_str(), o.id,
                    sim ? name_of(*sim).c_str() : "nobody");
    };
    for (const Order &o : orders)
        if (o.at == 0)
            queue_now(o);
    if (const char *grow = std::getenv("TS_GROW_TEST"))   // debug: Makin' Magic's Transform on the Sim with this id
        if (ts::vm::Entity *who = vm->entity(int16_t(std::atoi(grow)))) {
            const bool pet = vm->pet_kind(*who) != 0;
            const int16_t old_id = int16_t(who->id);
            const std::string was = name_of(*who);
            const int16_t grown = pet ? vm->pet_to_person(*who) : vm->grow_up(*who);
            std::printf("grow test: %s #%d -> #%d\n", was.c_str(), int(old_id), int(grown));
            if (grown && grown != old_id)
                vm->remove_now(*who);
            if (ts::vm::Entity *g = vm->entity(grown))
                std::printf("grow test: #%d %s age %d gender %d skin %d family %d neighbour %d, walk %s\n", int(grown),
                            name_of(*g).c_str(), int(g->person_data[58]), int(g->person_data[65]), int(g->person_data[60]),
                            int(g->person_data[61]), int(g->person_data[31]),
                            g->walk_animations.empty() ? "-" : g->walk_animations[0].c_str());
        }

    if (show_buildcat || !builds.empty() || std::getenv("TS_RING_CHECK") || std::getenv("TS_ROOF_COUNT")) {
        const std::vector<ts::vm::BuildItem> cat = ts::vm::build_mode_catalog(content);
        if (std::getenv("TS_LOT_VALUE")) {   // debug: the lot's values worked out, against those it shipped with
            const auto v = vm->lot_values();
            std::printf("lot value: stored land %d objects %d architecture %d; worked out objects %d architecture %d "
                        "(objects %d walls %d coverings %d floors %d pool tiles %d)\n",
                        lot->simi.lot_value, lot->simi.objects_value, lot->simi.architecture_value, v.objects, v.architecture,
                        v.arch_objects, v.walls, v.coverings, v.floors, v.pool_tiles);
            std::map<int, int> styles;
            for (int level = 0; level < 2; level++)
                if (!lot->walls[level].empty())
                    for (int y = 0; y < lot->size; y++)
                        for (int x = 0; x < lot->size; x++) {
                            const ts::WallTile &w = lot->wall(x, y, level);
                            if (w.segments & ts::WallTopLeft)
                                styles[w.top_left_style]++;
                            if (w.segments & ts::WallTopRight)
                                styles[w.top_right_style]++;
                        }
            for (const auto &[style, count] : styles)
                std::printf("  wall style %d: %d edges\n", style, count);
            for (const auto &item : ts::vm::build_mode_catalog(content))
                if (item.kind == ts::vm::BuildItem::WallStyle)
                    std::printf("  catalogue wall tool %s: style %d, price %d\n", item.name.c_str(), int(item.pattern), item.price);
        }
        if (show_buildcat) {
            int counts[4] = {};
            for (const auto &item : cat)
                counts[item.kind]++;
            std::printf("build catalogue: %d wall tools, %d floors, %d wall coverings, %d objects\n", counts[0], counts[1],
                        counts[2], counts[3]);
            for (const auto &item : cat)
                if (item.kind != ts::vm::BuildItem::Object || item.price > 0)
                    std::printf("  %d %-12s $%-5d %s %s\n", int(item.kind),
                                item.kind == ts::vm::BuildItem::Object ? ts::vm::build_object_category_name(item.category) : "",
                                item.price, item.name.c_str(), item.file.c_str());
            if (std::getenv("TS_BUILDCAT_TSV"))   // debug: kind, category, name and description a line, tab-separated
                for (const auto &item : cat)
                    if (item.kind != ts::vm::BuildItem::Object || item.price > 0)
                    {
                        const int g = ts::vm::build_subgroup(item);
                        const auto names = ts::vm::build_subgroup_names(item.kind, item.category);
                        std::string desc = item.description;
                        for (char &c : desc)
                            if (c == '\n' || c == '\r' || c == '\t')
                                c = ' ';
                        std::fprintf(stderr, "%d\t%d\t%s\t%s\t%s\n", int(item.kind), item.category,
                                     g >= 0 && size_t(g) < names.size() ? names[size_t(g)].c_str() : "Other", item.name.c_str(),
                                     desc.c_str());
                    }
        }
        auto find = [&](ts::vm::BuildItem::Kind kind, const std::string &what) -> const ts::vm::BuildItem * {
            for (const auto &item : cat)
                if (item.kind == kind && item.name.find(what) != std::string::npos)
                    return &item;
            return nullptr;
        };
        if (std::getenv("TS_ROOF_COUNT")) {   // the roof's faces a storey, as the painter builds them (stairs from the objects)
            ts::RoomMap rooms[ts::kLotLevels];
            for (int level = 0; level < ts::kLotLevels; level++)
                rooms[level] = ts::build_rooms(vm->lot, level);
            std::vector<uint8_t> stairs(size_t(ts::kLotArraySize) * ts::kLotArraySize, 0);
            for (const auto &e : vm->entities)
                if (!e->dead && e->info && (e->info->objd.get(ts::Objd::BuildModeType) == 3 || e->info->label.find("tair") != std::string::npos))
                    std::printf("stairs part %d '%s' build type %d at (%d, %d) level %d%s\n", e->id, e->info->label.c_str(),
                                int(e->info->objd.get(ts::Objd::BuildModeType)), e->tile_x(), e->tile_y(), e->level,
                                e->in_world() ? "" : " (not in the world)");
            for (const auto &e : vm->entities)
                if (!e->dead && !e->person && e->info && e->in_world() && e->level == 2 && e->tile_x() >= 0 && e->tile_y() >= 0 &&
                    e->tile_x() < ts::kLotArraySize && e->tile_y() < ts::kLotArraySize && ts::is_staircase(content, *e->info))
                    stairs[size_t(e->tile_x()) + size_t(e->tile_y()) * ts::kLotArraySize] = 1;
            for (int storey = 0; storey < ts::kLotLevels; storey++)
                std::printf("roof storey %d: %zu faces\n", storey, ts::build_roof(vm->lot, rooms, storey, &stairs).size());
        }
        if (std::getenv("TS_RING_CHECK")) {   // the lot file's pool ring against ours made from scratch
            const std::vector<uint8_t> file = vm->lot.pool_ring;
            vm->lot.pool_ring.clear();
            vm->make_pool_ring();
            int in_file = 0, made = 0, only_file = 0, only_made = 0;
            for (size_t k = 0; k < 64 * 64; k++) {
                const bool f = k < file.size() && file[k], m = k < vm->lot.pool_ring.size() && vm->lot.pool_ring[k];
                in_file += f, made += m, only_file += f && !m, only_made += m && !f;
                if (f != m) {
                    std::printf("ring differs at %d,%d: file %d ours %d\n", int(k % 64), int(k / 64), int(f), int(m));
                    if (std::atoi(std::getenv("TS_RING_CHECK")) == 2) {   // the 7 x 7 round it: P pool, B both, f/o one, # floor, / slope, x not editable; then wall bits
                        const int cx = int(k % 64), cy = int(k / 64);
                        for (int y = cy - 3; y <= cy + 3; y++) {
                            std::printf("   ");
                            for (int x = cx - 3; x <= cx + 3; x++) {
                                const size_t j = size_t(x) + size_t(y) * 64;
                                const bool ff = j < file.size() && file[j], mm = vm->lot.ring_at(x, y);
                                const uint16_t fl = vm->lot.floor(x, y, 0);
                                const auto &alt = vm->lot.altitude;
                                const auto A = [&](int ax, int ay) { return alt.empty() ? 0 : int(alt[size_t(ax) + size_t(ay) * 65]); };
                                const bool sl = A(x, y) != A(x + 1, y) || A(x, y) != A(x, y + 1) || A(x, y) != A(x + 1, y + 1);
                                const char ch = fl == ts::kFloorPool ? 'P' : ff && mm ? 'B' : ff ? 'f' : mm ? 'o' : fl ? '#' : sl ? '/'
                                                : !vm->lot.user_tile(x, y, false) ? 'x' : '.';
                                std::printf("%c%02x ", ch, vm->lot.wall(x, y, 0).segments);
                            }
                            std::printf("\n");
                        }
                    }
                }
            }
            std::printf("ring check: file %d, ours %d, only in the file %d, only ours %d\n", in_file, made, only_file, only_made);
        }
        for (const BuildOrder &b : builds) {
            std::string why;
            const int before = vm->budget();
            int r = -1;
            if (b.kind == "terrain") {
                const int how = b.what == "raise" ? 1 : b.what == "lower" ? -1 : 0;
                int total = 0;
                for (int n = 0; n < std::max(1, b.level); n++) {
                    r = vm->shape_terrain(b.v[0], b.v[1], b.v[2], b.v[3], how, why);
                    if (r <= 0)
                        break;
                    total++;
                }
                std::printf("terrain %d %d %d %d %s: %d stroke(s) done%s%s; corner (%d, %d) now %d; money $%d -> $%d\n", b.v[0], b.v[1], b.v[2],
                            b.v[3], b.what.c_str(), total, why.empty() ? "" : ", then: ", why.c_str(), b.v[0], b.v[1],
                            int(vm->lot.altitude.empty() ? 0 : vm->lot.altitude[size_t(b.v[0]) + size_t(b.v[1]) * (ts::kLotArraySize + 1)]),
                            before, vm->budget());
                continue;
            }
            if (b.kind == "wall" || b.kind == "unwall") {
                const ts::vm::BuildItem *tool = find(ts::vm::BuildItem::WallStyle, "Wall Tool");
                r = tool ? vm->build_walls(b.v[0], b.v[1], b.v[2], b.v[3], b.level, *tool, b.kind == "unwall", why) : -1;
            } else if (b.kind == "floor") {
                const ts::vm::BuildItem *f = b.what == "-" ? nullptr : find(ts::vm::BuildItem::Floor, b.what);
                if (b.what != "-" && !f)
                    why = "no such floor";
                else
                    r = vm->build_floor(b.v[0], b.v[1], b.v[2], b.v[3], b.level, f, why);
            } else {
                const ts::vm::BuildItem *w = find(ts::vm::BuildItem::Wallpaper, b.what);
                if (!w)
                    why = "no such covering";
                else
                    r = vm->build_wallpaper(b.v[0], b.v[1], b.level, b.v[2], *w, why);
            }
            std::printf("%s %d %d %d %d %s: %s; money $%d -> $%d\n", b.kind.c_str(), b.v[0], b.v[1], b.v[2], b.v[3],
                        b.what.c_str(), r > 0 ? "done" : why.c_str(), before, vm->budget());
        }
    }
    if (show_catalog || !buys.empty()) {
        const std::vector<ts::vm::CatalogItem> catalog = ts::vm::build_catalog(content);
        if (show_catalog) {
            int last = -1;
            for (const auto &item : catalog) {
                if (item.category != last) {
                    last = item.category;
                    std::printf("\n%s:\n", ts::vm::catalog_category_name(item.category));
                }
                std::printf("  $%-6d %-40s sub %04x  guid %08x  %s\n", item.price, item.name.c_str(), item.subsort,
                            item.info->guid, item.info->label.c_str());
            }
            std::printf("%zu in the catalogue\n", catalog.size());
        }
        for (const BuyOrder &b : buys) {
            std::string why;
            bool ok = false;
            const int before = vm->budget();
            if (b.kind == "buy") {
                const ts::vm::CatalogItem *found = nullptr;
                const uint32_t guid = uint32_t(std::strtoul(b.what.c_str(), nullptr, 16));
                for (const auto &item : catalog)
                    if (item.info->guid == guid || item.name.find(b.what) != std::string::npos) {
                        found = &item;
                        break;
                    }
                static ts::vm::CatalogItem from_build;   // doors, windows, stairs: build mode's objects
                if (!found)
                    for (const auto &item : ts::vm::build_mode_catalog(content))
                        if (item.kind == ts::vm::BuildItem::Object &&
                            (item.info->guid == guid || item.name.find(b.what) != std::string::npos)) {
                            from_build = ts::vm::CatalogItem();
                            from_build.info = item.info;
                            from_build.name = item.name;
                            from_build.price = item.price;
                            found = &from_build;
                            break;
                        }
                if (!found) {
                    std::printf("buy: no \"%s\" in the catalogue\n", b.what.c_str());
                    continue;
                }
                ok = vm->hold_new(*found, why);
                if (ok) {
                    ts::vm::Entity *onto = nullptr;
                    const std::string problem = vm->placement_problem(b.x, b.y, b.level, b.dir, &onto);
                    std::printf("buy %s ($%d) at (%d, %d) facing %d: %s%s\n", found->name.c_str(), found->price, b.x, b.y,
                                b.dir, problem.empty() ? "fits" : problem.c_str(),
                                onto ? (" on #" + std::to_string(onto->id) + " " + name_of(*onto)).c_str() : "");
                    if (!problem.empty())
                        for (ts::vm::Entity *part : vm->held.obj->group.empty() ? std::vector<ts::vm::Entity *>{ vm->held.obj } : vm->held.obj->group)
                            std::printf("    part #%d: walls %04x placement %04x heights %04x flags %04x\n", part->id,
                                        uint16_t(part->value(ts::vm::VarWallPlacementFlags)), uint16_t(part->value(ts::vm::VarPlacementFlags)),
                                        uint16_t(part->value(ts::vm::VarAllowedHeightFlags)), uint16_t(part->value(ts::vm::VarFlags)));
                    ok = vm->place_held(b.x, b.y, b.level, b.dir, why);
                    if (!ok)
                        vm->drop_held();
                    else
                        std::printf("  placed as #%d; description: %s\n", vm->entities.back()->id,
                                    vm->catalog_description(*found->info).c_str());
                }
            } else if (b.kind == "move") {
                ok = vm->hold_existing(vm->entity(int16_t(std::atoi(b.what.c_str()))), why) &&
                     vm->place_held(b.x, b.y, b.level, b.dir, why);
                if (!ok)
                    vm->drop_held();
            } else {
                ts::vm::Entity *e = vm->entity(int16_t(std::atoi(b.what.c_str())));
                std::printf("sell #%s (%s) for $%d\n", b.what.c_str(), e ? name_of(*e).c_str() : "?", vm->sell_value(e));
                ok = vm->sell(e, why);
            }
            std::printf("%s %s: %s; money $%d -> $%d\n", b.kind.c_str(), b.what.c_str(), ok ? "done" : why.c_str(),
                        before, vm->budget());
        }
    }
    for (int id : menus_of) {   // "menu #id: <name>" a line, for the interaction sweep (tools/interaction_sweep.py)
        ts::vm::Entity *obj = vm->menu_owner(vm->entity(int16_t(id)));
        ts::vm::Entity *sim = vm->selected();
        if (ts::vm::Entity *own = vm->entity(int16_t(id)); own && own != obj && own->tree_table && std::getenv("TS_MENU_OWN"))
            obj = own;   // (debug: the object's own table, not its menu owner's)
        if (obj && !sim && obj->tree_table) {   // nobody selected (a community lot): the table itself
            std::printf("menu #%d is %s\n", int(obj->id), obj->info ? obj->info->label.c_str() : "?");
            for (const auto &ia : obj->tree_table->interactions) {
                ts::vm::QueuedAction a;
                obj->action(*vm, int(ia.tta_index), int16_t(obj->id), a);
                std::printf("menu #%d table (category %d): #%u \"%s\" (action %u, test %u, flags %08x)\n", int(obj->id),
                            int(obj->value(ts::vm::VarCategory)), unsigned(ia.tta_index), a.name.c_str(), unsigned(ia.action),
                            unsigned(ia.test), unsigned(ia.flags));
            }
            continue;
        }
        if (!obj || !sim) {
            std::printf("menu #%d: (no object or nobody)\n", id);
            continue;
        }
        if (obj->info)   // the name the hover and the menu show (object_menu)
            std::printf("menu #%d name: %s\n", int(obj->id), ts::object_menu(content, obj->info->guid).object_name.c_str());
        for (const auto &entry : vm->pie_menu(*sim, *obj))
            {
                std::string trees;   // the entry's trees and flags (TS_MENU_WHY), for reading an object's menu
                if (std::getenv("TS_MENU_WHY") && obj->tree_table)
                    for (const auto &ia : obj->tree_table->interactions)
                        if (int(ia.tta_index) == entry.number) {
                            char b[80];
                            std::snprintf(b, sizeof b, " (action %u, test %u, flags %08x)", unsigned(ia.action), unsigned(ia.test),
                                          unsigned(ia.flags));
                            trees = b;
                        }
                std::printf("menu #%d: %s%s\n", int(obj->id), entry.name.c_str(), trees.c_str());
            }
    }
    if (show_values)
        for (auto &e : vm->entities)
            if (!e->person && !e->dead && e->info && (e->group.empty() || e->info->objd.get(ts::Objd::SubIndex) == 0))
                std::printf("  #%-4d %-36s price $%-5d value $%-5d data41 %-5d movable %s\n", e->id, name_of(*e).c_str(),
                            (e->master ? e->master : e->info)->objd.get(ts::Objd::Price), vm->sell_value(e.get()),
                            e->data[ts::vm::VarCurrentValue], vm->movable_problem(e.get(), true).c_str());

    auto call_now = [&](const Order &o) {
        ts::vm::Entity *e = vm->entity(int16_t(o.id));
        ts::vm::CodeOwner owner;
        const ts::vm::Routine *r = e ? e->tree_by_name(*vm, o.name, owner) : nullptr;
        if (!r) {
            std::printf("call: no \"%s\" on #%d\n", o.name.c_str(), o.id);
            return;
        }
        ts::vm::Frame f;
        f.routine = r;
        f.caller = f.callee = e;
        f.stack_id = int16_t(e->id);
        f.owner = owner;
        f.args.assign(4, 0);
        f.locals.assign(r->locals, 0);
        const ts::vm::Exit result = e->thread->run_now(std::move(f));
        std::printf("call \"%s\" on #%d: %s\n", o.name.c_str(), o.id,
                    result == ts::vm::Exit::ReturnTrue ? "true" : result == ts::vm::Exit::Error ? "error" : "false");
    };
    // `chaos`: a player at random (names that send a Sim off the lot are left alone).
    int chaos_next = 600;
    auto chaos_step = [&](int tick) {
        if (tick < chaos_next)
            return;
        chaos_next = tick + 600 + int(chaos_rng() % 1800);
        std::vector<ts::vm::Entity *> family;
        for (auto &e : vm->entities)
            if (e->person && !e->dead && e->thread && e->in_world() && vm->on_lot(*e) && vm->resident(*e))
                family.push_back(e.get());
        if (family.empty())
            return;
        ts::vm::Entity &sim = *family[chaos_rng() % family.size()];
        if (chaos_rng() % 4 == 0 && !sim.thread->queue.empty()) {
            const ts::vm::QueuedAction &a = sim.thread->queue[chaos_rng() % sim.thread->queue.size()];
            std::printf("chaos %d: %s #%d cancels \"%s\"\n", tick, name_of(sim).c_str(), int(sim.id), a.name.c_str());
            sim.thread->cancel(a.uid);
            return;
        }
        std::vector<ts::vm::Entity *> things;
        for (auto &e : vm->entities)
            if (e.get() != &sim && !e->dead && e->in_world() && e->info && vm->menu_owner(e.get()) == e.get())
                things.push_back(e.get());
        for (int tries = 0; tries < 8 && !things.empty(); tries++) {
            ts::vm::Entity &obj = *things[chaos_rng() % things.size()];
            std::vector<ts::vm::Vm::MenuEntry> menu;
            for (auto &entry : vm->pie_menu(sim, obj)) {
                bool away = false;
                for (const char *word : { "Downtown", "Vacation", "Studio Town", "Magic Town", "Old Town", "Cab",
                                          "Go Home", "Somewhere Else", "Move Out" })
                    away = away || entry.name.find(word) != std::string::npos;
                if (!away)
                    menu.push_back(entry);
            }
            if (menu.empty())
                continue;
            const auto &entry = menu[chaos_rng() % menu.size()];
            const bool queued = vm->queue_interaction(sim, obj, entry.number, entry.param);
            std::printf("chaos %d: %s #%d %s \"%s\" on %s #%d\n", tick, name_of(sim).c_str(), int(sim.id),
                        queued ? "asked to" : "couldn't", entry.name.c_str(), name_of(obj).c_str(), int(obj.id));
            return;
        }
    };
    if (stalls_on) {
        const std::string h = argv[2];
        stalls.lot = h.substr(h.find_last_of("/\\") + 1);
    }
    double run_ms = 0;
    for (int i = 0; i < ticks; i++) {
        // TS_PEST_CENSUS=1: debug, each game hour a line when the lot's pests have changed: the roach swarms
        // (Roaches.iff's zero-extent objects) on the lot and off it, their controller's attributes (0 the day it
        // last tried, 1 the hour it tries at), and whether the raccoon (El Bandito) is on the lot.
        if (std::getenv("TS_PEST_CENSUS") && vm->clock.minutes == 0 && vm->clock.fraction == 0) {
            int on = 0, off = 0, bandit = 0, between = 0;
            std::string controller;
            for (const auto &e : vm->entities) {
                if (!e || e->dead || !e->info)
                    continue;
                const bool roach_file = e->info->where.find("Roaches.iff") != std::string::npos;
                if (roach_file && e->flag(0x4)) {
                    (e->in_world() ? on : off)++;
                    if (e->in_world() && (e->x16 % 16 != 8 || e->y16 % 16 != 8))
                        between++;
                } else if (roach_file) {
                    controller = " controller #" + std::to_string(e->id) + " attrs";
                    for (int16_t a : e->attributes)
                        controller += " " + std::to_string(a);
                }
                std::string label = e->info->label;
                for (char &c : label)
                    c = char(std::tolower(uint8_t(c)));
                if (e->in_world() && (label.find("raccoon") != std::string::npos || label.find("bandit") != std::string::npos))
                    bandit++;
                if (label.find("npc controller - unleashed") != std::string::npos) {   // (attribute 7: the raccoon's days to wait, 5 the skunk's)
                    controller += "; Unleashed's NPC controller #" + std::to_string(e->id) + " attrs";
                    for (int16_t a : e->attributes)
                        controller += " " + std::to_string(a);
                }
            }
            static std::string last;
            char line[256];
            std::snprintf(line, sizeof line, "roaches on the lot %d (off a tile's middle %d), off it %d;%s; raccoon here %d", on, between,
                          off, controller.c_str(), bandit);
            if (last != line) {
                last = line;
                std::printf("pests: day %d %02d:00 (tick %d): %s\n", vm->clock.day, vm->clock.hours, i, line);
            }
        }
        for (Place &pl : places)
            if (!pl.done && i >= pl.at)
                if (ts::vm::Entity *sim = vm->entity(int16_t(pl.sim)); sim && sim->person && !sim->container) {
                    pl.done = true;
                    sim->route = {};
                    sim->set_position(int16_t(pl.x * 16 + 8), int16_t(pl.y * 16 + 8), pl.level > 0 ? pl.level : sim->level);
                    std::printf("place: #%d at (%d, %d) level %d at tick %d\n", pl.sim, pl.x, pl.y, int(sim->level), i);
                }
        if (strand_at >= 0 && i >= strand_at)
            if (ts::vm::Entity *sim = vm->entity(int16_t(strand_sim)); sim && sim->person && !sim->container && sim->thread &&
                                                                       !sim->thread->in_interaction() && sim->thread->queue.empty()) {
                sim->route = {};
                sim->set_position(-1, -1, sim->level);
                std::printf("strand: #%d %s out of the world at tick %d\n", strand_sim, name_of(*sim).c_str(), i);
                strand_at = -1;
            }
        if (strand_sim && strand_at < 0 && i % 300 == 0)
            if (const ts::vm::Entity *sim = vm->entity(int16_t(strand_sim)); sim && sim->thread) {
                std::string doing;
                for (const auto &fr : sim->thread->stack)
                    doing += (doing.empty() ? "" : " > ") + (fr.routine ? fr.routine->name : std::string("?"));
                std::printf("stranded? tick %d [%d:%02d]: #%d %s, %s, queue %d; %s\n", i, vm->clock.hours, vm->clock.minutes, strand_sim,
                            vm->on_lot(*sim) ? "on the lot" : "OUT OF THE WORLD", sim->thread->in_interaction() ? "in an interaction" : "idle",
                            int(sim->thread->queue.size()), doing.c_str());
            }
        if (trip_at >= 0 && i >= trip_at && trip_house != 0) {
            if (ts::vm::Entity *sim = vm->selected(); sim && vm->on_lot(*sim)) {
                std::printf("trip: %s to lot %d at tick %d (no cab)\n", sim->info ? sim->info->label.c_str() : "?", trip_house, i);
                vm->start_trip(*sim, trip_house);
                trip_at = -1;
            }
        }
        if (chaos_on)
            chaos_step(i);
        if (std::getenv("TS_CHANGE_COUNT")) {   // debug: how often each object's look changes (what makes the painter draw it afresh)
            struct Look {
                int16_t graphic, direction, flags, placement, x, y;
                uint64_t dyn;
                bool operator!=(const Look &o) const
                {
                    return graphic != o.graphic || direction != o.direction || flags != o.flags || placement != o.placement ||
                           x != o.x || y != o.y || dyn != o.dyn;
                }
            };
            static std::map<int, Look> last;
            static std::map<int, std::array<int, 4>> changes;   // all, graphic, flags, dynamic sprites
            for (const auto &e : vm->entities) {
                if (e->dead || e->person || !e->in_world())
                    continue;
                const Look now{ e->value(0), int16_t(e->direction), e->value(8), e->value(13), e->x16, e->y16, e->dynamic_sprites };
                auto it = last.find(e->id);
                if (it != last.end() && it->second != now) {
                    auto &c = changes[e->id];
                    c[0]++;
                    c[1] += it->second.graphic != now.graphic;
                    c[2] += it->second.flags != now.flags;
                    c[3] += it->second.dyn != now.dyn;
                }
                last[e->id] = now;
            }
            if (i == ticks - 1) {
                std::vector<std::pair<int, int>> top;
                for (const auto &[id, c] : changes)
                    top.push_back({ c[0], id });
                std::sort(top.rbegin(), top.rend());
                for (size_t k = 0; k < top.size() && k < 25; k++) {
                    const ts::vm::Entity *e = vm->entity(int16_t(top[k].second));
                    const auto &c = changes[top[k].second];
                    std::printf("changes: #%d %s at (%d, %d): %d in %d ticks (graphic %d, flags %d, dynamic sprites %d)\n", top[k].second,
                                e ? name_of(*e).c_str() : "?", e ? e->tile_x() : -1, e ? e->tile_y() : -1, c[0], ticks, c[1], c[2], c[3]);
                }
            }
        }
        if (quit_at > 0 && i == quit_at && !home_save.empty()) {
            // `quit_at`: the game quit mid-trip and the home lot opened again from the save
            // made as they left (its Sims' code gone), as the viewer does after a restart.
            parked.clear();
            // TS_QUIT_ABANDON=1: the visit abandoned instead ("Leaving?" answered OK, the viewer's
            // abandon_trip): the trip forgotten before the home opens from that save.
            const bool abandon = std::getenv("TS_QUIT_ABANDON") != nullptr;
            if (abandon)
                hood.travel = ts::Travel();
            house = home_house;
            lot = std::make_unique<ts::Lot>();
            std::vector<uint8_t> lot_bytes;
            if (!ts::read_file(house_file(house), lot_bytes) || !ts::load_lot(lot_bytes.data(), lot_bytes.size(), *lot, err))
                return 1;
            vm = std::make_unique<ts::vm::Vm>(content, *lot, &hood, house);
            vm->auto_answer = !show_dialogs;
            std::string load_err;
            if (!ts::vm::load_state(*vm, home_save.data(), home_save.size(), load_err, false)) {
                std::printf("can't reload home: %s\n", load_err.c_str());
                return 1;
            }
            vm->end_trip_here();
            if (abandon) {   // (the rest of what the viewer does opening a home from its save)
                vm->restore_missing_family();
                vm->remove_visiting_families();
                vm->remove_family_clones();
            }
            std::printf("[%d:%02d] quit and reopened house %d; trip %s\n", vm->clock.hours, vm->clock.minutes, house,
                        hood.travel.to_house ? "still on" : "over");
            for (const auto &e : vm->entities)
                if (e->person && !e->dead && vm->resident(*e)) {
                    std::string doing;
                    if (e->thread)
                        for (const auto &fr : e->thread->stack)
                            doing += (doing.empty() ? "" : " > ") + (fr.routine ? fr.routine->name : std::string("?"));
                    std::printf("  home: #%d %s %s at (%d, %d) level %d, in %s; %s\n", int(e->id), name_of(*e).c_str(),
                                vm->on_lot(*e) ? "on the lot" : "OFF THE LOT", e->tile_x(), e->tile_y(), int(e->level),
                                e->container && e->container->info ? e->container->info->label.c_str() : "nothing", doing.c_str());
                }
        }
        for (const Order &o : calls_to)
            if (i == o.at)
                call_now(o);
        // debug: TS_POOL_AT="<tick> <x0> <y0> <x1> <y1>": the Pool Tool dug over that rectangle at that tick, with the Sims
        // where they are (the player building while a walk is under way)
        if (static const char *pool_at = std::getenv("TS_POOL_AT"); pool_at) {
            int at = -1, px0 = 0, py0 = 0, px1 = 0, py1 = 0;
            if (std::sscanf(pool_at, "%d %d %d %d %d", &at, &px0, &py0, &px1, &py1) == 5 && i == at)
                for (const auto &item : ts::vm::build_mode_catalog(content))
                    if (item.kind == ts::vm::BuildItem::Floor && item.pattern == ts::kFloorPool) {
                        std::string why;
                        const int r = vm->build_pool(px0, py0, px1, py1, 1, item, false, why);
                        std::printf("pool at tick %d: (%d, %d)-(%d, %d): %d%s%s\n", i, px0, py0, px1, py1, r, why.empty() ? "" : ", ",
                                    why.c_str());
                        break;
                    }
        }
        // debug: TS_WALL_AT="<tick> <x0> <y0> <x1> <y1>": the Wall Tool along that line (corners, as `wall`) at that tick,
        // on the ground storey, with the Sims where they are
        if (static const char *wall_at = std::getenv("TS_WALL_AT"); wall_at) {
            int at = -1, wx0 = 0, wy0 = 0, wx1 = 0, wy1 = 0;
            if (std::sscanf(wall_at, "%d %d %d %d %d", &at, &wx0, &wy0, &wx1, &wy1) == 5 && i == at)
                for (const auto &item : ts::vm::build_mode_catalog(content))
                    if (item.kind == ts::vm::BuildItem::WallStyle && item.name.find("Wall Tool") != std::string::npos) {
                        std::string why;
                        const int r = vm->build_walls(wx0, wy0, wx1, wy1, 1, item, false, why);
                        std::printf("wall at tick %d: (%d, %d)-(%d, %d): %d%s%s\n", i, wx0, wy0, wx1, wy1, r, why.empty() ? "" : ", ",
                                    why.c_str());
                        break;
                    }
        }
        // debug: TS_DOOR_AT="<tick> <x> <y> <facing> <part of its name>": a door (or anything of build mode's) bought and put
        // there at that tick, as build mode puts it
        if (static const char *door_at = std::getenv("TS_DOOR_AT"); door_at) {
            int at = -1, dx = 0, dy = 0, dd = 0, used = 0;
            if (std::sscanf(door_at, "%d %d %d %d %n", &at, &dx, &dy, &dd, &used) == 4 && i == at) {
                const std::string want = door_at + used;
                bool found = false;
                for (const auto &item : ts::vm::build_mode_catalog(content))
                    if (item.kind == ts::vm::BuildItem::Object && item.name.find(want) != std::string::npos) {
                        ts::vm::CatalogItem c;
                        c.info = item.info;
                        c.name = item.name;
                        c.price = item.price;
                        std::string why;
                        const bool ok = vm->hold_new(c, why) && vm->place_held(dx, dy, 1, dd, why);
                        if (!ok)
                            vm->drop_held();
                        std::printf("door at tick %d: %s at (%d, %d) facing %d: %s%s\n", i, item.name.c_str(), dx, dy, dd,
                                    ok ? "placed" : "not placed: ", ok ? "" : why.c_str());
                        found = true;
                        break;
                    }
                if (!found)
                    std::printf("door at tick %d: no \"%s\" in build mode\n", i, want.c_str());
            }
        }
        if (static const char *coat = std::getenv("TS_COAT_TEST"); coat && i == 1) {   // debug: <pet id>:<coat>: the coat calls (generic 29-31)
            if (ts::vm::Entity *pet = vm->entity(int16_t(std::atoi(coat))); pet && std::strchr(coat, ':')) {
                const int want = std::atoi(std::strchr(coat, ':') + 1);
                std::printf("coat test: %s: %d coats, wearing %d\n", name_of(*pet).c_str(), int(vm->suits_of(*pet, 0).size()),
                            int(vm->suit_index(*pet, 0)));
                const int before = vm->set_suit(*pet, 0, want);
                std::printf("coat test: set %d (was %d), now wearing %d: %s\n", want, before, int(vm->suit_index(*pet, 0)),
                            ts::sim_body_strings(content, *pet->info).size() > 1 ? ts::sim_body_strings(content, *pet->info)[1].c_str() : "?");
            }
        }
        for (size_t k = 0; k < spawns.size(); k++)
            if (spawn_ticks[k] > 0 && i == spawn_ticks[k])
                spawn_now(spawns[k], spawn_levels[k]);
        for (const Order &o : orders)
            if (o.at > 0 && i == o.at)
                queue_now(o);
        if (watch_from > 0 && i == watch_from) {
            vm->watch = watch;
            vm->watch_entity = watch_id;
        }
        if (static const char *cancel = std::getenv("TS_CANCEL"); cancel && std::strchr(cancel, ':')) {
            // debug: TS_CANCEL=<sim id>:<name>, the player cancelling that Sim's waiting actions of that name
            static std::set<uint16_t> done;
            if (ts::vm::Entity *sim = vm->entity(int16_t(std::atoi(cancel))); sim && sim->thread)
                for (size_t q = 0; q < sim->thread->queue.size(); q++) {
                    const ts::vm::QueuedAction &qa = sim->thread->queue[q];
                    bool named = false;   // TS_CANCEL=<sim>:<name>[,<name>...]
                    for (std::string rest = std::strchr(cancel, ':') + 1; !rest.empty();) {
                        const size_t comma = rest.find(',');
                        const std::string one = rest.substr(0, comma);
                        named = named || (!one.empty() && qa.name.find(one) != std::string::npos);
                        rest = comma == std::string::npos ? std::string() : rest.substr(comma + 1);
                    }
                    if (named && done.insert(qa.uid).second) {
                        std::printf("[tick %d] cancel \"%s\" of #%d\n", i, qa.name.c_str(), sim->id);
                        sim->thread->cancel(qa.uid);
                        break;
                    }
                }
        }
        auto a = clock::now();
        try {
            vm->tick();
        } catch (const std::bad_alloc &) {   // as the Vita's game thread: the tick cut short, the game goes on
            std::printf("a tick ran out of memory at tick %d: the next one goes on\n", i);
        }
        if (overlaps)
            overlaps->check(*vm);
        // TS_WALL_WATCH=1: a Sim standing (not walking, not seated or held) with its box across a wall,
        // once a spot, with what it's doing (Linda in the bathroom's wall, the user's 2026-11-05 report).
        static const bool wall_watch = std::getenv("TS_WALL_WATCH") != nullptr;
        static std::set<std::tuple<int, int, int>> wall_seen;
        if (wall_watch && i % 30 == 0)
            for (auto &up : vm->entities) {
                const ts::vm::Entity &e = *up;
                if (e.dead || !e.person || !e.in_world() || e.container || e.route.state == ts::vm::Entity::Route::Walking ||
                    !ts::vm::person_box_hits_wall(*vm, e, e.x16, e.y16, e.level))
                    continue;
                if (!wall_seen.insert({ int(e.id), int(e.x16), int(e.y16) }).second)
                    continue;
                std::string doing = "?";
                if (e.thread && !e.thread->stack.empty() && e.thread->stack.back().routine)
                    doing = e.thread->stack.back().routine->name;
                std::printf("in wall: tick %d #%d %s at (%.2f, %.2f) level %d, in %s\n", i, int(e.id), name_of(e).c_str(),
                            e.x16 / 16.0, e.y16 / 16.0, int(e.level), doing.c_str());
            }
        for (const ts::vm::Vm::Attention &at : vm->attention)
            std::printf("attention: #%d %s %s \"%s\" %d s (tick %d; %s)\n", int(at.object), at.start ? "start" : "stop",
                        at.centre ? "view" : "notice", at.text.c_str(), at.seconds, i + 1, at.source.c_str());
        vm->attention.clear();
        if (stalls_on)
            stalls.tick(*vm, i + 1);
        if (save_at > 0 && i + 1 == save_at) {
            std::vector<uint8_t> bytes;
            if (ts::vm::save_state(*vm, bytes))
                if (FILE *out = std::fopen(save_to.c_str(), "wb")) {
                    std::fwrite(bytes.data(), 1, bytes.size(), out);
                    std::fclose(out);
                    std::printf("saved at tick %d: %s\n", save_at, save_to.c_str());
                }
        }
        if (std::getenv("TS_MOTIVES") && i % 1800 == 0)   // debug: each Sim's motives every game hour
            for (auto &e : vm->entities)
                if (!e->dead && e->person && e->info && vm->resident(*e)) {
                    std::printf("[%02d:%02d] %-10s", vm->clock.hours, vm->clock.minutes, name_of(*e).c_str());
                    for (int m = 0; m < 16; m++)
                        std::printf(" %4d", int(e->motives[size_t(m)]));
                    std::printf("\n");
                }
        // debug: a Sim gone through a wall (TS_WALL_CROSS=1): from one tile to the next with a wall between and
        // no door on either, or a jump of more than a tile and a half, with what each was running.
        if (static const bool cross = std::getenv("TS_WALL_CROSS") != nullptr; cross) {
            static std::unordered_map<int, std::tuple<int, int, int, bool, const void *>> was;   // id -> x16, y16, level, placed, which
            auto routine_of = [](const ts::vm::Entity &e) {
                std::string out;
                if (e.thread)
                    for (const auto &f : e.thread->stack)
                        out += (out.empty() ? "" : " > ") + (f.routine ? f.routine->name : std::string("?"));
                return out;
            };
            auto segs = [&](int x, int y, int l) -> uint8_t {
                return x >= 0 && y >= 0 && x < ts::kLotArraySize && y < ts::kLotArraySize && l >= 0 && l < ts::kLotLevels &&
                               !vm->lot.walls[size_t(l)].empty()
                           ? vm->lot.wall(x, y, l).segments
                           : uint8_t(0);
            };
            auto door_at = [&](int x, int y, int level) {
                for (auto &o : vm->entities)
                    if (!o->dead && !o->person && o->info && o->in_world() && o->level == level && o->tile_x() == x && o->tile_y() == y) {
                        const std::string &n = o->info->label;
                        if (n.find("Door") != std::string::npos || n.find("door") != std::string::npos ||
                            n.find("Gate") != std::string::npos || n.find("Arch") != std::string::npos ||
                            n.find("Portal") != std::string::npos)
                            return true;
                    }
                return false;
            };
            for (auto &e : vm->entities) {
                if (e->dead || !e->person || !e->info)
                    continue;
                const bool placed = e->in_world() && !e->container;
                auto it = was.find(e->id);
                if (placed && it != was.end() && std::get<3>(it->second) && std::get<2>(it->second) == e->level &&
                    std::get<4>(it->second) == e.get()) {   // (an id given again to someone new: not a move)
                    const int px = std::get<0>(it->second), py = std::get<1>(it->second);
                    const int ax = px / 16, ay = py / 16, bx = e->tile_x(), by = e->tile_y(), l = e->level - 1;
                    const double jump = std::hypot(e->x16 - px, e->y16 - py) / 16.0;
                    bool through = false;
                    if (std::abs(bx - ax) + std::abs(by - ay) == 1) {
                        const uint8_t a = segs(ax, ay, l), b = segs(bx, by, l);
                        if (bx == ax + 1)
                            through = (a & ts::WallBottomRight) || (b & ts::WallTopLeft);
                        else if (bx == ax - 1)
                            through = (a & ts::WallTopLeft) || (b & ts::WallBottomRight);
                        else if (by == ay + 1)
                            through = (a & ts::WallBottomLeft) || (b & ts::WallTopRight);
                        else
                            through = (a & ts::WallTopRight) || (b & ts::WallBottomLeft);
                        if (through && (door_at(ax, ay, e->level) || door_at(bx, by, e->level)))
                            through = false;
                    }
                    if (through || jump > 1.5)
                        std::printf("[tick %d %02d:%02d] %s #%d %s: (%.2f, %.2f) -> (%.2f, %.2f) level %d, in %s\n", i, vm->clock.hours,
                                    vm->clock.minutes, through ? "THROUGH A WALL" : "jump", e->id, name_of(*e).c_str(), px / 16.0,
                                    py / 16.0, e->x16 / 16.0, e->y16 / 16.0, e->level, routine_of(*e).c_str());
                }
                was[e->id] = { e->x16, e->y16, e->level, placed, e.get() };
            }
        }
        if (static const char *track = std::getenv("TS_TRACK"); track && i % 24 == 0)   // debug: where these are, each second
            for (auto &e : vm->entities)
                if (!e->dead && e->info && (e->in_world() || e->container) && name_of(*e).find(track) != std::string::npos)
                    std::printf("tick %d %02d:%02d #%d %s at (%.2f, %.2f) level %d facing %d%s\n", i, vm->clock.hours,
                                vm->clock.minutes, e->id, name_of(*e).c_str(), e->x16 / 16.0, e->y16 / 16.0, e->level,
                                e->direction,
                                (std::string(e->container ? (" in #" + std::to_string(e->container->id) +
                                                              (e->container->person ? " (a person)" : ""))
                                                           : "") +
                                 (e->person && e->person_data.size() > 65 && std::getenv("TS_TRACK_DATA")
                                      ? "; personality " + std::to_string(e->person_data[2]) + " " + std::to_string(e->person_data[3]) + " " +
                                            std::to_string(e->person_data[4]) + " " + std::to_string(e->person_data[5]) + " " +
                                            std::to_string(e->person_data[6]) + " " + std::to_string(e->person_data[7]) + ", age " +
                                            std::to_string(e->person_data[58]) + ", kind " + std::to_string(e->person_data[65]) +
                                            ", neighbour " + std::to_string(e->person_data[31]) + ", guid " +
                                            std::to_string(e->info ? e->info->guid : 0)
                                      : ""))
                                    .c_str());
        run_ms += std::chrono::duration<double, std::milli>(clock::now() - a).count();
        for (const auto &e : vm->sounds) {
            if (!e.stop)
                sound_events[e.name]++;
            if (std::getenv("TS_SOUND_LOG"))   // every sound event as it comes
                if (const ts::vm::Entity *src = vm->entity(int16_t(e.source)))
                    std::printf("[tick %d] sound %s #%d %s%s%s%s\n", i, e.stop ? "(stop all)" : e.name.c_str(), e.source,
                                name_of(*src).c_str(), e.loop ? " loop" : "", e.no_pan ? " unpanned" : "",
                                src->in_world() ? "" : " OFF THE LOT");
            if (hit) {
                if (e.stop) {
                    hit->stop(e.source);
                } else {
                    hit->play(e.name, e.source, e.vars.data(), e.loop);
                }
            }
        }
        vm->sounds.clear();
        if (hit)
            for (int k = 0; k < 2; k++) {   // HIT runs 60 times a second, the game 30
                hit_log->tick();
                hit->tick();
            }
        for (auto &d : vm->dialogs)
            if (d.response < 0) {
                std::printf("[%d:%02d] dialog %d%s from #%d (%s): %s | %s [%s/%s/%s]\n", vm->clock.hours,
                            vm->clock.minutes, d.type, d.blocking ? "" : " (no wait)", d.caller, d.source.c_str(),
                            d.title.c_str(), d.message.c_str(), d.yes.c_str(), d.no.c_str(), d.cancel.c_str());
                std::printf("    icon type %d, operand %d \"%s\", object #%d\n", d.icon_type, d.icon_operand,
                            d.icon_name.c_str(), d.icon_object);
                d.response = std::getenv("TS_DIALOG_ANSWER") ? std::atoi(std::getenv("TS_DIALOG_ANSWER")) : 0;
                if (!d.choices.empty()) {   // the phone book: the first name (TS_DIALOG_CHOICE=<n> another); where to go: `goto`'s lot if offered
                    const char *choice = std::getenv("TS_DIALOG_CHOICE");
                    d.number = d.choices[std::min<size_t>(choice ? size_t(std::max(0, std::atoi(choice))) : 0, d.choices.size() - 1)].first;
                    for (const auto &[number, label] : d.choices)
                        if (number == goto_house)
                            d.number = number;
                }
            }
        vm->dialogs.erase(std::remove_if(vm->dialogs.begin(), vm->dialogs.end(),
                                        [](const auto &d) { return !d.blocking; }),
                         vm->dialogs.end());
        if (vm->switch_to_house >= 0) {   // a trip (generic call 17): this lot waits, as in the game, until they're back
            const int to = vm->switch_to_house;
            vm->switch_to_house = -1;
            std::printf("[%d:%02d] travel: house %d -> %d (%s)\n", vm->clock.hours, vm->clock.minutes, house, to,
                        hood.lot_names.count(to) ? hood.lot_names[to].c_str() : "a house");
            if (hit)
                hit->stop_all();
            const ts::vm::Vm::Clock left_at = vm->clock;   // the lot reached starts at the time they left (as TS1)
            if (home_save.empty()) {   // for `quit_at`: home as saved when they left
                vm->store_people();
                ts::vm::save_state(*vm, home_save);
                home_house = house;
            }
            parked[house] = { std::move(lot), std::move(vm) };
            if (auto it = parked.find(to); it != parked.end()) {
                lot = std::move(it->second.first);
                vm = std::move(it->second.second);
                parked.erase(it);
                vm->refresh_people(true);
            } else {
                const std::string file = house_file(to);
                lot = std::make_unique<ts::Lot>();
                std::vector<uint8_t> lot_bytes;
                if (!ts::read_file(file, lot_bytes) || !ts::load_lot(lot_bytes.data(), lot_bytes.size(), *lot, err)) {
                    std::fprintf(stderr, "can't load %s: %s\n", file.c_str(), err.c_str());
                    return 1;
                }
                vm = std::make_unique<ts::vm::Vm>(content, *lot, &hood, to);
                vm->count_calls = count_calls;
                if (watch_from == 0 || i >= watch_from) {   // (`from` holds after a trip too)
                    vm->watch = watch;
                    vm->watch_entity = watch_id;
                }
                vm->auto_answer = !show_dialogs;
                vm->watch_lines = watch_lines;
                vm->load_lot();
                vm->clock = left_at;
            }
            house = to;
        }
        if (trace_every > 0 && (i + 1) % trace_every == 0) {
            std::printf("-- tick %d, %d:%02d\n", i + 1, vm->clock.hours, vm->clock.minutes);
            print_sims(*vm, true);
        }
    }
    auto ms = [](auto a, auto b) { return std::chrono::duration<double, std::milli>(b - a).count(); };

    int people = 0, running = 0;
    for (auto &e : vm->entities) {
        people += e->person;
        running += e->thread && !e->thread->stack.empty();
    }
    std::printf("%zu objects (%d people), %d threads still running; load %.1f ms, %d ticks %.1f ms (%.3f ms/tick)\n",
                vm->entities.size(), people, running, ms(t0, t1), ticks, run_ms, run_ms / std::max(1, ticks));
    std::printf("routing: %ld plans, %.1f ms (%.3f ms a plan)\n", vm->route_total_plans, vm->route_total_ms,
                vm->route_total_ms / double(std::max(1L, vm->route_total_plans)));
    if (overlaps)
        overlaps->print();
    if (std::getenv("TS_DIAG_MAP"))   // debug: the tiles a diagonal wall splits
        for (int y = 0; y < lot->size; y++)
            for (int x = 0; x < lot->size; x++) {
                const ts::WallTile &w = lot->wall(x, y, 0);
                if (w.segments & (ts::WallHorizontalDiag | ts::WallVerticalDiag))
                    std::printf("diag (%d, %d) %s floor %d tl_pattern %d tl_style %d rooms %d\n", x, y,
                                (w.segments & ts::WallHorizontalDiag) ? "H" : "V", int(lot->floor(x, y, 0)),
                                int(w.top_left_pattern), int(w.top_left_style), int(vm->room_at(1, x, y)));
            }
    if (const char *w = std::getenv("TS_ROOM_MAP")) {   // debug: "x0 x1 y0 y1": rooms, * water
        int x0, x1, y0, y1;
        if (std::sscanf(w, "%d %d %d %d", &x0, &x1, &y0, &y1) == 4)
            for (int y = y0; y <= y1; y++) {
                for (int x = x0; x <= x1; x++) {
                    const uint16_t r = vm->room_at(1, x, y);
                    const bool water = r < vm->rooms.size() && lot->floor(x, y, 0) >= 65534;
                    std::printf("%3d%c", int(r), lot->floor(x, y, 0) == ts::kFloorPool ? '*' : lot->floor(x, y, 0) == ts::kFloorWater ? '~' : ' ');
                    (void)water;
                }
                std::printf("\n");
            }
    }
    if (std::getenv("TS_RELS") && vm->hood)   // debug: the family's daily scores
        if (const ts::Family *fam = vm->hood->family_in_house(vm->house))
            for (uint32_t guid : fam->members)
                if (const ts::Neighbor *n = vm->hood->by_guid(guid))
                    for (const auto &[other, values] : n->relationships)
                        std::printf("rel %d -> %d: %d;", int(n->id), other, values.empty() ? 0 : int(values[0]));
    if (const ts::Family *fam = vm->family())
        std::printf("family money: $%d (day %d, %d:%02d)\n", fam->budget, vm->clock.day, vm->clock.hours, vm->clock.minutes);
    if (ts::vm::Entity *sel = vm->selected())
        std::printf("selected: #%d %s (%s)\n", int(sel->id), sel->info ? sel->info->label.c_str() : "?",
                    vm->on_lot(*sel) ? "on the lot" : "away");
    std::printf("lot kind: %s\n", vm->residential() ? "residential" : "community");   // (the survey's choice of a trip)
    if (show_dialogs)
        for (const auto &[guid, attrs] : vm->type_attributes()) {
            std::printf("type attributes %08X:", guid);
            for (int16_t v : attrs)
                std::printf(" %d", v);
            std::printf("\n");
        }
    {
        std::map<uint16_t, int> ids;
        for (auto &e : vm->entities)
            if (++ids[e->id] == 2)
                std::printf("two objects have id %d (%s)\n", e->id, name_of(*e).c_str());
    }

    if (!anim_names.empty())
        if (ts::vm::Entity *sim = vm->selected()) {   // and the Sim's walk table (global STR# 150), by index
            const std::vector<std::string> &moves = vm->moves(*sim);
            for (size_t k = 0; k < moves.size(); k++)
                std::printf("walk table %zu: %s\n", k, moves[k].c_str());
        }
    for (const std::string &name : anim_names)
        if (const ts::CharAnimation *an = vm->animation(name)) {
            std::printf("animation %s: %.0f ms, %.1f frames at 30 a second, %zu events, distance %.3f, moving %d\n", name.c_str(),
                        an->duration, an->duration / (1000.0 / 30), an->events.size(), an->distance, int(an->moving));
            for (const ts::AnimEvent &ev : an->events) {   // (each event: its time, its frame, what it says)
                std::printf("  event at %u ms (frame %.1f):", unsigned(ev.time_ms), ev.time_ms / (1000.0 / 30));
                for (const auto &[k, v] : ev.properties)
                    std::printf(" %s=%s", k.c_str(), v.c_str());
                std::printf("\n");
            }
        } else
            std::printf("animation %s: not found\n", name.c_str());

    if (reload) {
        std::printf("before saving:\n");
        print_sims(*vm, true);
        static const bool roof_test = std::getenv("TS_ROOF_TEST") != nullptr;   // debug: the roof tool's choice kept
        if (roof_test) {
            ts::vm::BuildItem flat, pattern;
            flat.kind = pattern.kind = ts::vm::BuildItem::Roof;
            pattern.category = 1;
            pattern.file = "SuperstarGoldRoof";
            std::printf("roof before: %.2f %s; set: %d %d\n", double(lot->hous.roof_pitch), lot->hous.roof_name.c_str(),
                        int(vm->set_roof(flat)), int(vm->set_roof(pattern)));
        }
        std::vector<uint8_t> saved;
        vm->store_people();   // (as the game's save: the neighbourhood as its Sims are now, their inventories too)
        ts::vm::save_state(*vm, saved);
        std::printf("saved: %zu bytes\n", saved.size());
        if (roof_test) {   // forgotten, to see the save bring it back
            lot->hous.roof_pitch = 0.66f;
            lot->hous.roof_name = "r1_";
        }
        ts::vm::Vm again(content, *lot, &hood, house);
        std::string load_err;
        auto a = clock::now();
        if (!ts::vm::load_state(again, saved.data(), saved.size(), load_err)) {
            std::printf("can't load: %s\n", load_err.c_str());
            return 1;
        }
        if (roof_test)
            std::printf("roof after loading: %.2f %s\n", double(lot->hous.roof_pitch), lot->hous.roof_name.c_str());
        std::printf("loaded %zu objects in %.1f ms\n", again.entities.size(), ms(a, clock::now()));
        {   // of each kind, how many before and after (a missing one may be its own code's doing)
            std::map<std::string, std::pair<int, int>> kinds;
            for (auto &e : vm->entities)
                if (!e->dead && e->info)
                    kinds[name_of(*e)].first++;
            for (auto &e : again.entities)
                if (!e->dead && e->info)
                    kinds[name_of(*e)].second++;
            for (const auto &[name, n] : kinds)
                if (n.first != n.second)
                    std::printf("  kind %s: %d before saving, %d after loading\n", name.c_str(), n.first, n.second);
        }
        for (auto &e : vm->entities)   // what didn't come back where it was
            if (!e->dead && e->info)
                if (ts::vm::Entity *b = again.entity(int16_t(e->id));
                    !b || b->level != e->level || b->x16 != e->x16 || b->y16 != e->y16)
                    std::printf("  moved by the save: #%d %s level %d -> %d, (%d, %d) -> (%d, %d)\n", e->id,
                                name_of(*e).c_str(), e->level, b ? b->level : -1, e->x16, e->y16, b ? b->x16 : -1,
                                b ? b->y16 : -1);
        for (int i = 0; i < 1800; i++) {
            again.tick();
            again.sounds.clear();
            if (i == 60) {
                std::printf("60 ticks after loading:\n");
                print_sims(again, true);
            }
        }
        std::printf("after a game hour more:\n");
        print_sims(again, false);
        for (auto &[what, n] : again.warnings)
            if (what.find("created") != 0)
                std::printf("  %6d  %s\n", n, what.c_str());
        if (const ts::Family *fam = again.family())
            std::printf("family money: $%d (day %d, %d:%02d)\n", fam->budget, again.clock.day, again.clock.hours,
                        again.clock.minutes);
        return 0;
    }

    if (!ads_of.empty())   // the curves the scores are read off (STR# 501 adults, 503 children)
        for (bool child : { false, true }) {
            std::printf("%s curves:\n", child ? "child" : "adult");
            for (const ts::vm::Vm::Curve &c : vm->interaction_curves(child)) {
                std::printf(" ");
                for (const auto &[x, y] : c.points)
                    std::printf(" (%g;%g)", x, y);
                std::printf("\n");
            }
        }
    if (const char *r = std::getenv("TS_ROOM_MAP")) {   // debug: "x y level": the room numbers 8 tiles round a tile
        int cx = 0, cy = 0, lv = 1;
        std::sscanf(r, "%d %d %d", &cx, &cy, &lv);
        std::printf("rooms round (%d, %d) level %d (rows y, columns x from %d):\n", cx, cy, lv, cx - 8);
        for (int y = cy - 8; y <= cy + 8; y++) {
            std::printf("  y %2d:", y);
            for (int x = cx - 8; x <= cx + 8; x++)
                std::printf(x == cx && y == cy ? " [%3u]" : " %4u", unsigned(vm->room_at(lv, x, y)));
            std::printf("\n");
        }
        for (auto &e : vm->entities)
            if (!e->dead && !e->person && e->in_world() && e->level == lv && std::abs(e->tile_x() - cx) <= 2 &&
                std::abs(e->tile_y() - cy) <= 2)
                std::printf("  #%d %s at (%d, %d)\n", int(e->id), name_of(*e).c_str(), e->tile_x(), e->tile_y());
    }
    if (const char *n = std::getenv("TS_BENCH_AUTONOMY")) {   // debug: how long choosing what to do takes
        const int rounds = std::max(1, std::atoi(n));
        size_t sims = 0, choices = 0;
        vm->profile = {};
        vm->profile.on = std::getenv("TS_BENCH_PROFILE") != nullptr;
        const uint64_t allocations_before = g_allocations.load();
        const auto t = clock::now();
        for (int r = 0; r < rounds; r++)
            for (auto &e : vm->entities)
                if (e->person && !e->dead && e->thread && vm->on_lot(*e)) {
                    choices += ts::vm::score_interactions(*vm, *e, false).size();
                    sims++;
                }
        const double ms = std::chrono::duration<double, std::milli>(clock::now() - t).count();
        std::printf("autonomy: %zu choices made in %.1f ms, %.3f ms each (%zu scored)\n", sims, ms, sims ? ms / double(sims) : 0.0,
                    choices);
        std::printf("autonomy: %.0f allocations a choice\n", sims ? double(g_allocations.load() - allocations_before) / double(sims) : 0.0);
        if (vm->profile.on)
            std::printf("  allowed %.1f ms, actions %.1f ms, %llu checks %.1f ms (%llu instructions)\n", vm->profile.score_allowed_ms,
                        vm->profile.score_action_ms, (unsigned long long)vm->profile.score_checks, vm->profile.score_check_ms,
                        (unsigned long long)vm->profile.check_instructions);
        if (vm->profile.on) {
            std::vector<std::pair<double, int>> ops;
            for (int op = 0; op < 256; op++)
                if (vm->profile.primitive_calls[op])
                    ops.push_back({ vm->profile.primitive_ms[op], op });
            std::sort(ops.rbegin(), ops.rend());
            for (size_t k = 0; k < ops.size() && k < 12; k++)
                std::printf("  primitive %3d: %7.1f ms, %llu calls\n", ops[k].second, ops[k].first,
                            (unsigned long long)vm->profile.primitive_calls[ops[k].second]);
        }
    }
    for (int id : ads_of)
        if (ts::vm::Entity *sim = vm->entity(int16_t(id))) {
            std::printf("autonomy for %s:\n", name_of(*sim).c_str());
            for (const ts::vm::AdScore &a : ts::vm::score_interactions(*vm, *sim, true))
                std::printf("  %10.6f %s %-28s on #%d %s;%s; flags %04x\n", a.score, a.passed ? "  " : "x ", a.action.name.c_str(),
                            a.obj->id, name_of(*a.obj).c_str(), a.ads.c_str(), unsigned(a.action.flags));
        }

    if (function_entry >= 0)
        for (auto &e : vm->entities)
            if (!e->dead && size_t(function_entry) < e->entry_points.size() && e->entry_points[size_t(function_entry)].action)
                std::printf("entry %d: #%d %s%s, check %u, lockout %d, slot 0 %s, values prep %d cook %d surface %d eat %d serve %d\n",
                            function_entry, e->id, name_of(*e).c_str(), e->in_world() ? "" : " (out of world)",
                            e->entry_points[size_t(function_entry)].condition, e->value(ts::vm::VarLockoutCount),
                            !e->slots.empty() && e->slots[0] ? name_of(*e->slots[0]).c_str() : "free",
                            e->value(ts::vm::VarPrepValue), e->value(ts::vm::VarCookValue), e->value(ts::vm::VarSurfaceValue),
                            e->value(ts::vm::VarEatingSurfaceValue), e->value(ts::vm::VarServingSurfaceValue));
    if (std::getenv("TS_RECORDS_END"))   // debug: every neighbour record as the run leaves it, its data as sums (to compare runs)
        for (const ts::Neighbor &n : hood.neighbors) {
            uint32_t data = 2166136261u, rels = 2166136261u;
            for (int16_t v : n.person_data)
                data = (data ^ uint16_t(v)) * 16777619u;
            for (const auto &[other, values] : n.relationships) {
                rels = (rels ^ uint32_t(other)) * 16777619u;
                for (int16_t v : values)
                    rels = (rels ^ uint16_t(v)) * 16777619u;
            }
            std::printf("record %d %08x \"%s\"%s: data %lu (%08x), relationships %lu (%08x), tokens %lu\n", int(n.id), unsigned(n.guid),
                        n.name.c_str(), n.kind_added ? " (added for its kind)" : "", (unsigned long)n.person_data.size(), unsigned(data),
                        (unsigned long)n.relationships.size(), unsigned(rels), (unsigned long)n.tokens.size());
        }
    if (std::getenv("TS_PEOPLE"))   // debug: every person, awake or asleep, hidden or not (the burglar's "people around?")
        for (auto &e : vm->entities)
            if (!e->dead && e->person && e->info)
                std::printf("  person #%-4d %-40s sleep %d hidden %d %s\n", e->id, name_of(*e).c_str(), e->motives[11],
                            e->value(ts::vm::VarHidden), e->in_world() ? "on the lot" : "off the lot");
    if (const char *col = std::getenv("TS_FLOORCOL")) {   // debug: the ground floor down column x, and along row x
        const int x = std::atoi(col);
        for (int across = 0; across < 2; across++) {
            std::printf("floors %s %d:", across ? "row" : "column", x);
            for (int k = 0; k < ts::kLotArraySize; k++)
                std::printf(" %d", across ? lot->floor(k, x, 0) : lot->floor(x, k, 0));
            std::printf("\n");
        }
    }
    if (std::getenv("TS_OFFLOT"))   // debug: what isn't on the lot (controllers, Sims away)
        for (auto &e : vm->entities)
            if (!e->dead && e->info && !e->in_world())
                std::printf("  off the lot #%-4d %s%s\n", e->id, name_of(*e).c_str(), e->person ? " (person)" : "");
    if (std::getenv("TS_LAMPS")) {   // debug: the lights' on/off (attribute 0) and who's in their rooms
        for (auto &e : vm->entities) {
            if (!e->in_world() || !e->info)
                continue;
            const std::string n = name_of(*e);
            if (e->person)
                std::printf("  person #%-4d %-24s room %d sleep %d room motive %d person65 %d person68 %d\n", e->id,
                            n.c_str(), e->value(ts::vm::VarRoom), e->motives[11], e->motives[13],
                            e->person_data.size() > 68 ? e->person_data[65] : 0,
                            e->person_data.size() > 68 ? e->person_data[68] : 0);
            else if (n.find("amp") != std::string::npos || n.find("ight") != std::string::npos) {
                std::printf("  light #%-4d %-40s tt %d%s room %d light %d graphic %d attrs", e->id, n.c_str(), e->tree_table_id, e->tree_table ? "" : " (none)", e->value(ts::vm::VarRoom),
                            e->value(ts::vm::VarLightingContribution), e->value(ts::vm::VarGraphic));
                for (int16_t a : e->attributes)
                    std::printf(" %d", a);
                std::printf("\n");
            }
        }
    }
    if (std::getenv("TS_STREETS") && vm->hood)   // debug: each house's street (StreetNames.iff)
        for (const auto &[house, street] : vm->hood->lot_streets)
            std::printf("street: house %d: %s\n", house, street.c_str());
    if (const char *show = std::getenv("TS_SHOW_ATTRS"))   // debug: objects' attributes at the end, by id (a comma list)
        for (const char *p = show; *p;) {
            if (ts::vm::Entity *e = vm->entity(int16_t(std::atoi(p)))) {
                std::printf("#%d %s dead %d at (%d, %d) level %d dir %d, wall flags %d, flags %d, graphic %d, dynamic sprites %llx:", int(e->id), name_of(*e).c_str(), int(e->dead),
                            int(e->x16), int(e->y16), int(e->level), int(e->direction), int(e->value(ts::vm::VarWallPlacementFlags)),
                            int(e->value(ts::vm::VarFlags)), int(e->value(0)), (unsigned long long)e->dynamic_sprites);
                for (size_t k = 0; k < e->attributes.size(); k++)
                    std::printf(" %zu=%d", k, e->attributes[k]);
                std::printf("; entries");
                for (size_t k = 0; k < e->entry_points.size(); k++)
                    if (e->entry_points[k].action)
                        std::printf(" %zu:%d", k, int(e->entry_points[k].action));
                if (e->person)
                    std::printf("; person 8 %d", int(e->person_data[8]));
                std::printf("\n");
            }
            while (*p && *p != ',')
                p++;
            if (*p == ',')
                p++;
        }
    if (const char *stopped = std::getenv("TS_STOPPED_TEST")) {   // debug: buy/build mode's step, N times
        std::vector<std::string> running;
        for (auto &e : vm->entities)
            if (!e->dead && e->thread && e->data[60] != 0)
                running.push_back(name_of(*e) + " #" + std::to_string(e->id));
        std::printf("buy mode: %zu objects run:", running.size());
        for (const std::string &s : running)
            std::printf(" %s;", s.c_str());
        const auto clock_was = vm->clock.minutes;
        const uint32_t ticks_was = vm->ticks;
        for (int i = 0; i < std::atoi(stopped); i++)
            vm->tick_stopped(1);
        std::printf("\nbuy mode: %d steps, clock %d -> %d, ticks %u -> %u\n", std::atoi(stopped), clock_was, vm->clock.minutes,
                    ticks_was, vm->ticks);
    }
    if (const char *out = std::getenv("TS_SAVE_OUT")) {   // debug: the lot's and the neighbourhood's saves at the end, as the viewer's
        vm->store_people();
        std::vector<uint8_t> lot_bytes, hood_bytes;
        if (ts::vm::save_state(*vm, lot_bytes) && ts::vm::save_hood(hood, hood_bytes)) {
            char name[64];
            std::snprintf(name, sizeof name, "/UserData_House%02d.sav", vm->house);
            for (const auto &[path, bytes] : { std::make_pair(std::string(out) + name, &lot_bytes),
                                               std::make_pair(std::string(out) + "/UserData_hood.sav", &hood_bytes) })
                if (FILE *fp = std::fopen(path.c_str(), "wb")) {
                    std::fwrite(bytes->data(), 1, bytes->size(), fp);
                    std::fclose(fp);
                }
            std::printf("saved to %s\n", out);
        }
    }
    if (std::getenv("TS_IDS")) {   // debug: how far the object ids have gone, and how many are alive
        size_t alive = 0;
        for (auto &e : vm->entities)
            alive += !e->dead;
        std::printf("ids: highest handed out %zu, %zu objects alive\n", vm->id_limit() - 1, alive);
    }
    if (std::getenv("TS_DECAY_ALL"))   // debug: the decay tables of people, dogs and cats (TS_DECAY prints them)
        for (char kind : { char(0), 'd', 'c' })
            vm->decay_tuning(kind);
    if (const char *fame = std::getenv("TS_FAME_TEST"))   // debug: generic calls 34/36 on a person: "id points level skill..."
        if (ts::vm::Entity *p = vm->entity(int16_t(std::atoi(fame)))) {
            int id = 0, points = 0, level = 0, skills[6] = {};
            std::sscanf(fame, "%d %d %d %d %d %d %d %d %d", &id, &points, &level, &skills[0], &skills[1], &skills[2],
                        &skills[3], &skills[4], &skills[5]);
            p->person_data[80] = int16_t(points);
            p->person_data[81] = int16_t(level);
            for (int k = 0; k < 6; k++)
                p->person_data[size_t(ts::vm::kFameSkills[k])] = int16_t(skills[k]);
            const auto need = ts::vm::fame_skills_needed(vm->content, p->person_data);
            std::printf("fame test: level %d, points %d, star power %d, needs %d %d %d %d %d %d\n", level, points,
                        ts::vm::friends_star_power(*vm, p->person_data[31]), need[0], need[1], need[2], need[3], need[4], need[5]);
            const bool up = ts::vm::fame_promote(*vm, *p);
            const bool down = !up && ts::vm::fame_demote(*vm, *p);
            std::printf("fame test: promote %d, demote %d: level %d, best %d\n", int(up), int(down), int(p->person_data[81]),
                        int(p->person_data[82]));
        }
    if (std::getenv("TS_HIDDEN_SCAN"))   // debug: objects hidden yet on the lot (food nobody can see, the 2026-11-03 flies)
        for (auto &e : vm->entities) {
            const ts::vm::Entity *top = e.get();   // (inside something out of the world: not on the lot)
            while (top->container)
                top = top->container;
            if (!e->dead && !e->person && e->info && e->in_world() && top->in_world() && !top->dead &&
                e->value(ts::vm::VarHidden) != 0)
                std::printf("hidden: #%d %s at (%d, %d) level %d, in #%d slot %d, holding %s, dirty %d\n", e->id,
                            name_of(*e).c_str(), e->tile_x(), e->tile_y(), e->level, e->container ? int(e->container->id) : 0,
                            int(e->container_slot), !e->slots.empty() && e->slots[0] ? name_of(*e->slots[0]).c_str() : "-",
                            int(e->value(ts::vm::VarDirtyLevel)));
            else if (!e->dead && !e->person && e->info && !e->in_world() && !e->container && e->thread &&
                     !e->thread->stack.empty())   // off the lot, held by nothing, its code running (the 2026-11-05 flies)
                std::printf("loose: #%d %s, holding %s, dirty %d, running %s\n", e->id, name_of(*e).c_str(),
                            !e->slots.empty() && e->slots[0] ? name_of(*e->slots[0]).c_str() : "-",
                            int(e->value(ts::vm::VarDirtyLevel)), e->thread->stack.back().routine ? e->thread->stack.back().routine->name.c_str() : "?");
        }
    if (const char *ids = std::getenv("TS_ENTITY")) {   // debug: "71,78": each one's place, holder and slots
        for (const char *p = ids; *p;) {
            const int id = std::atoi(p);
            if (const ts::vm::Entity *e = vm->entity(int16_t(id))) {
                std::printf("entity #%d %s guid %08x: %s at (%d, %d) level %d, in #%d slot %d, data container %d slot %d, hidden %d, dirty %d, graphic %d, value %d, flags2 %04x, movement %04x, %s;",
                            int(e->id), name_of(*e).c_str(), e->info ? unsigned(e->info->guid) : 0u,
                            e->in_world() ? "in the world" : "out of the world", e->tile_x(), e->tile_y(), int(e->level),
                            e->container ? int(e->container->id) : 0, int(e->container_slot), int(e->value(ts::vm::VarContainerId)),
                            int(e->value(ts::vm::VarSlotNumber)), int(e->value(ts::vm::VarHidden)), int(e->value(ts::vm::VarDirtyLevel)), int(e->value(ts::vm::VarGraphic)), int(e->value(ts::vm::VarCurrentValue)), unsigned(uint16_t(e->value(ts::vm::VarFlagField2))), unsigned(uint16_t(e->value(ts::vm::VarMovementFlags))),
                            e->dead ? "dead" : "alive");
                for (size_t k = 0; k < e->slots.size(); k++)
                    if (e->slots[k])
                        std::printf(" slot %zu: #%d %s;", k, int(e->slots[k]->id), name_of(*e->slots[k]).c_str());
                if (e->thread && !e->thread->stack.empty()) {
                    std::printf(" stack:");
                    for (const auto &fr : e->thread->stack)
                        std::printf(" > %s", fr.routine ? fr.routine->name.c_str() : "?");
                }
                std::printf("\n");
            }
            while (*p && *p != ',')
                p++;
            if (*p == ',')
                p++;
        }
    }
    if (const char *want = std::getenv("TS_ATTRS"))   // debug: TS_ATTRS=<GUID hex>: each such object's first eight attributes at the end
        for (auto &e : vm->entities)
            if (!e->dead && e->info && e->info->guid == uint32_t(std::strtoul(want, nullptr, 16))) {
                std::printf("attrs #%d %s:", e->id, name_of(*e).c_str());
                for (size_t i = 0; i < 8 && i < e->attributes.size(); i++)
                    std::printf(" %d", int(e->attributes[i]));
                std::printf("\n");
            }
    if (export_family && vm->hood) {   // the lot as the PC game's family file (vm/fam_export.h)
        std::vector<uint8_t> base, fam;
        std::string err;
        ts::vm::FamExportReport rep;
        if (!ts::read_file(argv[2], base))
            std::printf("export: the lot's file %s can't be read\n", argv[2]);
        else if (!ts::vm::write_family_file(*vm, *vm->hood, base, int16_t(export_family), fam, err, &rep))
            std::printf("export: not written: %s\n", err.c_str());
        else {
            FILE *f = std::fopen(export_to.c_str(), "wb");
            if (f) {
                std::fwrite(fam.data(), 1, fam.size(), f);
                std::fclose(f);
            }
            std::printf("export: %s, %zu bytes: %d objects, %d people (%d on the lot file's records), %d of the family\n", export_to.c_str(), fam.size(),
                        rep.objects, rep.people, rep.from_base, rep.sims);
            for (const std::string &n : rep.notes)
                std::printf("export: %s\n", n.c_str());
        }
    }
    if (list_objects) {   // the Budget window's books (today, then the days before)
        std::printf("books today:");
        for (int k = 0; k < 8; k++)
            std::printf(" %d", int(vm->book_today[k]));
        std::printf("  days before:");
        for (int d = 0; d < 5; d++)
            for (int k = 0; k < 8; k++)
                if (vm->book_days[d][k])
                    std::printf(" [%d].%d=%d", d, k, int(vm->book_days[d][k]));
        std::printf("\n");
    }
    if (list_objects)   // what there is to use, with ids
        for (auto &e : vm->entities)
            if ((e->tree_table || std::getenv("TS_ALL_OBJECTS")) && e->in_world() && e->info)   // (TS_ALL_OBJECTS: those with no menu too)
                std::printf("  #%-4d %-40s (%d, %d) level %d, %zu interactions, room %d impact %d rating %d light %d attrs %zu dirt %d\n",
                            e->id, name_of(*e).c_str(), e->tile_x(), e->tile_y(), e->level,
                            e->tree_table ? e->tree_table->interactions.size() : size_t(0), e->value(ts::vm::VarRoom),
                            e->value(ts::vm::VarRoomImpact), int16_t(e->info->objd.get(ts::Objd::RatingRoom)),
                            e->value(ts::vm::VarLightingContribution), e->attributes.size(), int(e->value(ts::vm::VarDirtyLevel)));
    if (list_objects && std::getenv("TS_OBJECT_DATA"))   // debug: TS_OBJECT_DATA=<n>: every object's data n, counted by value
        for (int n = std::atoi(std::getenv("TS_OBJECT_DATA")); n >= 0;) {
            std::map<int, int> by_value;
            for (auto &e : vm->entities)
                if (!e->dead && !e->person && e->info)
                    by_value[e->value(n)]++;
            std::printf("object data %d over the lot's objects:", n);
            for (const auto &[value, count] : by_value)
                std::printf(" %d: %d;", value, count);
            std::printf("%s", "");
            std::puts("");
            break;
        }

    for (int id : slots_of)
        if (ts::vm::Entity *e = vm->entity(int16_t(id))) {
            std::printf("#%d %s (GUID %08X) at (%d, %d)%s level %d facing %d, held by #%d slot %d, SLOT %d, in %s, tree table %d:\n", id,
                        name_of(*e).c_str(), e->info->guid, e->tile_x(), e->tile_y(), e->in_world() ? "" : " (not in the world)", e->level,
                        e->direction, e->container ? e->container->id : 0, e->container_slot, e->info->objd.get(ts::Objd::SlotID),
                        e->info->where.c_str(), e->tree_table_id);
            std::printf("  semi-global \"%s\" (%s)\n", e->info->semi_global.c_str(), e->code.semi ? "loaded" : "not loaded");
            if (e->tree_table)
                for (const ts::TtabInteraction &ia : e->tree_table->interactions) {
                    ts::vm::QueuedAction a;
                    e->action(*vm, int(ia.tta_index), int16_t(e->id), a);
                    std::printf("  interaction %u \"%s\": action %u, check %u, flags %x, atten %u/%.3f, auto %u, ads", ia.tta_index,
                                a.name.c_str(), ia.action, ia.test, ia.flags, ia.attenuation_code, ia.attenuation_value, unsigned(ia.autonomy_threshold));
                    for (size_t m = 0; m < ia.motives.size(); m++)
                        if (ia.motives[m].min || ia.motives[m].max)
                            std::printf(" m%zu:%d+%d/p%u", m, ia.motives[m].min, ia.motives[m].max, ia.motives[m].personality);
                    std::printf("\n");
                }
            std::printf("  master %u, sub index %04x, lead object %u, flags %04x, flags 2 %04x, animation table %u\n",
                        e->info->objd.get(ts::Objd::MasterID), e->info->objd.get(ts::Objd::SubIndex),
                        e->info->objd.get(ts::Objd::MyLeadObject), unsigned(uint16_t(e->data[ts::vm::VarFlags])),
                        unsigned(uint16_t(e->data[40])), e->info->objd.get(ts::Objd::AnimationTableID));
            std::printf("  graphic %d, hidden %d, z %d, in world %d\n", int(e->data[0]), int(e->value(ts::vm::VarHidden)),
                        int(e->data[3]), int(e->in_world()));
            // What the exe's placement test reads: allowed heights (4), indoors or
            // outdoors only (30), placement (42), movement (43) and exclusive placement (63) flags.
            std::printf("  placing: heights %04x, in/outdoors %d, placement %04x, movement %04x, exclusive %04x, at %d.%02d %d.%02d (sixteenths %d %d)\n",
                        unsigned(uint16_t(e->data[4])), int(e->data[30]), unsigned(uint16_t(e->data[42])),
                        unsigned(uint16_t(e->data[43])), unsigned(uint16_t(e->data[63])), e->x16 / 16, (e->x16 % 16) * 100 / 16,
                        e->y16 / 16, (e->y16 % 16) * 100 / 16, int(e->x16), int(e->y16));
            {   // what walkers keep out of: its footprint (the tile width, less the mask's insets), and whether it is solid to them
                const ts::vm::Footprint fp = ts::vm::footprint(*e, e->x16, e->y16, e->direction);
                std::printf("  footprint: tile width %d, mask %04x: %d,%d to %d,%d (sixteenths); %s to walkers\n",
                            int(int16_t(e->info->objd.get(ts::Objd::TileWidth))), unsigned(e->info->objd.get(ts::Objd::FootprintMask)),
                            fp.x0, fp.y0, fp.x1, fp.y1, ts::vm::blocks_walking(*e) ? "solid" : "not solid");
            }
            std::printf("  entry points (action/check):");
            for (size_t k = 0; k < e->entry_points.size(); k++)
                if (e->entry_points[k].action || e->entry_points[k].condition)
                    std::printf(" %zu:%u/%u", k, e->entry_points[k].action, e->entry_points[k].condition);
            std::printf("\n  attributes:");
            for (size_t k = 0; k < e->attributes.size() && k < 12; k++)
                std::printf(" %d", e->attributes[k]);
            std::printf("\n  group:");
            for (const ts::vm::Entity *part : e->group)
                std::printf(" #%d", part->id);
            std::printf("\n");
            for (const ts::SlotItem &s : e->slot_items(*vm))
                std::printf("  type %d  xyz (%.1f, %.1f, %.1f)  flags %x  snap %d  proximity %d-%d opt %d  facing %d  height %d"
                            "  standing %d sitting %d ground %d\n",
                            s.type, s.x, s.y, s.z, unsigned(s.flags), s.snap_target, s.min_proximity, s.max_proximity,
                            s.optimal_proximity, s.facing, s.height, s.standing, s.sitting, s.ground);
        }
    if (grid_level && std::getenv("SHOW_WALLS"))   // the raw wall tiles: segments/patterns per tile
        for (int y = grid_box[1]; y <= grid_box[3]; y++)
            for (int x = grid_box[0]; x <= grid_box[2]; x++) {
                const ts::WallTile &w = lot->wall(x, y, grid_level - 1);
                if (w.segments)
                    std::printf("  wall (%d, %d): seg %02x tl %d/%d tr %d/%d bl %d br %d floor %d\n", x, y, w.segments,
                                w.top_left_style, w.top_left_pattern, w.top_right_style, w.top_right_pattern,
                                w.bottom_left_pattern, w.bottom_right_pattern, lot->floor(x, y, grid_level - 1));
            }
    ts::vm::Entity *grid_sim = vm->selected();
    for (auto &e : vm->entities)   // (a lot with no family: anyone on it)
        if (!grid_sim && e->person && e->in_world())
            grid_sim = e.get();
    if (grid_level)
        if (ts::vm::Entity *sim = grid_sim)
            std::printf("level %d as the router sees it:\n%s", grid_level,
                        ts::vm::route_map(*vm, *sim, grid_level, grid_box[0], grid_box[1], grid_box[2], grid_box[3]).c_str());
    if (grid_level) {   // and the rooms (their numbers mod 100), the same box
        std::printf("rooms:\n");
        for (int y = grid_box[1]; y <= grid_box[3]; y++) {
            std::printf("%3d ", y);
            for (int x = grid_box[0]; x <= grid_box[2]; x++)
                std::printf("%3d", int(vm->room_at(grid_level, x, y)) % 100);
            std::printf("\n");
        }
    }

    print_sims(*vm, false);
    std::printf("\n");

    if (vm->count_calls) {
        std::vector<std::pair<int, std::string>> c;
        for (auto &[name, n] : vm->calls)
            c.push_back({ n, name });
        std::sort(c.begin(), c.end(), [](auto &a, auto &b) { return a.first > b.first; });
        std::printf("routines entered:\n");
        for (size_t i = 0; i < c.size() && i < 80; i++)
            std::printf("  %7d  %s\n", c[i].first, c[i].second.c_str());
    }

    if (vm->profile.on) {   // TS_PROFILE=1: the primitives by their time, with each call's cost
        std::vector<std::pair<double, int>> ops;
        for (int op = 0; op < 256; op++)
            if (vm->profile.primitive_calls[op])
                ops.push_back({ vm->profile.primitive_ms[op], op });
        std::sort(ops.rbegin(), ops.rend());
        std::printf("primitives by time (%llu instructions):\n", (unsigned long long)vm->profile.instructions);
        for (size_t k = 0; k < ops.size() && k < 16; k++)
            std::printf("  op %3d: %8.1f ms, %9llu calls, %6.2f us each\n", ops[k].second, ops[k].first,
                        (unsigned long long)vm->profile.primitive_calls[ops[k].second],
                        1000.0 * ops[k].first / double(vm->profile.primitive_calls[ops[k].second]));
    }
    if (check_sounds) {
        ts::SoundLibrary library(content);
        int resolved = 0, decoded = 0;
        std::printf("%zu sound events in the tables; %zu kinds asked for:\n", library.events(), sound_events.size());
        for (const auto &[name, n] : sound_events) {
            std::string file;
            bool loop = false;
            const bool found = library.resolve(name, 0, file, loop);
            const auto pcm = found ? library.sample(file) : nullptr;
            resolved += found;
            decoded += pcm != nullptr;
            std::printf("  %5d  %-32s %s%s%s\n", n, name.c_str(), found ? file.c_str() : "(no sample)",
                        loop ? " (loops)" : "", found && !pcm ? " (can't decode)" : "");
        }
        std::printf("%d resolved, %d decoded\n", resolved, decoded);
        if (hit) {
            int handled = 0;
            std::printf("HIT (%zu events):\n", hit->events());
            for (const auto &[name, n] : sound_events) {
                int type = 0;
                const bool known = hit->knows(name, &type);
                auto it = hit_log->played.find(name);
                std::string files;
                if (it != hit_log->played.end())
                    for (const auto &[file, k] : it->second)
                        files += " " + file + (k > 1 ? "x" + std::to_string(k) : "");
                handled += !files.empty();
                std::printf("  %5d  %-32s %s%s\n", n, name.c_str(), known ? ("type " + std::to_string(type)).c_str() : "unknown",
                            files.empty() ? " (nothing played)" : files.c_str());
            }
            std::printf("%d of %zu kinds played something\n", handled, sound_events.size());
            const auto live = hit->live();
            std::printf("%zu still sounding at the end:", live.size());
            for (const auto &name : live)
                std::printf(" %s", name.c_str());
            std::printf("\n");
        }
    }

    std::vector<std::pair<int, std::string>> w;
    for (auto &[what, n] : vm->warnings)
        w.push_back({ n, what });
    std::sort(w.begin(), w.end(), [](auto &a, auto &b) { return a.first > b.first; });
    std::printf("%zu kinds of problem:\n", w.size());
    for (size_t i = 0; i < w.size() && i < 60; i++)
        std::printf("  %6d  %s\n", w[i].first, w[i].second.c_str());
    return 0;
}
