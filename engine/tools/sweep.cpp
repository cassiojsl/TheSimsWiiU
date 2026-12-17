// Every buy-mode object's interactions, tried: for each catalogue object (or a range of
// them), a fresh game on a lot, the object bought and placed in the yard (or wherever it
// fits), then each entry of its pie menu for the family's selected Sim queued in turn and
// the game run until it ends. A line per interaction: whether it ended true, false (where,
// and why a walk failed), with an error, was dropped by its own check, or was still running
// (the long ones: sleeping, watching); with the game's warnings that came up meanwhile.
//
// usage: sweep <game dir> <House##.iff> <cache file> [first] [count] [name filter]
//
// The family's free will is off, so the others leave the Sim be (visitors still come).

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "files/install.h"
#include "files/content.h"
#include "vm/vm.h"
#include "world/lot.h"
#include "world/neighborhood.h"

namespace {

std::string name_of(const ts::vm::Entity &e)
{
    if (!e.info)
        return "?";
    return e.info->name.empty() ? e.info->label : e.info->name;
}

bool in_group(const ts::vm::Entity &obj, int16_t id)
{
    if (obj.id == id)
        return true;
    for (const ts::vm::Entity *part : obj.group)
        if (part->id == id)
            return true;
    return false;
}

} // namespace

int main(int argc, char **argv)
{
    if (argc < 4) {
        std::fprintf(stderr, "usage: %s <game dir> <House##.iff> <cache file> [first] [count] [name filter]\n", argv[0]);
        return 2;
    }
    const size_t first = argc > 4 ? size_t(std::atoi(argv[4])) : 0;
    const size_t count = argc > 5 ? size_t(std::atoi(argv[5])) : 100000;
    const std::string filter = argc > 6 ? argv[6] : "";
    std::string err;
    ts::Content content;
    if (!content.open(argv[1], argv[3], err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    std::vector<uint8_t> lot_bytes;
    if (!ts::read_file(argv[2], lot_bytes)) {
        std::fprintf(stderr, "can't read %s\n", argv[2]);
        return 1;
    }
    std::string user_data = argv[2];
    for (int up = 0; up < 2; up++) {
        const size_t slash = user_data.find_last_of("/\\");
        user_data = slash == std::string::npos ? std::string(".") : user_data.substr(0, slash);
    }
    int house = 0;
    {
        const std::string name = argv[2];
        const size_t at = name.find_last_of("0123456789");
        size_t from = at;
        while (from != std::string::npos && from > 0 && std::isdigit(uint8_t(name[from - 1])))
            from--;
        if (at != std::string::npos)
            house = std::atoi(name.substr(from, at - from + 1).c_str());
    }
    const std::vector<ts::vm::CatalogItem> catalog = ts::vm::build_catalog(content);
    std::printf("sweep: %zu objects in the catalogue; from %zu, %zu of them%s%s\n", catalog.size(), first, count,
                filter.empty() ? "" : ", named like ", filter.c_str());
    using Clock = std::chrono::steady_clock;
    int tried = 0, unplaced = 0, interactions = 0, bad = 0;
    for (size_t index = first; index < catalog.size() && index < first + count; index++) {
        const ts::vm::CatalogItem &item = catalog[index];
        if (!filter.empty() && item.name.find(filter) == std::string::npos)
            continue;
        const auto t0 = Clock::now();
        // A fresh game each object: what one did doesn't carry into the next.
        auto lot = std::make_unique<ts::Lot>();
        if (!ts::load_lot(lot_bytes.data(), lot_bytes.size(), *lot, err)) {
            std::fprintf(stderr, "can't load the lot: %s\n", err.c_str());
            return 1;
        }
        ts::Neighborhood hood;
        ts::load_neighborhood(content, user_data, hood, err);
        auto vm = std::make_unique<ts::vm::Vm>(content, *lot, &hood, house);
        vm->auto_answer = true;
        vm->free_will = false;
        vm->load_lot();
        for (int t = 0; t < 30; t++)
            vm->tick();
        tried++;
        std::string why;
        if (!vm->hold_new(item, why)) {
            std::printf("OBJECT %zu %08x %s: can't hold: %s\n", index, item.info->guid, item.name.c_str(), why.c_str());
            unplaced++;
            continue;
        }
        // Where it fits: out from the open yard east of the house, ring by ring, any facing; first
        // with nothing at all within two tiles (so a failed walk is the game's, not a cramped
        // spot), then anywhere. Something that only goes on a surface gets an end table there first.
        auto open_around = [&](int x, int y, int reach = 2) {
            for (const auto &e : vm->entities)
                if (!e->dead && e->in_world() && e->level == 1 && std::abs(e->tile_x() - x) <= reach &&
                    std::abs(e->tile_y() - y) <= reach)
                    return false;
            return reach < 2 || vm->room_at(1, x, y) == vm->room_at(1, 40, 40);   // (the roomiest: outdoors)
        };
        bool placed = false;
        int px = 0, py = 0, pdir = 0;
        const int cx = 40, cy = 40;
        auto try_place = [&](int roomy) {   // 2: open yard, 1: nothing within a tile, 0: anywhere
            for (int r = 0; r < 30 && !placed; r++)
                for (int dy = -r; dy <= r && !placed; dy++)
                    for (int dx = -r; dx <= r && !placed; dx++) {
                        if (std::max(std::abs(dx), std::abs(dy)) != r || (roomy && !open_around(cx + dx, cy + dy, roomy)))
                            continue;
                        for (int dir = 0; dir < 8 && !placed; dir += 2)
                            if (vm->placement_problem(cx + dx, cy + dy, 1, dir).empty()) {
                                px = cx + dx, py = cy + dy, pdir = dir;
                                placed = vm->place_held(px, py, 1, dir, why);
                            }
                    }
        };
        try_place(2);
        if (!placed)
            try_place(1);
        if (!placed) {   // a surface first: an end table in the open, then onto it
            vm->drop_held();
            static const ts::vm::CatalogItem *table = [&]() -> const ts::vm::CatalogItem * {
                for (const auto &c : catalog)
                    if (c.name.find("End Table") != std::string::npos)
                        return &c;
                return nullptr;
            }();
            std::string twhy;
            if (table && vm->hold_new(*table, twhy)) {
                bool tplaced = false;
                for (int r = 0; r < 20 && !tplaced; r++)
                    for (int dy = -r; dy <= r && !tplaced; dy++)
                        for (int dx = -r; dx <= r && !tplaced; dx++)
                            if (std::max(std::abs(dx), std::abs(dy)) == r && open_around(cx + dx, cy + dy) &&
                                vm->placement_problem(cx + dx, cy + dy, 1, 0).empty())
                                tplaced = vm->place_held(cx + dx, cy + dy, 1, 0, twhy);
                if (!tplaced)
                    vm->drop_held();
            }
            if (vm->hold_new(item, why))
                try_place(0);
        }
        if (!placed) {
            vm->drop_held();
            std::printf("OBJECT %zu %08x %s: nowhere to place it on the ground floor\n", index, item.info->guid,
                        item.name.c_str());
            unplaced++;
            continue;
        }
        ts::vm::Entity *obj = vm->menu_owner(vm->entities.back().get());
        ts::vm::Entity *sim = vm->selected();
        if (!obj || !sim) {
            std::printf("OBJECT %zu %08x %s: no object or Sim after placing\n", index, item.info->guid, item.name.c_str());
            continue;
        }
        for (int t = 0; t < 10; t++)
            vm->tick();
        std::vector<ts::vm::Vm::MenuEntry> menu = vm->pie_menu(*sim, *obj);
        std::printf("OBJECT %zu %08x %s: placed at (%d, %d) facing %d as #%d; %zu menu entries\n", index, item.info->guid,
                    item.name.c_str(), px, py, pdir, int(obj->id), menu.size());
        std::vector<ts::vm::Vm::InteractionEnd> ends;
        vm->interaction_ends = &ends;
        for (const ts::vm::Vm::MenuEntry &entry : menu) {
            interactions++;
            // Fresh from the menu as it is now (what came before may have changed it).
            bool offered = false;
            for (const auto &now : vm->pie_menu(*sim, *obj))
                offered = offered || (now.number == entry.number && now.param == entry.param);
            if (!offered) {
                std::printf("  -        %s: no longer offered\n", entry.name.c_str());
                continue;
            }
            const std::map<std::string, int> warned = vm->warnings;
            ends.clear();
            sim->person_data[62] = 0;
            // What it should do for the Sim's needs (its tree table's ads), and the needs set low
            // first (-30, short of the -99 emergencies) so that what it gives shows.
            static const int kNeeds[] = { 5, 6, 7, 8, 9, 14, 15 };   // energy comfort hunger hygiene bladder social fun
            std::map<int, int> ads;
            if (obj->tree_table)
                for (const ts::TtabInteraction &ia : obj->tree_table->interactions)
                    if (int(ia.tta_index) == entry.number)
                        for (size_t m = 0; m < ia.motives.size(); m++)
                            if (ia.motives[m].min + ia.motives[m].max > 0)
                                ads[int(m)] = ia.motives[m].min + ia.motives[m].max;
            for (int m : kNeeds)
                sim->motives[size_t(m)] = -30;
            std::array<int16_t, 16> before = sim->motives;
            if (!vm->queue_interaction(*sim, *obj, entry.number, entry.param)) {
                std::printf("  FAIL     %s: couldn't queue\n", entry.name.c_str());
                bad++;
                continue;
            }
            const ts::vm::Vm::InteractionEnd *done = nullptr;
            int t = 0;
            for (; t < 3000 && !done; t++) {
                vm->tick();
                for (const auto &e : ends)
                    if (e.sim == sim->id && e.interaction == entry.number && in_group(*obj, e.callee)) {
                        done = &e;
                        break;
                    }
            }
            std::string what;
            bool problem = false;
            if (!done) {
                what = "running after " + std::to_string(t) + " ticks";
                // Ended by cancelling it, as the player would.
                for (const auto &q : sim->thread->queue)
                    if (q.interaction == entry.number && in_group(*obj, q.callee)) {
                        sim->thread->cancel(q.uid);
                        break;
                    }
                for (int k = 0; k < 900 && !sim->thread->queue.empty(); k++)
                    vm->tick();
            } else if (done->result == 1) {
                what = "ended true after " + std::to_string(t) + " ticks";
            } else {
                problem = true;
                what = std::string(done->result == 0 ? "ended FALSE" : done->result == -1 ? "ended in an ERROR" : "DROPPED") +
                       " in " + done->routine + (done->result >= -1 ? " at " + std::to_string(done->ip) : "") + " after " +
                       std::to_string(t) + " ticks";
                if (sim->person_data[62] != 0)
                    what += ", a walk failed (why " + std::to_string(sim->person_data[62]) + ")";
            }
            // Each advertised need: did it rise?
            std::string effects;
            bool none = !ads.empty();
            for (const auto &[m, ad] : ads) {
                if (std::find(std::begin(kNeeds), std::end(kNeeds), m) == std::end(kNeeds))
                    continue;   // (mood, room: worked out, not given)
                const int d = sim->motives[size_t(m)] - before[size_t(m)];
                effects += " m" + std::to_string(m) + (d >= 0 ? " +" : " ") + std::to_string(d) + "/" + std::to_string(ad);
                if (d > 0)
                    none = false;
            }
            if (!effects.empty())
                what += ";" + effects + (none ? "  NO EFFECT" : "");
            std::string news;
            for (const auto &[w, n] : vm->warnings) {
                auto it = warned.find(w);
                if (it == warned.end() || it->second < n)
                    news += "\n           warning: " + w;
            }
            if (!news.empty())
                problem = true;
            bad += problem ? 1 : 0;
            std::printf("  %-8s %s: %s%s\n", problem ? "PROBLEM" : "ok", entry.name.c_str(), what.c_str(), news.c_str());
        }
        vm->interaction_ends = nullptr;
        std::printf("  (%.1f s)\n", std::chrono::duration<double>(Clock::now() - t0).count());
        std::fflush(stdout);
    }
    std::printf("sweep done: %d objects tried, %d not placed, %d interactions, %d with a problem\n", tried, unplaced,
                interactions, bad);
    return 0;
}
