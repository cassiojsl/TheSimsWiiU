// Every buyable item tried in play: bought and placed near the family's Sim on a lot, used by
// them through the interaction whose advertisements best serve the needs its catalogue rates,
// and what it did measured against those ratings (needs up, the skill it names up, a room
// rating giving the object a room impact). One line per item to a CSV, a summary at the end.
//
//   item_test <game dir> <House##.iff> <cache file> [first] [count] [out.csv]
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#include "files/content.h"
#include "vm/vm.h"
#include "world/lot.h"
#include "world/neighborhood.h"

namespace {

// The catalogue's needs (OBJD Rating*) and the motive each is.
struct Need {
    const char *name;
    ts::Objd::Field field;
    int motive;
};
const Need kNeeds[] = { { "hunger", ts::Objd::RatingHunger, 7 },   { "comfort", ts::Objd::RatingComfort, 6 },
                        { "hygiene", ts::Objd::RatingHygiene, 8 }, { "bladder", ts::Objd::RatingBladder, 9 },
                        { "energy", ts::Objd::RatingEnergy, 5 },   { "fun", ts::Objd::RatingFun, 15 } };
// The skill bits (checked against known objects) and the person data each skill is in.
struct Skill {
    const char *name;
    int pd;
};
const Skill kSkills[7] = { { "cooking", 10 }, { "mechanical", 12 }, { "logic", 18 }, { "body", 17 },
                           { "creativity", 15 }, { "charisma", 11 }, { "study", -1 } };

std::string csv(std::string s)
{
    for (char &c : s)
        if (c == ',' || c == '"' || c == '\n')
            c = ' ';
    return s;
}

} // namespace

int main(int argc, char **argv)
{
    if (argc < 4) {
        std::fprintf(stderr, "usage: %s <game dir> <House##.iff> <cache file> [first] [count] [out.csv]\n", argv[0]);
        return 1;
    }
    const size_t first = argc > 4 ? size_t(std::atoi(argv[4])) : 0;
    const size_t count = argc > 5 ? size_t(std::atoi(argv[5])) : SIZE_MAX;
    FILE *out = argc > 6 ? std::fopen(argv[6], "w") : stdout;
    std::string err;
    std::vector<uint8_t> bytes;
    if (!ts::read_file(argv[2], bytes)) {
        std::fprintf(stderr, "can't read %s\n", argv[2]);
        return 1;
    }
    ts::Content content;
    if (!content.open(argv[1], argv[3], err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    std::string user_data = argv[2];
    for (int up = 0; up < 2; up++) {
        const size_t slash = user_data.find_last_of("/\\");
        user_data = slash == std::string::npos ? std::string(".") : user_data.substr(0, slash);
    }
    ts::Neighborhood hood_template;
    ts::load_neighborhood(content, user_data, hood_template, err);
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
    std::fprintf(out, "index,item,price,result,interaction,ratings,measured\n");
    int results[8] = {};
    static const char *const kResult[8] = { "ok", "part", "no gain", "never used", "no menu", "can't place", "can't buy", "nothing rated" };
    const size_t last = std::min(catalog.size(), count == SIZE_MAX ? catalog.size() : first + count);
    for (size_t i = first; i < last; i++) {
        const ts::vm::CatalogItem &item = catalog[i];
        const ts::Objd &d = item.info->objd;
        // What it's rated for.
        std::vector<const Need *> needs;
        for (const Need &n : kNeeds)
            if (int16_t(d.get(n.field)) > 0)
                needs.push_back(&n);
        const int room_rating = int16_t(d.get(ts::Objd::RatingRoom));
        std::vector<const Skill *> skills;
        for (int b = 0; b < 7; b++)
            if (d.get(ts::Objd::RatingSkillFlags) & (1u << b))
                skills.push_back(&kSkills[b]);
        std::string rated;
        for (const Need *n : needs)
            rated += std::string(rated.empty() ? "" : " ") + n->name + " " + std::to_string(int16_t(d.get(n->field)));
        if (room_rating)
            rated += std::string(rated.empty() ? "" : " ") + "room " + std::to_string(room_rating);
        for (const Skill *s : skills)
            rated += std::string(rated.empty() ? "" : " ") + "+" + s->name;
        auto report = [&](int r, const std::string &interaction, const std::string &measured) {
            results[r]++;
            std::fprintf(out, "%zu,%s,%d,%s,%s,%s,%s\n", i, csv(item.name).c_str(), item.price, kResult[r], csv(interaction).c_str(),
                         rated.c_str(), csv(measured).c_str());
            std::fflush(out);
        };
        if (needs.empty() && skills.empty() && !room_rating) {
            report(7, "", "");
            continue;
        }
        // A fresh lot and game for each.
        auto lot = std::make_unique<ts::Lot>();
        if (!ts::load_lot(bytes.data(), bytes.size(), *lot, err))
            return 1;
        ts::Neighborhood hood = hood_template;
        auto vm = std::make_unique<ts::vm::Vm>(content, *lot, &hood, house);
        vm->auto_answer = true;
        vm->load_lot();
        for (int t = 0; t < 30; t++) {
            vm->tick();
            vm->sounds.clear();
        }
        ts::vm::Entity *sim = vm->selected();
        if (!sim) {
            report(6, "", "no Sim");
            continue;
        }
        if (ts::Family *fam = vm->family())
            fam->budget = 1000000;
        else
            vm->loose_budget = 1000000;
        std::string why;
        if (!vm->hold_new(item, why)) {
            report(6, "", why);
            continue;
        }
        ts::vm::Entity *obj = vm->held.obj;
        // The nearest free place to the Sim, on its storey, any way round, in the open: no wall and
        // nothing else within two tiles, so the Sim can reach any side of it (put against a wall,
        // a shower's front could face it, and it was never used).
        // (Pass 1, for things that must stand against a wall, a sink: walls allowed, but nothing
        // else on the tiles round it.)
        auto open = [&](int cx, int cy, bool walls_ok) {
            const int reach = walls_ok ? 1 : 2;
            for (int y = cy - reach; y <= cy + reach; y++)
                for (int x = cx - reach; x <= cx + reach; x++) {
                    if (x < 2 || y < 2 || x >= lot->size - 2 || y >= lot->size - 2)
                        return false;
                    if (!walls_ok && lot->walls[size_t(sim->level - 1)].size() && lot->wall(x, y, sim->level - 1).segments)
                        return false;
                    for (auto &e : vm->entities)
                        if (!e->dead && e.get() != obj && e->in_world() && !e->person && e->tile_x() == x && e->tile_y() == y &&
                            e->level == sim->level)
                            return false;
                }
            return true;
        };
        bool placed = false;
        int pass = 0;
        const int sx = sim->tile_x(), sy = sim->tile_y();
        for (; pass < 3 && !placed; pass++)   // in the open, else by a wall with room round it, else anywhere
            for (int r = 1; r <= 24 && !placed; r++)
                for (int dy = -r; dy <= r && !placed; dy++)
                    for (int dx = -r; dx <= r && !placed; dx++) {
                        if (std::max(std::abs(dx), std::abs(dy)) != r || (pass < 2 && !open(sx + dx, sy + dy, pass == 1)))
                            continue;
                        for (int dir = 0; dir < 8 && !placed; dir += 2)
                            if (vm->placement_problem(sx + dx, sy + dy, sim->level, dir).empty())
                                placed = vm->place_held(sx + dx, sy + dy, sim->level, dir, why);
                    }
        if (placed && std::getenv("TS_ITEM_TRACE"))
            std::fprintf(stderr, "  placed at (%d, %d) level %d facing %d (pass %d); the Sim at (%d, %d)\n", obj->tile_x(),
                         obj->tile_y(), int(obj->level), int(obj->direction), pass, sx, sy);
        if (!placed) {
            vm->drop_held();
            report(5, "", why);
            continue;
        }
        ts::vm::Entity *owner = vm->menu_owner(obj);
        std::vector<ts::vm::Entity *> parts = owner->group.empty() ? std::vector<ts::vm::Entity *>{ owner } : owner->group;
        // Low on what it's for, the rest high, so the Sim's own wants don't get in the way.
        for (int m : { 5, 6, 7, 8, 9, 14, 15 })
            sim->motives[size_t(m)] = 80;
        for (const Need *n : needs)
            sim->motives[size_t(n->motive)] = -60;
        for (int t = 0; t < 60; t++) {
            vm->tick();
            vm->sounds.clear();
        }
        int impact = 0;
        for (ts::vm::Entity *p : parts)
            impact += p->value(ts::vm::VarRoomImpact);
        std::string measured;
        if (room_rating)
            measured += "room impact " + std::to_string(impact);
        if (needs.empty() && skills.empty()) {   // only a room rating
            report(impact > 0 ? 0 : 2, "", measured);
            continue;
        }
        // The interaction that best serves what it's rated for.
        const std::vector<ts::vm::Vm::MenuEntry> menu = vm->pie_menu(*sim, *owner);
        if (menu.empty() || !owner->tree_table) {
            report(4, "", measured);
            continue;
        }
        const ts::vm::Vm::MenuEntry *best = &menu.front();
        int best_ad = -1;
        for (const ts::vm::Vm::MenuEntry &e : menu)
            for (const ts::TtabInteraction &ia : owner->tree_table->interactions)
                if (int(ia.tta_index) == e.number) {
                    int ad = 0;
                    for (const Need *n : needs)
                        if (size_t(n->motive) < ia.motives.size())
                            ad += ia.motives[size_t(n->motive)].max + ia.motives[size_t(n->motive)].min;
                    if (ad > best_ad) {
                        best_ad = ad;
                        best = &e;
                    }
                }
        std::vector<int> before_needs, before_skills;
        for (const Need *n : needs)
            before_needs.push_back(sim->motives[size_t(n->motive)]);
        for (const Skill *s : skills)
            before_skills.push_back(s->pd >= 0 ? sim->person_data[size_t(s->pd)] : 0);
        const bool queued = vm->queue_interaction(*sim, *owner, best->number, best->param);
        if (std::getenv("TS_ITEM_TRACE"))
            std::fprintf(stderr, "  queued %s #%d (%s): %s, queue %zu\n", best->name.c_str(), int(owner->id), owner->info ? owner->info->label.c_str() : "?",
                         queued ? "yes" : "no", sim->thread ? sim->thread->queue.size() : size_t(0));
        bool used = false;
        for (int t = 0; t < 3600; t++) {
            vm->tick();
            vm->sounds.clear();
            if (!used && sim->thread)
                for (const ts::vm::Frame &f : sim->thread->stack)
                    if (f.action_tree && std::find(parts.begin(), parts.end(), f.callee) != parts.end())
                        used = true;
            static const bool trace = std::getenv("TS_ITEM_TRACE") != nullptr;   // debug: what the Sim is doing
            if (trace && (t % 150 == 0 || (t < 200 && !sim->thread->queue.empty())) && sim->thread) {
                const ts::vm::AnimState *a = sim->current_animation();
                std::string stack;
                for (const ts::vm::Frame &f : sim->thread->stack)
                    stack += " > " + (f.routine ? f.routine->name + " " + std::to_string(f.routine->id) : std::string("?")) +
                             (f.owner.object && f.routine && f.routine->id >= 4096 ? " [" + f.owner.object->where + "]" : "");
                std::string q;
                for (const auto &qa : sim->thread->queue)
                    q += " [#" + std::to_string(int(qa.callee)) + " " + std::to_string(qa.interaction) + (qa.cancelled ? " x" : "") + "]";
                std::fprintf(stderr, "  queue%s\n", q.c_str());
                std::fprintf(stderr, "  tick %d posture %d comfort %d (%+d/h to %d) in #%d %s |%s\n", t, sim->person_data[0], sim->motives[6],
                             sim->motive_changes[6].per_hour, sim->motive_changes[6].max,
                             sim->container ? sim->container->id : 0, a && a->anim ? a->anim->name.c_str() : "-", stack.c_str());
            }
        }
        int gained = 0, rated_count = 0;
        for (size_t k = 0; k < needs.size(); k++) {
            const int delta = sim->motives[size_t(needs[k]->motive)] - before_needs[k];
            measured += std::string(measured.empty() ? "" : " ") + needs[k]->name + " " + (delta >= 0 ? "+" : "") + std::to_string(delta);
            rated_count++;
            gained += delta > 0;
        }
        for (size_t k = 0; k < skills.size(); k++) {
            if (skills[k]->pd < 0)
                continue;
            const int delta = sim->person_data[size_t(skills[k]->pd)] - before_skills[k];
            measured += std::string(measured.empty() ? "" : " ") + skills[k]->name + " " + (delta >= 0 ? "+" : "") + std::to_string(delta);
            rated_count++;
            gained += delta > 0;
        }
        const int r = !used ? 3 : gained == rated_count ? 0 : gained > 0 ? 1 : 2;
        report(r, best->name, measured);
    }
    std::fprintf(stderr, "items %zu-%zu:", first, last);
    for (int r = 0; r < 8; r++)
        std::fprintf(stderr, " %s %d,", kResult[r], results[r]);
    std::fprintf(stderr, "\n");
    if (out != stdout)
        std::fclose(out);
    return 0;
}
