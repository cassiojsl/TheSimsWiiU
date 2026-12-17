// Watches a lot's Sims while it plays without anyone at it (run_vm's `stalls`) and reports
// the ones that look stuck, each with a save of that moment to play again (TS_LOAD_SAVE):
//   no progress     the same place and the same interaction (or none) for a game hour, and
//                   none of their needs going up (a Sim asleep, watching TV or eating gains); not
//                   for an NPC at work on its own code (a vendor at her stall: no "person main loop")
//   uninterruptible a family Sim with person data 71 set for 20 game minutes (cancels and orders go
//                   unheard; a waitress at work is so, and nobody orders her), not
//                   in the game's own collapses (passing out, wetting themselves: "failure ...")
//   route failures  "route failure feedback" five times in one interaction
//   order waiting   a player's order (priority 50 or more) not started after two game hours with the
//                   Sim in no interaction and not collapsed (behind work or sleep an order just waits)
//   need collapse   a family Sim's hunger, energy, bladder or hygiene at -80 or under
// Each is told once a Sim until it clears. These are leads, not proof: a Sim may stand an hour
// for a good reason. Checked once a game minute (30 ticks).

#pragma once

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

#include "files/content.h"
#include "vm/vm.h"

class StallWatch {
public:
    std::string dir;      // where the saves go ("" none)
    std::string lot;      // the lot's name, for the report lines
    int found = 0;
    int social_wait = std::getenv("TS_SOCIAL_WAIT") ? std::atoi(std::getenv("TS_SOCIAL_WAIT")) : 150;

    void tick(ts::vm::Vm &vm, int tick)
    {
        if (tick % 30 != 0)
            return;
        for (auto &ep : vm.entities) {
            ts::vm::Entity &e = *ep;
            if (!e.person || e.dead || !e.thread || !e.info || !e.in_world() || !vm.on_lot(e))
                continue;
            Watched &w = watched_[e.id];
            const ts::vm::Thread &t = *e.thread;
            const uint16_t active = t.in_interaction() && !t.queue.empty() ? t.queue[0].uid : 0;

            // No progress: the same place and interaction, needs only falling.
            bool own_code = !t.stack.empty();   // (an NPC's job runs its own main, not the person main loop)
            for (const ts::vm::Frame &f : t.stack)
                own_code = own_code && !(f.routine && f.routine->name == "person main loop");
            const int sig[4] = { int(active), e.x16 / 8, e.y16 / 8, e.level };
            if (std::equal(sig, sig + 4, w.sig)) {
                bool gaining = false;
                for (int m : kNeeds)
                    gaining = gaining || e.motives[size_t(m)] >= w.start[size_t(m)] + 3;
                if (gaining) {
                    w.since = tick;   // (resting, eating...: progress; measured afresh from here)
                    w.start = e.motives;
                } else if (tick - w.since >= 1800 && !w.told[NoProgress] && !(own_code && !vm.resident(e))) {
                    tell(vm, tick, e, NoProgress, "no progress for " + std::to_string((tick - w.since) / 30) + " game minutes");
                }
            } else {
                std::copy(sig, sig + 4, w.sig);
                w.since = tick;
                w.start = e.motives;
                w.told[NoProgress] = false;
            }

            // Uninterruptible.
            bool collapsing = false;
            for (const ts::vm::Frame &f : t.stack)
                collapsing = collapsing || (f.routine && f.routine->name.rfind("failure", 0) == 0);
            const bool family = vm.resident(e);
            if (e.person_data[71] != 0 && !collapsing && family) {
                if (w.uninterruptible_since < 0)
                    w.uninterruptible_since = tick;
                else if (tick - w.uninterruptible_since >= 600 && !w.told[Uninterruptible])
                    tell(vm, tick, e, Uninterruptible, "non-interruptible for " +
                         std::to_string((tick - w.uninterruptible_since) / 30) + " game minutes");
            } else {
                w.uninterruptible_since = -1;
                w.told[Uninterruptible] = false;
            }

            // Route failures within one interaction.
            bool failing = false;
            for (const ts::vm::Frame &f : t.stack)
                failing = failing || (f.routine && f.routine->name == "route failure feedback");
            if (active != w.failures_in) {
                w.failures_in = active;
                w.failures = 0;
                w.told[RouteFailures] = false;
            }
            if (failing && !w.was_failing && ++w.failures >= 5 && !w.told[RouteFailures])
                tell(vm, tick, e, RouteFailures, std::to_string(w.failures) + " route failures in one interaction");
            w.was_failing = failing;

            // A player's order waiting.
            bool order_waits = false;
            for (size_t q = active ? 1 : 0; q < t.queue.size(); q++) {
                const ts::vm::QueuedAction &a = t.queue[q];
                if (a.cancelled || a.priority < ts::vm::PriorityUser || active || collapsing)
                    continue;
                order_waits = true;
                auto [it, fresh] = w.waiting.emplace(a.uid, tick);
                if (tick - it->second >= 3600 && !w.told[OrderWaiting])
                    tell(vm, tick, e, OrderWaiting, "\"" + a.name + "\" waiting " + std::to_string((tick - it->second) / 1800) +
                         " game hours");
            }
            if (!order_waits) {
                w.waiting.clear();
                w.told[OrderWaiting] = false;
            }

            // A social's Person A waiting for Person B's part: told after `social_wait` ticks of it (TS_SOCIAL_WAIT,
            // 150: five game minutes), with who B is and what B is doing (the user at the diner, 2026-11-17:
            // Sims standing with nothing to choose on them, a handshake nobody answered).
            const ts::vm::Frame *waiting_b = nullptr;
            for (const ts::vm::Frame &f : t.stack)
                if (f.routine && f.routine->name == "wait for Person B state")
                    waiting_b = &f;
            if (waiting_b) {
                if (w.social_since < 0)
                    w.social_since = tick;
                else if (tick - w.social_since >= social_wait && !w.told[SocialWait]) {
                    tell(vm, tick, e, SocialWait, "waiting for Person B for " + std::to_string((tick - w.social_since) / 30) +
                                                      " game minutes");
                    if (const ts::vm::Entity *so = waiting_b->stack_object()) {
                        std::printf("      the social: #%d %s, attributes", int(so->id), so->info ? so->info->label.c_str() : "?");
                        for (int a = 0; a < 24; a++)
                            std::printf(" %d", int(so->attribute(a)));
                        std::printf("\n");
                        for (int a = 0; a < 2; a++) {
                            const ts::vm::Entity *b = vm.entity(so->attribute(a));
                            if (!b || b == &e || !b->person || !b->thread)
                                continue;
                            std::printf("      Person B: #%d %s at (%.1f, %.1f)%s; running priority %d, non-interruptible %d; stack:",
                                        int(b->id), (b->info ? (b->info->name.empty() ? b->info->label : b->info->name) : "?").c_str(),
                                        b->x16 / 16.0, b->y16 / 16.0, b->in_world() ? "" : " OFF THE LOT",
                                        b->person_data.size() > 33 ? int(b->person_data[33]) : 0,
                                        b->person_data.size() > 71 ? int(b->person_data[71]) : 0);
                            for (const ts::vm::Frame &f : b->thread->stack)
                                if (f.routine)
                                    std::printf(" > %s", f.routine->name.c_str());
                            std::printf("\n      B's queue:");
                            for (const ts::vm::QueuedAction &q : b->thread->queue)
                                std::printf(" [%s p%d%s]", q.name.c_str(), q.priority, q.cancelled ? " cancelled" : "");
                            std::printf("\n");
                        }
                    }
                }
            } else {
                if (w.social_since >= 0 && w.told[SocialWait])
                    std::printf("      (#%d's wait for Person B ended at tick %d, after %d game minutes)\n", int(e.id), tick,
                                (tick - w.social_since) / 30);
                w.social_since = -1;
                w.told[SocialWait] = false;
            }

            // Needs collapsing.
            int worst = 0;
            for (int m : { 5, 7, 8, 9 })
                worst = std::min<int>(worst, e.motives[size_t(m)]);
            if (worst <= -80 && family && !w.told[NeedCollapse]) {
                std::string what;
                for (int m : { 5, 7, 8, 9 })
                    if (e.motives[size_t(m)] <= -80)
                        what += std::string(what.empty() ? "" : ", ") + kNames[m] + " " + std::to_string(e.motives[size_t(m)]);
                tell(vm, tick, e, NeedCollapse, what);
            } else if (worst > -50) {
                w.told[NeedCollapse] = false;
            }
        }
    }

private:
    enum Kind { NoProgress, Uninterruptible, RouteFailures, OrderWaiting, NeedCollapse, SocialWait, Kinds };
    static constexpr const char *kKinds[Kinds] = { "no progress", "uninterruptible", "route failures", "order waiting",
                                                   "need collapse", "social wait" };
    static constexpr int kNeeds[] = { 5, 6, 7, 8, 9, 13, 14, 15 };   // energy comfort hunger hygiene bladder room social fun
    static constexpr const char *kNames[16] = { "", "", "", "mood", "", "energy", "comfort", "hunger", "hygiene",
                                                "bladder", "", "", "", "room", "social", "fun" };
    struct Watched {
        int sig[4] = { -1, -1, -1, -1 };
        int since = 0;
        std::array<int16_t, 16> start{};
        int uninterruptible_since = -1;
        int social_since = -1;
        uint16_t failures_in = 0;
        int failures = 0;
        bool was_failing = false;
        std::map<uint16_t, int> waiting;   // a waiting order's uid: since when
        bool told[Kinds] = {};
    };
    std::map<uint16_t, Watched> watched_;

    void tell(ts::vm::Vm &vm, int tick, ts::vm::Entity &e, Kind kind, const std::string &what)
    {
        watched_[e.id].told[kind] = true;
        found++;
        const std::string name = e.info->name.empty() ? e.info->label : e.info->name;
        std::printf("STALL %s | tick %d, day %d %d:%02d | %s #%d | %s | %s\n", lot.c_str(), tick, vm.clock.day,
                    vm.clock.hours, vm.clock.minutes, name.c_str(), int(e.id), kKinds[kind], what.c_str());
        std::printf("      at (%.1f, %.1f) level %d; stack:", e.x16 / 16.0, e.y16 / 16.0, e.level);
        for (const ts::vm::Frame &f : e.thread->stack)
            if (f.routine)
                std::printf(" > %s", f.routine->name.c_str());
        std::printf("\n      queue:");
        for (const ts::vm::QueuedAction &a : e.thread->queue)
            std::printf(" [%s p%d%s]", a.name.c_str(), a.priority, a.cancelled ? " cancelled" : "");
        std::printf("\n");
        if (!dir.empty()) {
            std::vector<uint8_t> bytes;
            const std::string path = dir + "/stall_" + std::to_string(found) + ".sav";
            if (ts::vm::save_state(vm, bytes))
                if (FILE *out = std::fopen(path.c_str(), "wb")) {
                    std::fwrite(bytes.data(), 1, bytes.size(), out);
                    std::fclose(out);
                    std::printf("      saved: %s\n", path.c_str());
                }
        }
    }
};
