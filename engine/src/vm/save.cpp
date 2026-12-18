// Saving and loading a lot's game state in the engine's own format (the
// install's saves are never written). Everything an object or Sim is gets
// kept, and (from version 7) what their code is in the middle of doing: its
// stack and queue, its animations, its walk. On loading each runs its Load
// entry point, as the game does when it opens a lot, and carries on where it
// was; one whose code can't be found again starts main from the start.
#include <algorithm>
#include <cstdio>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <set>
#include <unordered_map>

#include "core/env.h"
#include "core/endian.h"
#include "vm/vm.h"
#include "world/create_sim.h"

namespace ts::vm {

namespace {

constexpr uint32_t kMagic = 0x53534D54;   // "TMSS"
constexpr uint32_t kVersion = 22;   // 22: a walk to a staircase's room under way (take_stairs)   // 21: the pool's dry ring   // 20: the Budget window's books   // 19: the House tab's Layout history   // 18: the lot file's dynamic sprites read one entry a sprite (older saves mended on load)   // 17: each object's place in the exe's lists (Set To Next's order)   // 16: the roof (build mode's roof tool)   // 15: the tokens' counts   // 14: the neighbours' bodystrings as changed (clothes bought)   // 13: the neighbours' tokens   // 12: an object's name given by the player   // 11: motive changes as a list (motive, rate, max, fraction)   // 2: what the player bought, for selling back; 3: who is in which family; 4: Sims made in play
                                     // ... 10: non-interruptible reset as interactions end (older saves repaired on loading)

struct Out {
    std::vector<uint8_t> &b;
    void raw(const void *p, size_t n) { b.insert(b.end(), (const uint8_t *)p, (const uint8_t *)p + n); }
    // Numbers go out little-endian on every host (a save moves between the Vita, the PC and the Wii U).
    void le(const void *p, size_t n, size_t size)
    {
        const size_t from = b.size();
        b.resize(from + n * size);
        ts::copy_le(b.data() + from, p, n, size);
    }
    void u8(uint8_t v) { raw(&v, 1); }
    void i16(int16_t v) { le(&v, 1, 2); }
    void u16(uint16_t v) { le(&v, 1, 2); }
    void i32(int32_t v) { le(&v, 1, 4); }
    void u32(uint32_t v) { le(&v, 1, 4); }
    void u64(uint64_t v) { le(&v, 1, 8); }
    void f32(float v) { le(&v, 1, 4); }
    void f64(double v) { le(&v, 1, 8); }
    void shorts(const int16_t *p, size_t n)
    {
        u32(uint32_t(n));
        le(p, n, 2);
    }
    void str(const std::string &v)
    {
        u32(uint32_t(v.size()));
        raw(v.data(), v.size());
    }
};

struct In {
    const uint8_t *p;
    size_t n, at = 0;
    bool ok = true;
    void raw(void *dst, size_t len)
    {
        if (!ok || at + len > n) {
            ok = false;
            std::memset(dst, 0, len);
            return;
        }
        std::memcpy(dst, p + at, len);
        at += len;
    }
    void le(void *dst, size_t count, size_t size)
    {
        const size_t len = count * size;
        if (!ok || at + len > n) {
            ok = false;
            std::memset(dst, 0, len);
            return;
        }
        ts::copy_le(dst, p + at, count, size);
        at += len;
    }
    uint8_t u8() { uint8_t v; raw(&v, 1); return v; }
    std::string str()
    {
        const uint32_t len = u32();
        if (!ok || len > 4096 || at + len > n) {
            ok = false;
            return {};
        }
        std::string v(reinterpret_cast<const char *>(p + at), len);
        at += len;
        return v;
    }
    int16_t i16() { int16_t v; le(&v, 1, 2); return v; }
    uint16_t u16() { uint16_t v; le(&v, 1, 2); return v; }
    int32_t i32() { int32_t v; le(&v, 1, 4); return v; }
    uint32_t u32() { uint32_t v; le(&v, 1, 4); return v; }
    uint64_t u64() { uint64_t v; le(&v, 1, 8); return v; }
    float f32() { float v; le(&v, 1, 4); return v; }
    double f64() { double v; le(&v, 1, 8); return v; }
    std::vector<int16_t> shorts(size_t limit)
    {
        const uint32_t count = u32();
        if (count > limit) {
            ok = false;
            return {};
        }
        std::vector<int16_t> v(count);
        le(v.data(), count, 2);
        return v;
    }
};

// What a thread's code was in the middle of, by what names it again: a routine by its id and
// the object whose code it runs in (0: none), an entity by its id (-1: none), an animation by
// its name.
void put_anim(Out &o, const AnimState &a)
{
    o.str(a.anim ? a.anim->name : std::string());
    o.f64(a.frame);
    o.f64(a.speed);
    o.u8(uint8_t((a.backwards ? 1 : 0) | (a.loop ? 2 : 0) | (a.end_reached ? 4 : 0) | (a.waiting ? 8 : 0)));
    o.u32(uint32_t(a.next_event));
    o.u8(a.events_run);
    const std::vector<int16_t> q(a.event_queue.begin(), a.event_queue.end());
    o.shorts(q.data(), q.size());
}

bool get_anim(In &in, Vm &vm, AnimState &a)
{
    const std::string name = in.str();
    a.anim = name.empty() ? nullptr : vm.animation(name);
    a.frame = float(in.f64());
    a.speed = float(in.f64());
    const uint8_t flags = in.u8();
    a.backwards = flags & 1;
    a.loop = flags & 2;
    a.end_reached = flags & 4;
    a.waiting = flags & 8;
    a.next_event = in.u32();
    a.events_run = in.u8();
    const std::vector<int16_t> q = in.shorts(256);
    a.event_queue.assign(q.begin(), q.end());
    return name.empty() || a.anim;
}

int16_t id_of(const Entity *e) { return e ? int16_t(e->id) : int16_t(-1); }

void put_running(Out &o, const Entity &e)
{
    const Thread *t = e.thread.get();
    o.u8(t ? 1 : 0);
    if (t) {
        o.u32(uint32_t(t->stack.size()));
        for (const Frame &f : t->stack) {
            o.u16(f.routine ? f.routine->id : 0);
            o.u32(f.owner.object ? f.owner.object->guid : 0);
            o.u16(f.ip);
            o.i16(id_of(f.caller));
            o.i16(id_of(f.callee));
            o.i16(f.stack_id);
            o.shorts(f.locals.data(), f.locals.size());
            o.shorts(f.args.data(), f.args.size());
            o.u8(uint8_t((f.action_tree ? 1 : 0) | (f.discard_result ? 2 : 0) | (f.resume_caller ? 4 : 0)));
        }
        o.u32(uint32_t(t->queue.size()));
        for (const QueuedAction &a : t->queue) {
            o.u16(a.action ? a.action->id : 0);
            o.u16(a.check ? a.check->id : 0);
            o.u32(a.owner.object ? a.owner.object->guid : 0);
            o.i16(a.callee);
            o.i16(a.stack_id);
            o.str(a.name);
            o.shorts(a.args.data(), a.args.size());
            o.i32(a.interaction);
            o.u8(uint8_t((a.cancelled ? 1 : 0) | (a.must_run ? 2 : 0)));
            o.i16(a.priority);
            o.u8(uint8_t(a.mode));
            o.u32(a.flags);
            o.u16(a.uid);
        }
        o.u8(t->interrupt ? 1 : 0);
        o.u16(t->next_uid);
        o.shorts(t->temps.data(), t->temps.size());
        o.i32(t->temp_xl[0]);
        o.i32(t->temp_xl[1]);
        o.u32(t->dialog_waiting);
        o.u8(uint8_t(t->last_exit));
        o.i32(t->resting);
    }
    o.u32(uint32_t(e.animations.size()));
    for (const AnimState &a : e.animations)
        put_anim(o, a);
    o.u8(e.carry ? 1 : 0);
    if (e.carry)
        put_anim(o, *e.carry);
    const Entity::Route &r = e.route;
    o.u8(uint8_t(r.state));
    o.u16(r.routine ? r.routine->id : 0);
    o.u16(r.ip);
    o.u32(uint32_t(r.depth));
    o.u32(uint32_t(r.path.size()));
    for (auto [x, y] : r.path) {
        o.i16(x);
        o.i16(y);
    }
    o.u32(uint32_t(r.next));
    o.f64(r.fx);
    o.f64(r.fy);
    o.i32(r.face);
    o.i16(id_of(r.entry_object));
    o.i16(r.from_x);
    o.i16(r.from_y);
    o.i32(r.portals);
    o.i32(r.velocity);
    o.f64(r.walk_frames);
    o.u32(uint32_t(r.door_depth));
    o.u16(r.portal_routine ? r.portal_routine->id : 0);
    o.u16(r.portal_ip);
    o.u32(uint32_t(r.portal_depth));
    o.i32(r.turning);   // 8: a turn on the spot under way
    o.i32(r.turn_to);
    o.u8(r.to_stairs ? 1 : 0);   // 22: the walk is the one to a staircase's room
    o.u8(r.stairs_approached ? 1 : 0);
    o.u16(r.stairs_room);
    const Entity::Headline &h = e.headline;
    o.u8(h.on ? 1 : 0);
    o.u8(h.group);
    o.u8(h.balloon);
    o.u8(h.flags);
    o.i16(h.index);
    o.i32(h.duration);
    o.i32(h.anim);
    o.i16(h.icon);
    o.i32(e.left_hand);
    o.i32(e.right_hand);
    o.shorts(e.decay_fractions.data(), e.decay_fractions.size());
    o.i32(e.decay_minute);
}

// Reads what put_running wrote and, if `e` is given and all of its code is found again, puts it
// back on `e`. True when `e` carries on (it had code under way).
// `arrival`: the save is a lot's that arrived by a share (load_state): code that is one of the
// arriving family's own is that of the Sim made for them here. (Without it none of their code was
// found again and each started over: one at work when the lot was shared stayed out of the world
// for good, her "At Work" gone.)
bool get_running(In &in, Vm &vm, Entity *e, uint32_t version, const ShareArrival *arrival = nullptr)
{
    bool ok = true;
    auto owner = [&](uint32_t guid) {
        if (arrival)
            for (const ShareArrival::Member &m : arrival->members)
                if (m.old_guid == guid) {
                    guid = m.guid;
                    break;
                }
        const ObjectInfo *info = guid ? vm.content.object(guid) : nullptr;
        return info ? vm.owner_of(*info) : CodeOwner{};
    };
    auto entity = [&](int16_t id) { return id < 0 ? nullptr : vm.entity(id); };
    std::vector<Frame> stack;
    std::vector<QueuedAction> queue;
    bool interrupt = false;
    uint16_t next_uid = 1;
    std::vector<int16_t> temps;
    int32_t xl[2] = {};
    uint32_t dialog = 0;
    uint8_t last_exit = 0;
    int32_t resting = 0;
    const bool has_thread = in.u8() != 0;
    if (has_thread) {
        for (uint32_t n = in.u32(); in.ok && n--;) {
            if (stack.size() > 256) {
                in.ok = false;
                break;
            }
            Frame f;
            const uint16_t id = in.u16();
            f.owner = owner(in.u32());
            f.routine = id ? vm.routine(f.owner, id) : nullptr;
            f.ip = in.u16();
            f.caller = entity(in.i16());
            f.callee = entity(in.i16());
            f.stack_id = in.i16();
            f.locals = in.shorts(4096);
            f.args = in.shorts(64);
            const uint8_t flags = in.u8();
            f.action_tree = flags & 1;
            f.discard_result = flags & 2;
            f.resume_caller = flags & 4;
            f.thread = e ? e->thread.get() : nullptr;
            if (!f.routine || f.ip >= f.routine->code.size() || !f.caller || !f.callee)
                ok = false;
            stack.push_back(std::move(f));
        }
        for (uint32_t n = in.u32(); in.ok && n--;) {
            if (queue.size() > 256) {
                in.ok = false;
                break;
            }
            QueuedAction a;
            const uint16_t action = in.u16(), check = in.u16();
            a.owner = owner(in.u32());
            a.action = action ? vm.routine(a.owner, action) : nullptr;
            a.check = check ? vm.routine(a.owner, check) : nullptr;
            a.callee = in.i16();
            a.stack_id = in.i16();
            a.name = in.str();
            a.args = in.shorts(64);
            a.interaction = in.i32();
            const uint8_t flags = in.u8();
            a.cancelled = flags & 1;
            a.must_run = flags & 2;
            a.priority = in.i16();
            a.mode = QueueMode(in.u8());
            a.flags = in.u32();
            a.uid = in.u16();
            if (!a.action || (check && !a.check))
                ok = false;
            queue.push_back(std::move(a));
        }
        interrupt = in.u8() != 0;
        next_uid = in.u16();
        temps = in.shorts(64);
        xl[0] = in.i32();
        xl[1] = in.i32();
        dialog = in.u32();
        last_exit = in.u8();
        resting = in.i32();
    }
    std::vector<AnimState> animations;
    for (uint32_t n = in.u32(); in.ok && n--;) {
        if (animations.size() > 64) {
            in.ok = false;
            break;
        }
        AnimState a;
        if (!get_anim(in, vm, a))
            ok = false;
        animations.push_back(std::move(a));
    }
    std::unique_ptr<AnimState> carry;
    if (in.u8()) {
        carry = std::make_unique<AnimState>();
        if (!get_anim(in, vm, *carry))
            ok = false;
    }
    Entity::Route r;
    r.state = Entity::Route::State(in.u8());
    const uint16_t route_routine = in.u16();
    r.ip = in.u16();
    r.depth = in.u32();
    for (uint32_t n = in.u32(); in.ok && n--;) {
        if (r.path.size() > 4096) {
            in.ok = false;
            break;
        }
        const int16_t x = in.i16();
        r.path.emplace_back(x, in.i16());
    }
    r.next = in.u32();
    r.fx = float(in.f64());
    r.fy = float(in.f64());
    r.face = in.i32();
    r.entry_object = entity(in.i16());
    r.from_x = in.i16();
    r.from_y = in.i16();
    r.portals = in.i32();
    r.velocity = in.i32();
    r.walk_frames = float(in.f64());
    r.door_depth = in.u32();
    const uint16_t portal_routine = in.u16();
    r.portal_ip = in.u16();
    r.portal_depth = in.u32();
    if (version >= 8) {
        r.turning = in.i32();
        r.turn_to = in.i32();
    }
    if (version >= 22) {
        r.to_stairs = in.u8() != 0;
        r.stairs_approached = in.u8() != 0;
        r.stairs_room = in.u16();
    }
    // (The routines the walk was asked by: those of its stack with the ids.)
    for (const Frame &f : stack) {
        if (route_routine && f.routine && f.routine->id == route_routine)
            r.routine = f.routine;
        if (portal_routine && f.routine && f.routine->id == portal_routine)
            r.portal_routine = f.routine;
    }
    Entity::Headline h;
    h.on = in.u8() != 0;
    h.group = in.u8();
    h.balloon = in.u8();
    h.flags = in.u8();
    h.index = in.i16();
    h.duration = in.i32();
    h.anim = in.i32();
    h.icon = in.i16();
    const int left = in.i32(), right = in.i32();
    const std::vector<int16_t> decay = in.shorts(64);
    const int decay_minute = in.i32();
    // A thread that was waiting on a dialog isn't put back: the dialog went with the session.
    // (What it had hidden is shown again by load_state: a Sim in Makin' Magic's hole.)
    if (!in.ok || !e || !e->thread || !ok || !has_thread || stack.empty() || dialog != 0)
        return false;
    Thread &t = *e->thread;
    t.stack = std::move(stack);
    t.queue = std::move(queue);
    t.interrupt = interrupt;
    t.next_uid = next_uid;
    std::copy(temps.begin(), temps.begin() + std::ptrdiff_t(std::min(temps.size(), t.temps.size())), t.temps.begin());
    t.temp_xl = { xl[0], xl[1] };
    t.last_exit = Exit(last_exit);
    t.resting = resting;
    e->animations = std::move(animations);
    e->carry = std::move(carry);
    e->route = std::move(r);
    e->headline = h;
    if (h.on && TS_ENV("TS_HEADLINES"))   // debug
        std::printf("loaded headline on #%d: group %d index %d balloon %d flags %d duration %d icon %d\n", int(e->id), int(h.group),
                    int(h.index), int(h.balloon), int(h.flags), h.duration, int(h.icon));
    e->left_hand = left;
    e->right_hand = right;
    std::copy(decay.begin(), decay.begin() + std::ptrdiff_t(std::min(decay.size(), e->decay_fractions.size())),
              e->decay_fractions.begin());
    e->decay_minute = decay_minute;
    return true;
}

} // namespace

bool save_state(const Vm &vm, std::vector<uint8_t> &out)
{
    out.clear();
    Out o{ out };
    o.u32(kMagic);
    o.u32(kVersion);
    o.u32(vm.ticks);
    o.u32(vm.random_state);
    o.i32(vm.clock.fraction);
    o.i32(vm.clock.minutes);
    o.i32(vm.clock.hours);
    o.i32(vm.clock.day);
    o.i32(vm.clock.month);
    o.i32(vm.clock.year);
    o.shorts(vm.globals.data(), vm.globals.size());
    o.i16(vm.selected_id);
    const Family *fam = vm.family();
    o.i32(fam ? fam->budget : vm.loose_budget);
    o.u32(uint32_t(vm.type_attributes().size()));
    for (const auto &[guid, attrs] : vm.type_attributes()) {
        o.u32(guid);
        o.shorts(attrs.data(), attrs.size());
    }
    // Sims made while playing: their character, before the neighbours that include them.
    o.u32(uint32_t(vm.made_characters.size()));
    for (const Vm::MadeCharacter &m : vm.made_characters) {
        o.u32(m.guid);
        o.i16(m.neighbor);
        o.str(m.name);
        o.u32(uint32_t(m.body.size()));
        for (const std::string &b : m.body)
            o.str(b);
        o.shorts(m.person_data.data(), m.person_data.size());
        o.u32(m.template_guid);   // (13: a pet's template dog or cat; 0 the template person)
    }
    // The neighbourhood's people as they are now (relationships, skills, ...).
    const size_t neighbors = vm.hood ? vm.hood->neighbors.size() : 0;
    o.u32(uint32_t(neighbors));
    for (size_t i = 0; i < neighbors; i++) {
        const Neighbor &n = vm.hood->neighbors[i];
        o.i16(n.id);
        o.shorts(n.person_data.data(), n.person_data.size());
        o.u32(uint32_t(n.relationships.size()));
        for (const auto &[other, values] : n.relationships) {
            o.i32(other);
            o.shorts(values.data(), values.size());
        }
        o.u32(uint32_t(n.tokens.size()));
        for (const Token &k : n.tokens) {
            o.u8(k.kind);
            o.u32(k.guid);
            o.i16(k.count);
        }
        o.u32(uint32_t(n.body.size()));
        for (const std::string &b : n.body)
            o.str(b);
    }
    std::vector<const Entity *> live;
    for (const auto &e : vm.entities)
        if (!e->dead && e->info)
            live.push_back(e.get());
    o.u32(uint32_t(live.size()));
    for (const Entity *e : live) {
        o.u16(e->id);
        o.u32(e->info->guid);
        o.i16(e->x16);
        o.i16(e->y16);
        o.u8(uint8_t(e->level));
        o.u8(uint8_t(e->direction));
        o.u16(e->container ? e->container->id : 0);
        o.i16(e->container_slot);
        o.shorts(e->data.data(), e->data.size());
        o.shorts(e->attributes.data(), e->attributes.size());
        o.u64(e->dynamic_sprites);
        std::vector<int16_t> list(e->list.begin(), e->list.end());
        o.shorts(list.data(), list.size());
        o.u32(uint32_t(e->group.size()));
        for (const Entity *part : e->group)
            o.u16(part->id);
        o.u64(uint64_t(e->list_key));   // (version 17)
        o.u64(e->seq);
        o.u8(e->person ? 1 : 0);
        if (e->person) {
            o.shorts(e->person_data.data(), e->person_data.size());
            o.shorts(e->motives.data(), e->motives.size());
            o.u32(uint32_t(e->motive_changes.size()));
            for (const auto &c : e->motive_changes) {
                o.i16(c.motive);
                o.i16(c.per_hour);
                o.i16(c.max);
                o.f64(c.fraction);
            }
            o.u32(uint32_t(e->relationships.size()));
            for (const auto &[other, values] : e->relationships) {
                o.u16(other);
                o.shorts(values.data(), values.size());
            }
        }
        if (!e->person) {   // (9) objects' too: the phone's link to the phone line, which its calls go through
            o.u32(uint32_t(e->relationships.size()));
            for (const auto &[other, values] : e->relationships) {
                o.u16(other);
                o.shorts(values.data(), values.size());
            }
        }
        o.str(e->custom_name);   // (12) the name the player gave it (a baby's)
    }
    o.u32(uint32_t(vm.bought.size()));
    for (const auto &[id, when] : vm.bought) {
        o.u16(id);
        o.i32(when.first);
        o.i32(when.second);
    }
    // The families (people join and leave them), and whether buying is allowed.
    const size_t families = vm.hood ? vm.hood->families.size() : 0;
    o.u32(uint32_t(families));
    for (size_t i = 0; i < families; i++) {
        const Family &f = vm.hood->families[i];
        o.i16(f.id);
        o.u32(uint32_t(f.members.size()));
        for (uint32_t guid : f.members)
            o.u32(guid);
    }
    o.u8(vm.build_buy_enabled ? 1 : 0);
    // A house changed in build mode: its floors and walls, and the style files it names.
    o.u8(vm.lot_changed ? 1 : 0);
    if (vm.lot_changed) {
        for (const auto *styles : { &vm.lot.floor_styles, &vm.lot.wall_styles }) {
            o.u32(uint32_t(styles->size()));
            for (const StyleEntry &s : *styles) {
                o.str(s.name);
                o.u8(s.id);
            }
        }
        for (int l = 0; l < kLotLevels; l++) {
            const bool has = !vm.lot.floors[l].empty() && !vm.lot.walls[l].empty();
            o.u8(has ? 1 : 0);
            if (!has)
                continue;
            o.le(vm.lot.floors[l].data(), vm.lot.floors[l].size(), 2);
            for (const WallTile &w : vm.lot.walls[l]) {
                o.u8(w.segments);
                for (uint16_t v : { w.top_left_style, w.top_right_style, w.top_left_pattern, w.top_right_pattern,
                                    w.bottom_left_pattern, w.bottom_right_pattern })
                    o.u16(v);
            }
        }
        // 6: the terrain and the grass (build mode's landscaping)
        o.u32(uint32_t(vm.lot.altitude.size()));
        o.raw(vm.lot.altitude.data(), vm.lot.altitude.size());
        o.u32(uint32_t(vm.lot.grass.size()));
        o.raw(vm.lot.grass.data(), vm.lot.grass.size());
        // 16: the roof's pitch and pattern (build mode's roof tool)
        o.f32(vm.lot.hous.roof_pitch);
        o.str(vm.lot.hous.roof_name);
        // 21: the dry ring round the pools (Lot::pool_ring)
        o.u32(uint32_t(vm.lot.pool_ring.size()));
        o.raw(vm.lot.pool_ring.data(), vm.lot.pool_ring.size());
    }
    // 7: what each one is in the middle of doing. Until 7 all started over from main on
    // loading, while what they were using still had them down as using it (a piano played on
    // by nobody, its player stuck: the 2026-10-26 Vita test).
    o.u32(uint32_t(live.size()));
    for (const Entity *e : live) {
        o.u16(e->id);
        put_running(o, *e);
    }
    // 19: the House tab's Layout history (Vm::layout_t / layout_b), as the original keeps it with the lot.
    for (int i = 0; i < 6; i++) {
        o.i32(vm.layout_t[i]);
        o.i32(vm.layout_b[i]);
    }
    // 20: the Budget window's books (Vm::book_today, book_days).
    for (int k = 0; k < 8; k++)
        o.i32(vm.book_today[k]);
    for (int d = 0; d < 5; d++)
        for (int k = 0; k < 8; k++)
            o.i32(vm.book_days[d][k]);
    return true;
}

// The neighbourhood, saved apart from the lots: everyone's person data and
// relationships, the families (members, money) and a trip under way. One per
// neighbourhood folder; lots read their people from it, so what happens
// downtown comes home.
namespace {
constexpr uint32_t kHoodMagic = 0x44484D54;   // "TMHD"
constexpr uint32_t kHoodVersion = 19;   // 19: the records added for installed kinds of person (Neighbor::kind_added: id, kind, name); 18: the families left on vacation (Neighborhood::vacations); 17: each family's flags word (Family::flags); 16: what each family has made in Makin' Magic (Family::spells); 15: an arrival's neighbour ids held by its objects (tombstones' ghosts); 14: Ad hoc Share's tags and arrived lots (world/share.h); 13: the townies' looks (world/hood_import.h); 12: the families brought in from family files (world/hood_import.h); 11: lots' names and descriptions as the player gave them; 10: lots' values once built on; 9: the tokens' counts; 8: the neighbours' bodystrings as changed (clothes bought); 7: the neighbours' tokens; 2: the Sims and families made in Create-A-Family; 3: type attributes; 4: every family's house (evictions); 5: bulldozed lots; 6: zoning (rezoned lots)
}

bool save_hood(const Neighborhood &hood, std::vector<uint8_t> &out)
{
    out.clear();
    Out o{ out };
    o.u32(kHoodMagic);
    o.u32(kHoodVersion);
    o.u32(uint32_t(hood.neighbors.size()));
    for (const Neighbor &n : hood.neighbors) {
        o.i16(n.id);
        o.shorts(n.person_data.data(), n.person_data.size());
        o.u32(uint32_t(n.relationships.size()));
        for (const auto &[other, values] : n.relationships) {
            o.i32(other);
            o.shorts(values.data(), values.size());
        }
        o.u32(uint32_t(n.tokens.size()));
        for (const Token &k : n.tokens) {
            o.u8(k.kind);
            o.u32(k.guid);
            o.i16(k.count);
        }
        o.u32(uint32_t(n.body.size()));
        for (const std::string &b : n.body)
            o.str(b);
    }
    o.u32(uint32_t(hood.families.size()));
    for (const Family &f : hood.families) {
        o.i16(f.id);
        o.i32(f.budget);
        o.u32(uint32_t(f.members.size()));
        for (uint32_t guid : f.members)
            o.u32(guid);
        o.i32(f.house);   // 4
    }
    auto put_travel = [&](const Travel &t) {
        o.i16(t.family);
        o.u32(t.sim_guid);
        o.i16(t.transit);
        o.i32(t.from_house);
        o.i32(t.to_house);
        o.u32(uint32_t(t.sim_data.size()));
        for (const auto &[neighbor, values] : t.sim_data) {
            o.i16(neighbor);
            o.u32(uint32_t(values.size()));
            for (const auto &[key, value] : values) {
                o.i32(key);
                o.i16(value);
            }
        }
    };
    put_travel(hood.travel);
    // The Sims made in Create-A-Sim, then their families (name, house, money, members). Not the Sims
    // of the families brought in from family files (12, below): their names, bios and bodystrings
    // are the files', read again on loading (world/hood_import.h), so the save, written every game
    // hour, grows by their neighbours' records alone (the six families' 28 Sims: 8 KB, not 26).
    auto brought_in = [&](uint32_t guid) {
        for (const FamilyImport &f : hood.imports)
            for (const FamilyImport::Member &m : f.members)
                if (m.guid == guid)
                    return true;
        return false;
    };
    uint32_t made_saved = 0;
    for (const MadeSim &m : hood.made)
        made_saved += brought_in(m.guid) ? 0 : 1;
    o.u32(made_saved);
    for (const MadeSim &m : hood.made) {
        if (brought_in(m.guid))
            continue;
        o.u32(m.guid);
        o.i16(m.neighbor);
        o.str(m.name);
        o.str(m.bio);
        o.u32(uint32_t(m.body.size()));
        for (const std::string &b : m.body)
            o.str(b);
        o.shorts(m.person_data.data(), m.person_data.size());
        o.u32(m.template_guid);   // (7: a pet's template dog or cat; 0 the template person)
    }
    uint32_t made_families = 0;
    for (const Family &f : hood.families)
        made_families += f.made ? 1 : 0;
    o.u32(made_families);
    for (const Family &f : hood.families) {
        if (!f.made)
            continue;
        o.i16(f.id);
        o.str(f.name);
        o.i32(f.house);
        o.i32(f.number);
        o.i32(f.budget);
        o.i32(f.net_worth);
        o.u32(uint32_t(f.members.size()));
        for (uint32_t guid : f.members)
            o.u32(guid);
    }
    o.u32(uint32_t(hood.type_attributes.size()));
    for (const auto &[guid, attrs] : hood.type_attributes) {
        o.u32(guid);
        o.shorts(attrs.data(), attrs.size());
    }
    o.u32(uint32_t(hood.bulldozed.size()));   // 5
    for (int house : hood.bulldozed)
        o.i32(house);
    o.u32(uint32_t(hood.zoning.size()));   // 6
    for (const auto &[house, zone] : hood.zoning) {
        o.i32(house);
        o.i32(zone);
    }
    o.u32(uint32_t(hood.lot_values.size()));   // 10
    for (const auto &[house, values] : hood.lot_values) {
        o.i32(house);
        o.i32(values.first);
        o.i32(values.second);
    }
    o.u32(uint32_t(hood.lot_texts.size()));   // 11
    for (const auto &[house, texts] : hood.lot_texts) {
        o.i32(house);
        o.str(texts.first);
        o.str(texts.second);
    }
    // 12: the family files brought in (each one's name is the mark: never twice), the family and
    // house each got and its Sims' GUIDs, the file's and ours. The Sims and families themselves
    // are made ones, above.
    o.u32(uint32_t(hood.imports.size()));
    for (const FamilyImport &f : hood.imports) {
        o.str(f.file);
        o.i16(f.family);
        o.i32(f.house);
        o.u32(uint32_t(f.members.size()));
        for (const FamilyImport::Member &m : f.members) {
            o.i16(m.old_id);
            o.u32(m.old_guid);
            o.u32(m.guid);
            o.i16(m.neighbor);
        }
    }
    // 13: the townies made here: each one's name, body and head (their made Sims are built from
    // these on loading; their families are made ones, their records among the imports above).
    o.u32(uint32_t(hood.townies.size()));
    for (const TownieLook &t : hood.townies) {
        o.u32(t.guid);
        o.i16(t.neighbor);
        o.str(t.name);
        o.str(t.body_suit);
        o.str(t.body_texture);
        o.str(t.head_suit);
        o.str(t.head_texture);
        o.str(t.undies);
        o.u32(uint32_t(t.child) | uint32_t(t.female) << 8 | uint32_t(t.tone) << 16);
    }
    // 14: Ad hoc Share (world/share.h): the families' and Sims' tags, and the lots that arrived and
    // haven't been saved here yet (whose Sims are swapped as their save loads).
    o.u32(uint32_t(hood.family_tags.size()));
    for (const auto &[family, tag] : hood.family_tags) {
        o.i16(family);
        o.u64(tag);
    }
    o.u32(uint32_t(hood.share_tags.size()));
    for (const auto &[guid, tag] : hood.share_tags) {
        o.u32(guid);
        o.u64(tag);
    }
    o.u32(uint32_t(hood.arrivals.size()));
    for (const ShareArrival &a : hood.arrivals) {
        o.i32(a.house);
        o.u32(a.save_hash);
        o.i16(a.family);
        o.u32(uint32_t(a.members.size()));
        for (const ShareArrival::Member &m : a.members) {
            o.u32(m.old_guid);
            o.i16(m.old_neighbor);
            o.u32(m.guid);
            o.i16(m.neighbor);
        }
        o.u32(uint32_t(a.neighbors.size()));
        for (const auto &[theirs, ours] : a.neighbors) {
            o.i16(theirs);
            o.i16(ours);
        }
    }
    o.u32(uint32_t(hood.arrived_lots.size()));
    for (int house : hood.arrived_lots)
        o.i32(house);
    {   // 16
        uint32_t with_spells = 0;
        for (const Family &f : hood.families)
            with_spells += std::any_of(std::begin(f.spells), std::end(f.spells), [](int16_t v) { return v != 0; }) ? 1 : 0;
        o.u32(with_spells);
        for (const Family &f : hood.families)
            if (std::any_of(std::begin(f.spells), std::end(f.spells), [](int16_t v) { return v != 0; })) {
                o.i16(f.id);
                for (int16_t v : f.spells)
                    o.i16(v);
            }
    }
    o.u32(uint32_t(hood.families.size()));   // 17
    for (const Family &f : hood.families) {
        o.i16(f.id);
        o.i32(f.flags);
    }
    o.u32(uint32_t(hood.vacations.size()));   // 18
    for (const auto &[id, t] : hood.vacations) {
        o.i16(id);
        put_travel(t);
    }
    // The records added for installed kinds of person the neighbourhood's file has none of (vm.cpp
    // add_kind_record): the list above has their data by id, as everyone's; what they are, here.   // 19
    uint32_t kinds = 0;
    for (const Neighbor &n : hood.neighbors)
        kinds += n.kind_added ? 1 : 0;
    o.u32(kinds);
    for (const Neighbor &n : hood.neighbors)
        if (n.kind_added) {
            o.i16(n.id);
            o.u32(n.guid);
            o.str(n.name);
        }
    return true;
}

bool load_hood(Neighborhood &hood, const uint8_t *data, size_t size, std::string &error)
{
    In in{ data, size };
    const uint32_t magic = in.u32(), version = in.u32();
    if (magic != kHoodMagic || version < 1 || version > kHoodVersion) {
        error = "not a neighbourhood save of this version";
        return false;
    }
    Neighborhood h = hood;   // all or nothing
    // (Records added for installed kinds before this save was read, a house loaded first: taken away, so
    // that none stands on an id the save has for someone else. The save's own come back below (19) under
    // the ids it gave them, and the next house's load adds what is still missing, past them all.)
    h.neighbors.erase(std::remove_if(h.neighbors.begin(), h.neighbors.end(), [](const Neighbor &n) { return n.kind_added; }),
                      h.neighbors.end());
    // (The made Sims come after the families in the save, but their neighbours' saved data
    // goes on them: read those last, from a list kept aside.)
    std::vector<std::tuple<int16_t, std::vector<int16_t>, std::map<int, std::vector<int16_t>>, std::vector<Token>>> unplaced;
    std::vector<std::pair<int16_t, std::pair<int32_t, std::vector<uint32_t>>>> unplaced_families;
    std::map<int16_t, std::vector<std::string>> bodies;   // changed bodystrings, by neighbour (version 8)
    for (uint32_t n = in.u32(); in.ok && n--;) {
        const int16_t id = in.i16();
        if (in.ok)   // (whether or not that Sim is known now: one a lot's game made is in its lot's save)
            h.saved_neighbor_top = std::max(h.saved_neighbor_top, id);
        std::vector<int16_t> person = in.shorts(1024);
        std::map<int, std::vector<int16_t>> rels;
        for (uint32_t r = in.u32(); in.ok && r--;) {
            const int32_t other = in.i32();
            rels[other] = in.shorts(64);
        }
        std::vector<Token> toks;
        if (version >= 7)
            for (uint32_t k = in.u32(); in.ok && k--;) {
                Token tk;
                tk.kind = in.u8();
                tk.guid = in.u32();
                tk.count = version >= 9 ? in.i16() : int16_t(1);
                toks.push_back(tk);
            }
        if (version >= 8) {
            std::vector<std::string> body;
            for (uint32_t b = in.u32(); in.ok && b-- && body.size() < 64;)
                body.push_back(in.str());
            if (!body.empty())
                bodies[id] = std::move(body);
        }
        if (Neighbor *nb = h.by_id(id)) {
            nb->person_data = std::move(person);
            nb->relationships = std::move(rels);
            nb->tokens = std::move(toks);
        } else {
            unplaced.emplace_back(id, std::move(person), std::move(rels), std::move(toks));
        }
    }
    for (uint32_t n = in.u32(); in.ok && n--;) {
        const int16_t id = in.i16();
        const int32_t budget = in.i32();
        std::vector<uint32_t> members;
        for (uint32_t m = in.u32(); in.ok && m-- && members.size() < 64;)
            members.push_back(in.u32());
        const int32_t house = version >= 4 ? in.i32() : -1;
        if (Family *f = h.family_by_id(id)) {
            f->budget = budget;
            f->members = std::move(members);
            if (house >= 0)
                f->house = house;
        } else {
            unplaced_families.push_back({ id, { budget, std::move(members) } });
        }
    }
    auto get_travel = [&](Travel &t) {
        t = Travel();
        t.family = in.i16();
        t.sim_guid = in.u32();
        t.transit = in.i16();
        t.from_house = in.i32();
        t.to_house = in.i32();
        for (uint32_t n = in.u32(); in.ok && n-- && t.sim_data.size() < 1024;) {
            auto &values = t.sim_data[in.i16()];
            for (uint32_t k = in.u32(); in.ok && k-- && values.size() < 64;) {
                const int32_t key = in.i32();
                values[key] = in.i16();
            }
        }
    };
    get_travel(h.travel);
    if (version >= 2) {
        for (uint32_t n = in.u32(); in.ok && n-- && h.made.size() < 4096;) {
            MadeSim m;
            m.guid = in.u32();
            m.neighbor = in.i16();
            m.name = in.str();
            m.bio = in.str();
            for (uint32_t b = in.u32(); in.ok && b-- && m.body.size() < 64;)
                m.body.push_back(in.str());
            m.person_data = in.shorts(1024);
            give_made_defaults(m.person_data, &m.body);
            if (version >= 7)
                m.template_guid = in.u32();
            if (!std::any_of(h.made.begin(), h.made.end(), [&](const MadeSim &k) { return k.guid == m.guid; }))
                h.made.push_back(std::move(m));
        }
        for (uint32_t n = in.u32(); in.ok && n-- && h.families.size() < 4096;) {
            Family f;
            f.made = true;
            f.id = in.i16();
            f.name = in.str();
            f.house = in.i32();
            f.number = in.i32();
            f.budget = in.i32();
            f.net_worth = in.i32();
            for (uint32_t m = in.u32(); in.ok && m-- && f.members.size() < 64;)
                f.members.push_back(in.u32());
            if (Family *known = h.family_by_id(f.id))
                *known = std::move(f);
            else
                h.families.push_back(std::move(f));
        }
    }
    if (version >= 3)
        for (uint32_t n = in.u32(); in.ok && n-- && n < 4096;) {
            const uint32_t guid = in.u32();
            h.type_attributes[guid] = in.shorts(4096);
        }
    if (version >= 5) {
        h.bulldozed.clear();
        for (uint32_t n = in.u32(); in.ok && n-- && h.bulldozed.size() < 1024;)
            h.bulldozed.insert(in.i32());
    }
    if (version >= 6)
        for (uint32_t n = in.u32(); in.ok && n-- && n < 1024;) {
            const int32_t house = in.i32();
            h.zoning[house] = in.i32();
        }
    if (version >= 10)
        for (uint32_t n = in.u32(); in.ok && n-- && h.lot_values.size() < 1024;) {
            const int32_t house = in.i32(), objects = in.i32();
            h.lot_values[house] = { objects, in.i32() };
        }
    if (version >= 11)
        for (uint32_t n = in.u32(); in.ok && n-- && h.lot_texts.size() < 1024;) {
            const int32_t house = in.i32();
            std::string name = in.str();
            std::string desc = in.str();
            if (!name.empty())
                h.lot_names[house] = name;
            if (!desc.empty())
                h.lot_descs[house] = desc;
            h.lot_texts[house] = { std::move(name), std::move(desc) };
        }
    if (version >= 12) {
        h.imports.clear();
        for (uint32_t n = in.u32(); in.ok && n-- && h.imports.size() < 256;) {
            FamilyImport f;
            f.file = in.str();
            f.family = in.i16();
            f.house = in.i32();
            for (uint32_t m = in.u32(); in.ok && m-- && f.members.size() < 64;) {
                FamilyImport::Member member;
                member.old_id = in.i16();
                member.old_guid = in.u32();
                member.guid = in.u32();
                member.neighbor = in.i16();
                f.members.push_back(member);
            }
            h.imports.push_back(std::move(f));
        }
    }
    if (version >= 13) {
        h.townies.clear();
        for (uint32_t n = in.u32(); in.ok && n-- && h.townies.size() < 1024;) {
            TownieLook t;
            t.guid = in.u32();
            t.neighbor = in.i16();
            t.name = in.str();
            t.body_suit = in.str();
            t.body_texture = in.str();
            t.head_suit = in.str();
            t.head_texture = in.str();
            t.undies = in.str();
            const uint32_t kind = in.u32();
            t.child = uint8_t(kind & 0xff);
            t.female = uint8_t(kind >> 8 & 0xff);
            t.tone = uint8_t(kind >> 16 & 0xff);
            h.townies.push_back(std::move(t));
        }
    }
    if (version >= 14) {
        h.family_tags.clear();
        h.share_tags.clear();
        h.arrivals.clear();
        for (uint32_t n = in.u32(); in.ok && n-- && h.family_tags.size() < 4096;) {
            const int16_t family = in.i16();
            h.family_tags[family] = in.u64();
        }
        for (uint32_t n = in.u32(); in.ok && n-- && h.share_tags.size() < 4096;) {
            const uint32_t guid = in.u32();
            h.share_tags[guid] = in.u64();
        }
        for (uint32_t n = in.u32(); in.ok && n-- && h.arrivals.size() < 1024;) {
            ShareArrival a;
            a.house = in.i32();
            a.save_hash = in.u32();
            a.family = in.i16();
            for (uint32_t m = in.u32(); in.ok && m-- && a.members.size() < 64;) {
                ShareArrival::Member member;
                member.old_guid = in.u32();
                member.old_neighbor = in.i16();
                member.guid = in.u32();
                member.neighbor = in.i16();
                a.members.push_back(member);
            }
            if (version >= 15)
                for (uint32_t m = in.u32(); in.ok && m-- && a.neighbors.size() < 1024;) {
                    const int16_t theirs = in.i16();
                    a.neighbors.push_back({ theirs, in.i16() });
                }
            h.arrivals.push_back(std::move(a));
        }
        h.arrived_lots.clear();
        for (uint32_t n = in.u32(); in.ok && n-- && h.arrived_lots.size() < 1024;)
            h.arrived_lots.insert(in.i32());
    }
    if (version >= 16)
        for (uint32_t n = in.u32(), k = 0; in.ok && n-- && k++ < 4096;) {
            const int16_t id = in.i16();
            int16_t spells[6];
            for (int16_t &v : spells)
                v = in.i16();
            if (Family *f = in.ok ? h.family_by_id(id) : nullptr)
                std::copy(std::begin(spells), std::end(spells), std::begin(f->spells));
        }
    if (version >= 17)
        for (uint32_t n = in.u32(), k = 0; in.ok && n-- && k++ < 4096;) {
            const int16_t id = in.i16();
            const int32_t flags = in.i32();
            if (Family *f = in.ok ? h.family_by_id(id) : nullptr)
                f->flags = flags;
        }
    h.vacations.clear();
    if (version >= 18)
        for (uint32_t n = in.u32(), k = 0; in.ok && n-- && k++ < 64;) {
            const int16_t id = in.i16();
            Travel t;
            get_travel(t);
            if (in.ok && id)
                h.vacations[id] = std::move(t);
        }
    // The records added for installed kinds of person (19): back under the ids they were given, their
    // data (kept aside above: the file has no record of that id) laid on them below. One whose kind
    // has a record by now, or whose id something else has, is left out: nothing there is written over
    // (the kind without a record is given a new one at the next house's load).
    std::vector<Neighbor> kinds;
    if (version >= 19)
        for (uint32_t n = in.u32(); in.ok && n-- && kinds.size() < 4096;) {
            Neighbor nb;
            nb.id = in.i16();
            nb.guid = in.u32();
            nb.name = in.str();
            nb.kind_added = true;
            kinds.push_back(std::move(nb));
        }
    if (!in.ok) {
        error = "the neighbourhood save is cut short";
        return false;
    }
    if (TS_ENV("TS_KIND_RECORDS_OLD"))   // (none, as before the records were added: vm.cpp add_kind_record)
        kinds.clear();
    for (Neighbor &nb : kinds) {
        if (h.by_id(nb.id) || h.by_guid(nb.guid)) {
            std::printf("neighbourhood save: the record added for the kind %08x (%s) is not put back at %d: %s\n", unsigned(nb.guid),
                        nb.name.c_str(), int(nb.id), h.by_guid(nb.guid) ? "the kind has a record" : "the id is another's");
            continue;
        }
        h.neighbors.push_back(std::move(nb));
    }
    // The made Sims as neighbours (their person data and relationships, from the save's
    // neighbour list); the made families' money and members as saved.
    for (const MadeSim &m : h.made)
        if (!h.by_id(m.neighbor)) {
            Neighbor nb;
            nb.id = m.neighbor;
            nb.guid = m.guid;
            nb.name = m.name;
            nb.person_data = m.person_data;
            h.neighbors.push_back(std::move(nb));
        }
    // And the Sims of the families brought in from family files: made Sims the save leaves out
    // (their made parts come from the files once loaded: world/hood_import.h), neighbours here for
    // their saved data.
    for (const FamilyImport &f : h.imports)
        for (const FamilyImport::Member &m : f.members)
            if (m.neighbor != 0 && !h.by_id(m.neighbor)) {
                Neighbor nb;
                nb.id = m.neighbor;
                nb.guid = m.guid;
                h.neighbors.push_back(std::move(nb));
            }
    std::sort(h.neighbors.begin(), h.neighbors.end(), [](auto &a, auto &b) { return a.id < b.id; });
    for (auto &[id, person, rels, toks] : unplaced)
        if (Neighbor *nb = h.by_id(id)) {
            nb->person_data = std::move(person);
            nb->relationships = std::move(rels);
            nb->tokens = std::move(toks);
        }
    for (Neighbor &nb : h.neighbors)   // records saved before 2026-11-18: a lot's own marks kept in them (Vm::store_people)
        clear_lot_marks(nb.person_data);
    // Records saved while a family's Sims had each other's (Neighborhood::mixed_up_with): put right.
    // TS_MIXED_UP_KEPT=1: left as saved.
    if (!TS_ENV("TS_MIXED_UP_KEPT")) {
        int mended = 0;
        for (Neighbor &nb : h.neighbors)
            if (const Neighbor *other = h.mixed_up_with(nb.guid, nb.person_data.data(), nb.person_data.size())) {
                Neighborhood::put_right(nb.person_data.data(), nb.person_data.size(), h.file_person_data[other->id],
                                        h.file_person_data[nb.id]);
                mended++;
            }
        if (mended)
            std::printf("neighbourhood save: %d Sims' records were another's of their family (the lot's Sims matched by name in another language): put right\n", mended);
    }
    // Sims who ran a clerk's start on themselves (Neighborhood::undo_clerk_start): their traits and sex back.
    // TS_CLERK_START_KEPT=1: left as saved.
    if (!TS_ENV("TS_CLERK_START_KEPT"))
        for (Neighbor &nb : h.neighbors)
            if (h.undo_clerk_start(nb.guid, nb.person_data.data(), nb.person_data.size()))
                std::printf("neighbourhood save: %s had a shop clerk's start (every trait at 1000): their own traits back\n", nb.name.c_str());
    for (Neighbor &nb : h.neighbors)   // made Sims saved before their autonomy level (and skin number) was set
        if (is_made_guid(nb.guid)) {
            const std::vector<std::string> *body = nullptr;
            for (const MadeSim &k : h.made)
                if (k.guid == nb.guid)
                    body = &k.body;
            give_made_defaults(nb.person_data, body);
        }
    for (auto &[id, body] : bodies)
        if (Neighbor *nb = h.by_id(id))
            nb->body = std::move(body);
    for (auto &[id, money] : unplaced_families)
        if (Family *f = h.family_by_id(id)) {
            f->budget = money.first;
            f->members = std::move(money.second);
        }
    for (const FamilyImport &f : h.imports)   // (their houses' files and the GUIDs' aliases: world/hood_import.h, on loading)
        if (Family *family = h.family_by_id(f.family); family && family->made)
            family->imported = true;
    hood = std::move(h);
    if (std::getenv("TS_LIST_TOKENS"))   // debug: the neighbours' inventories as saved
        for (const Neighbor &n : hood.neighbors)
            for (const Token &t : n.tokens)
                std::printf("hood token of %d %s: kind %d guid %08x count %d\n", int(n.id), n.name.c_str(), int(t.kind),
                            unsigned(t.guid), int(t.count));
    return true;
}

uint32_t share_hash(const uint8_t *data, size_t size)
{
    uint32_t h = 2166136261u;   // FNV-1a
    for (size_t i = 0; i < size; i++)
        h = (h ^ data[i]) * 16777619u;
    return h;
}

bool read_save_characters(const uint8_t *data, size_t size, std::vector<MadeSim> &out)
{
    In in{ data, size };
    const uint32_t magic = in.u32(), version = in.u32();
    if (magic != kMagic || version < 4 || version > kVersion)
        return false;
    in.u32();   // ticks
    in.u32();   // random
    for (int i = 0; i < 6; i++)
        in.i32();   // the clock
    in.shorts(4096);   // globals
    in.i16();   // the selected Sim
    in.i32();   // money
    for (uint32_t n = in.u32(); in.ok && n--;) {
        in.u32();
        in.shorts(4096);   // type attributes
    }
    for (uint32_t n = in.u32(); in.ok && n-- && out.size() < 256;) {
        MadeSim m;
        m.guid = in.u32();
        m.neighbor = in.i16();
        m.name = in.str();
        for (uint32_t b = in.u32(); in.ok && b-- && m.body.size() < 64;)
            m.body.push_back(in.str());
        m.person_data = in.shorts(1024);
        if (version >= 13)
            m.template_guid = in.u32();
        if (in.ok)
            out.push_back(std::move(m));
    }
    return in.ok;
}

// A save read as far as its objects, only for what each one is (load_state's own reading, the
// same fields in the same order, nothing made).
int ghost_attribute(Content &content, const ObjectInfo &info)
{
    const LoadedIff *f = content.load(info.ref);
    if (!f)
        return -1;
    for (const IffChunk &c : f->iff.chunks)
        if (std::strcmp(c.type, "BHAV") == 0 && c.label == "set ghost neighbor id")
            return 1;
    return -1;
}

bool read_save_kinds(const uint8_t *data, size_t size, std::vector<uint32_t> &out, std::vector<std::string> *styles,
                     std::vector<std::pair<uint32_t, std::vector<int16_t>>> *objects)
{
    In in{ data, size };
    const uint32_t magic = in.u32(), version = in.u32();
    if (magic != kMagic || version < 1 || version > kVersion)
        return false;
    in.u32();   // ticks
    in.u32();   // random
    for (int i = 0; i < 6; i++)
        in.i32();   // the clock
    in.shorts(4096);   // globals
    in.i16();   // the selected Sim
    in.i32();   // money
    for (uint32_t n = in.u32(); in.ok && n--;) {
        in.u32();
        in.shorts(4096);   // type attributes
    }
    if (version >= 4)
        for (uint32_t n = in.u32(); in.ok && n--;) {   // characters made on the lot
            in.u32();
            in.i16();
            in.str();
            for (uint32_t b = in.u32(); in.ok && b--;)
                in.str();
            in.shorts(1024);
            if (version >= 13)
                in.u32();
        }
    for (uint32_t n = in.u32(); in.ok && n--;) {   // the neighbourhood's people
        in.i16();
        in.shorts(1024);
        for (uint32_t r = in.u32(); in.ok && r--;) {
            in.i32();
            in.shorts(64);
        }
        if (version >= 13)
            for (uint32_t k = in.u32(); in.ok && k--;) {
                in.u8();
                in.u32();
                if (version >= 15)
                    in.i16();
            }
        if (version >= 14)
            for (uint32_t b = in.u32(); in.ok && b--;)
                in.str();
    }
    for (uint32_t n = in.u32(); in.ok && n--;) {   // the objects
        in.u16();
        const uint32_t guid = in.u32();
        in.i16();
        in.i16();
        in.u8();
        in.u8();
        in.u16();
        in.i16();
        in.shorts(kObjectDataSize);
        std::vector<int16_t> attributes = in.shorts(4096);
        in.u64();
        in.shorts(4096);
        for (uint32_t g = in.u32(); in.ok && g--;)
            in.u16();
        if (version >= 17) {
            in.u64();
            in.u64();
        }
        const bool person = in.u8() != 0;
        if (person) {
            in.shorts(1024);
            in.shorts(64);
            if (version >= 11) {
                for (uint32_t c = in.u32(); in.ok && c--;) {
                    in.i16();
                    in.i16();
                    in.i16();
                    in.f64();
                }
            } else {
                for (int i = 0; i < 16; i++) {
                    in.i16();
                    in.i16();
                    in.f64();
                }
            }
            for (uint32_t r = in.u32(); in.ok && r--;) {
                in.u16();
                in.shorts(64);
            }
        }
        if (!person && version >= 9)
            for (uint32_t r = in.u32(); in.ok && r--;) {
                in.u16();
                in.shorts(64);
            }
        if (version >= 12)
            in.str();
        if (in.ok && !person) {
            out.push_back(guid);
            if (objects)
                objects->push_back({ guid, std::move(attributes) });
        }
    }
    if (!styles || !in.ok)
        return in.ok;
    // On to the house as build mode left it (after what was bought and the families).
    if (version >= 2)
        for (uint32_t n = in.u32(); in.ok && n--;) {
            in.u16();
            in.i32();
            in.i32();
        }
    if (version >= 3) {
        for (uint32_t n = in.u32(); in.ok && n--;) {
            in.i16();
            for (uint32_t m = in.u32(); in.ok && m--;)
                in.u32();
        }
        in.u8();
    }
    if (version >= 5 && in.ok && in.u8())
        for (int list = 0; list < 2; list++)
            for (uint32_t n = in.u32(); in.ok && n-- && styles->size() < 512;) {
                styles->push_back(in.str());
                in.u8();
            }
    return in.ok;
}

bool load_state(Vm &vm, const uint8_t *data, size_t size, std::string &error, bool apply_hood, bool fresh)
{
    In in{ data, size };
    const uint32_t magic = in.u32(), version = in.u32();
    if (magic != kMagic || version < 1 || version > kVersion) {
        error = "not a save of this version";
        return false;
    }
    // A lot that arrived from another console (world/share.h) and hasn't been saved here yet: the
    // save is the sender's. Its people are the sender's neighbourhood's, not ours (never applied),
    // the family that came with it are the Sims made for them here, and the sender's other
    // neighbours on the lot (visitors) are left out. TS_SHARE_SWAP_OFF=1: loaded as any save.
    const ShareArrival *arrival = nullptr;
    if (vm.hood && !vm.hood->arrivals.empty() && !std::getenv("TS_SHARE_SWAP_OFF")) {
        const uint32_t hash = share_hash(data, size);
        for (const ShareArrival &a : vm.hood->arrivals)
            if (a.house == vm.house && a.save_hash == hash)
                arrival = &a;
    }
    auto arrived = [&](uint32_t guid) -> const ShareArrival::Member * {
        if (arrival)
            for (const ShareArrival::Member &m : arrival->members)
                if (m.old_guid == guid)
                    return &m;
        return nullptr;
    };
    if (arrival) {
        apply_hood = false;
        std::printf("share: house %d's save is the one that arrived: %d Sims of family %d swapped for ours\n", vm.house,
                    int(arrival->members.size()), int(arrival->family));
    }
    vm.entities.clear();
    vm.object_order.clear();
    vm.head_key = vm.tail_key = 0;
    vm.next_seq = 0;
    vm.ticks = in.u32();
    vm.random_state = in.u32();
    vm.clock.fraction = in.i32();
    vm.clock.minutes = in.i32();
    vm.clock.hours = in.i32();
    vm.clock.day = in.i32();
    vm.clock.month = in.i32();
    vm.clock.year = in.i32();
    const std::vector<int16_t> globals = in.shorts(vm.globals.size());
    std::copy(globals.begin(), globals.end(), vm.globals.begin());
    if (vm.globals.size() > 26)   // saves before 2026-10-28 kept our wrong Quick Tips value there (vm.h)
        vm.globals[26] = 0;
    vm.globals[17] = vm.globals[19] = 0;   // live play's, as the exe (Vm::load: saves before 2026-11-03 kept 4 and 3)
    vm.set_family_global();   // the family on the lot, as the exe sets it at every lot load
    vm.selected_id = in.i16();
    const int32_t budget = in.i32();
    if (Family *fam = vm.family()) {
        if (apply_hood)   // else the neighbourhood save has the family's money
            fam->budget = budget;
    } else {
        vm.loose_budget = budget;
    }
    // The lot's copy of the type attributes: the neighbourhood's own (its save) wins, unless
    // there is none.
    std::map<uint32_t, std::vector<int16_t>> type_attributes;
    for (uint32_t n = in.u32(); in.ok && n--;) {
        const uint32_t guid = in.u32();
        type_attributes[guid] = in.shorts(4096);
    }
    if (!vm.hood)
        vm.own_type_attributes = std::move(type_attributes);
    else if (apply_hood)
        for (auto &[guid, attrs] : type_attributes)
            vm.hood->type_attributes[guid] = std::move(attrs);
    vm.made_characters.clear();
    if (version >= 4)
        for (uint32_t n = in.u32(); in.ok && n--;) {
            Vm::MadeCharacter m;
            m.guid = in.u32();
            m.neighbor = in.i16();
            m.name = in.str();
            for (uint32_t b = in.u32(); in.ok && b-- && m.body.size() < 64;)
                m.body.push_back(in.str());
            m.person_data = in.shorts(1024);
            if (version >= 13)
                m.template_guid = in.u32();
            if (arrival)   // (the sender's: those of the family are made Sims of the neighbourhood here)
                continue;
            if (in.ok && vm.register_made(m))
                vm.made_characters.push_back(std::move(m));
        }
    for (uint32_t n = in.u32(); in.ok && n--;) {
        const int16_t id = in.i16();
        std::vector<int16_t> person = in.shorts(1024);
        std::map<int, std::vector<int16_t>> rels;
        for (uint32_t r = in.u32(); in.ok && r--;) {
            const int32_t other = in.i32();
            rels[other] = in.shorts(64);
        }
        std::vector<Token> toks;
        if (version >= 13)
            for (uint32_t k = in.u32(); in.ok && k--;) {
                Token tk;
                tk.kind = in.u8();
                tk.guid = in.u32();
                tk.count = version >= 15 ? in.i16() : int16_t(1);
                toks.push_back(tk);
            }
        std::vector<std::string> body;
        if (version >= 14)
            for (uint32_t b = in.u32(); in.ok && b-- && body.size() < 64;)
                body.push_back(in.str());
        if (vm.hood && apply_hood)
            if (Neighbor *nb = vm.hood->by_id(id)) {
                nb->person_data = std::move(person);
                nb->relationships = std::move(rels);
                nb->tokens = std::move(toks);
                if (!body.empty()) {
                    vm.content.set_body_strings(nb->guid, body);
                    nb->body = std::move(body);
                }
            }
    }
    struct Pending {
        Entity *e;
        uint16_t container;
        int16_t slot;
        std::vector<uint16_t> group;
    };
    std::vector<Pending> pending;
    // Saves before 18 hold the lot file's dynamic sprites as ours read them then, 16 a file entry
    // (entry i at bit 16 i; lot.cpp): an object still as its file had it gets the file's as read now;
    // any other, its bits 16, 32 and 48 go back to 1, 2 and 3 (what the game's code set stays).
    std::unordered_map<uint16_t, const LotObject *> file_objects;
    static const bool dyn_bits_old = std::getenv("TS_DYN_BITS_OLD") != nullptr;
    if (version < 18 && !dyn_bits_old)
        for (const LotObject &lo : vm.lot.objects)
            file_objects[lo.id] = &lo;
    auto mend_dynamic = [&](uint16_t id, uint32_t guid, uint64_t bits) {
        if (version >= 18 || dyn_bits_old)
            return bits;
        if (auto it = file_objects.find(id); it != file_objects.end() && it->second->guid == guid &&
                                             it->second->dynamic_sprites_old == bits)
            return it->second->dynamic_sprites;
        uint64_t out = bits & ~((uint64_t(1) << 16) | (uint64_t(1) << 32) | (uint64_t(1) << 48));
        for (int i = 1; i < 4; i++)
            if ((bits >> (16 * i)) & 1)
                out |= uint64_t(1) << i;
        return out;
    };
    for (uint32_t n = in.u32(); in.ok && n--;) {
        const uint16_t id = in.u16();
        uint32_t guid = in.u32();
        const ShareArrival::Member *member = arrived(guid);   // one of the family that arrived with the lot
        if (member)
            guid = member->guid;
        const int16_t x16 = in.i16(), y16 = in.i16();
        const int level = in.u8(), direction = in.u8();
        Pending p{ nullptr, in.u16(), in.i16(), {} };
        const std::vector<int16_t> objdata = in.shorts(kObjectDataSize);
        std::vector<int16_t> attributes = in.shorts(4096);
        const uint64_t dynamic = in.u64();
        const std::vector<int16_t> list = in.shorts(4096);
        // Every part's id the writer put down is read, however many: the reader used to stop at 64 and read the
        // rest of the list as what follows it, so a save holding a many-tile object of more than 64 parts was "cut
        // short" and never loaded (Studio Town's sets: the sound stage on 82 and 83 is 81 parts, the runway on 86
        // and 89 is 77; found 2026-12-08 on the owner's console, once the lot clear kept them). A count past
        // kMaxGroupRead is no list ours writes: the save is refused, as any other misread. TS_SAVE_GROUP_CAP_OLD=1:
        // stops at 64, as before.
        static const bool group_cap_old = std::getenv("TS_SAVE_GROUP_CAP_OLD") != nullptr;
        static const bool parts_over_64_log = std::getenv("TS_SAVE_READ_LOG") != nullptr;
        if (group_cap_old) {
            for (uint32_t g = in.u32(); in.ok && g-- && p.group.size() < 64;)
                p.group.push_back(in.u16());
        } else {
            constexpr uint32_t kMaxGroupRead = 4096;
            const uint32_t parts = in.u32();
            if (parts > kMaxGroupRead)
                in.ok = false;
            for (uint32_t g = 0; in.ok && g < parts; g++)
                p.group.push_back(in.u16());
        }
        if (parts_over_64_log && p.group.size() > 64)   // debug: the lists the old reader stopped short in
            std::printf("save read: #%d (GUID %08x) lists %d parts, the list ending at byte %d\n", int(id), unsigned(guid),
                        int(p.group.size()), int(in.at));
        int64_t list_key = 0;
        uint64_t seq = 0;
        if (version >= 17) {
            list_key = int64_t(in.u64());
            seq = in.u64();
        }
        const bool person = in.u8() != 0;
        const ObjectInfo *info = vm.content.object(guid);
        Entity *e = info ? vm.create(*info, -1, -1, 0, direction, id) : nullptr;
        if (e && version >= 17)
            vm.set_list_place(*e, list_key, seq);   // (older saves: the order they were written in, at the tail)
        vm.loading_pause();
        if (e) {
            e->x16 = x16;
            e->y16 = y16;
            e->level = int8_t(level);
            std::copy(objdata.begin(), objdata.end(), e->data.begin());
            e->attributes = std::move(attributes);
            e->dynamic_sprites = mend_dynamic(id, guid, dynamic);
            e->list.assign(list.begin(), list.end());
        }
        if (person) {
            const std::vector<int16_t> pd = in.shorts(1024);
            const std::vector<int16_t> motives = in.shorts(64);
            std::vector<Entity::MotiveChange> changes;
            if (version >= 11) {
                for (uint32_t n = in.u32(); in.ok && n-- && changes.size() < 256;) {
                    Entity::MotiveChange c;
                    c.motive = int8_t(in.i16());
                    c.per_hour = in.i16();
                    c.max = in.i16();
                    c.fraction = in.f64();
                    changes.push_back(c);
                }
            } else {   // one a motive, in the 16 motives' order
                for (int i = 0; i < 16; i++) {
                    Entity::MotiveChange c;
                    c.motive = int8_t(i);
                    c.per_hour = in.i16();
                    c.max = in.i16();
                    c.fraction = in.f64();
                    if (c.per_hour != 0)
                        changes.push_back(c);
                }
            }
            std::map<uint16_t, std::vector<int16_t>> rels;
            for (uint32_t r = in.u32(); in.ok && r--;) {
                const uint16_t other = in.u16();
                rels[other] = in.shorts(64);
            }
            if (e) {
                std::copy(pd.begin(), pd.begin() + std::min(pd.size(), e->person_data.size()), e->person_data.begin());
                if (arrival && member) {
                    e->person_data[31] = member->neighbor;
                    e->person_data[61] = arrival->family;
                } else if (arrival && e->person_data[31] != 0) {
                    // Another of the sender's neighbours. One both consoles have and no family's (the
                    // maid at work, the gardener: the game's own NPCs) stays, as ours; a visitor from
                    // one of the sender's families is not here.
                    const Neighbor *ours = vm.hood->by_guid(guid);
                    if (ours && !vm.hood->in_a_family(guid)) {
                        e->person_data[31] = ours->id;
                    } else {
                        std::printf("share: %s (the sender's neighbour %d) left out\n", e->info ? e->info->label.c_str() : "?",
                                    int(e->person_data[31]));
                        e->person_data[31] = 0;
                        e->dead = true;
                        e->x16 = e->y16 = -1;
                        e = nullptr;
                    }
                }
            }
            if (e && e->person)
                body_person_data(vm.content, *e, true);   // (a lot saved before 2026-11-30: no gender, age or tone)
            // Saved with another's record of their family (Neighborhood::mixed_up_with): put right, the object's
            // own data with it (the lot's file has both Sims' as they started: a person's flags and placement
            // on a pet, a pet's on a person).
            if (e && e->info && e->person && vm.hood && !TS_ENV("TS_CLERK_START_KEPT"))   // (Neighborhood::undo_clerk_start)
                if (vm.hood->undo_clerk_start(e->info->guid, e->person_data.data(), e->person_data.size()))
                    std::printf("lot save: %s had a shop clerk's start (every trait at 1000): their own traits back\n", e->info->label.c_str());
            if (e && e->info && vm.hood && !TS_ENV("TS_MIXED_UP_KEPT"))
                if (const Neighbor *other = vm.hood->mixed_up_with(e->info->guid, e->person_data.data(), e->person_data.size())) {
                    const Neighbor *me = vm.hood->by_guid(e->info->guid);
                    Neighborhood::put_right(e->person_data.data(), e->person_data.size(), vm.hood->file_person_data[other->id],
                                            vm.hood->file_person_data[me->id]);
                    const LotObject *wrong = nullptr, *right = nullptr;
                    for (const LotObject &lo : vm.lot.objects)
                        if (lo.person && !vm.content.object(lo.guid)) {
                            if (resident_has_name(vm.content, other->guid, lo.type_name))
                                wrong = &lo;
                            if (resident_has_name(vm.content, e->info->guid, lo.type_name))
                                right = &lo;
                        }
                    if (wrong && right && wrong != right)
                        for (int i = 0; i < 68; i++) {
                            int16_t &now = e->data[size_t(i)];
                            switch (i) {
                            case VarObjectId: case VarDirection: case VarContainerId: case VarParentId: case VarSlotNumber:
                            case VarSlotCount: case VarRoom: case VarGraphic:
                                break;
                            case VarFlags: case VarFlagField2: case VarPlacementFlags: case VarMovementFlags: {
                                const uint16_t differ = uint16_t(wrong->data[i]) ^ uint16_t(right->data[i]);   // (the bits the two start apart by)
                                now = int16_t((uint16_t(now) & ~differ) | (uint16_t(right->data[i]) & differ));
                                break;
                            }
                            default:
                                if (now == wrong->data[i])
                                    now = right->data[i];
                            }
                        }
                    std::printf("save: #%d %s had the record of %s, of their family: put right%s\n", int(e->id), e->info->label.c_str(),
                                other->name.c_str(), wrong && right && wrong != right ? "" : " (the lot's file hasn't both: the person data only)");
                }
            if (e) {
                if (e->info && is_made_guid(e->info->guid))
                    give_made_defaults(e->person_data, &e->info->body_strings);
                std::copy(motives.begin(), motives.begin() + std::min(motives.size(), e->motives.size()), e->motives.begin());
                e->motive_changes = changes;
                e->relationships = std::move(rels);
            }
        }
        if (!person && version >= 9) {
            std::map<uint16_t, std::vector<int16_t>> rels;
            for (uint32_t r = in.u32(); in.ok && r--;) {
                const uint16_t other = in.u16();
                rels[other] = in.shorts(64);
            }
            if (e)
                e->relationships = std::move(rels);
        } else if (!person && e) {
            // Saves before 9 lost objects' relationships (every call failed: the phone finds the
            // phone line by one): the lot file's, for the same object.
            for (const LotObject &lo : vm.lot.objects)
                if (lo.id == id && lo.guid == guid) {
                    for (const auto &[target, values] : lo.relationships)
                        e->relationships[uint16_t(target)] = values;
                    break;
                }
        }
        if (version >= 12) {   // the name the player gave it
            const std::string given = in.str();
            if (e)
                e->custom_name = given;
        }
        // A Sim whose family no longer has a house (evicted) has moved out: left out.
        if (e && person && vm.hood)
            for (const Family &fam : vm.hood->families)
                if (fam.house == 0 && std::find(fam.members.begin(), fam.members.end(), guid) != fam.members.end()) {
                    e->dead = true;
                    e->x16 = e->y16 = -1;
                    e = nullptr;
                    break;
                }
        p.e = e;
        if (e)
            pending.push_back(std::move(p));
    }
    vm.bought.clear();
    if (version >= 2)
        for (uint32_t n = in.u32(); in.ok && n--;) {
            const uint16_t id = in.u16();
            const int32_t price = in.i32();
            vm.bought[id] = { price, in.i32() };
        }
    if (version >= 3) {
        for (uint32_t n = in.u32(); in.ok && n--;) {
            const int16_t id = in.i16();
            std::vector<uint32_t> members;
            for (uint32_t m = in.u32(); in.ok && m-- && members.size() < 64;)
                members.push_back(in.u32());
            if (vm.hood && apply_hood)
                for (Family &f : vm.hood->families)
                    if (f.id == id)
                        f.members = members;
        }
        vm.build_buy_enabled = in.u8() != 0;
    }
    if (version >= 5 && in.u8()) {   // the house as build mode left it
        for (auto *styles : { &vm.lot.floor_styles, &vm.lot.wall_styles }) {
            styles->clear();
            for (uint32_t n = in.u32(); in.ok && n-- && styles->size() < 256;) {
                StyleEntry s;
                s.name = in.str();
                s.id = in.u8();
                styles->push_back(s);
            }
        }
        const size_t cells = size_t(kLotArraySize) * kLotArraySize;
        for (int l = 0; l < kLotLevels && in.ok; l++) {
            if (!in.u8())
                continue;
            vm.lot.floors[l].assign(cells, 0);
            in.le(vm.lot.floors[l].data(), cells, 2);
            vm.lot.walls[l].assign(cells, WallTile());
            for (WallTile &w : vm.lot.walls[l]) {
                w.segments = in.u8();
                for (uint16_t *v : { &w.top_left_style, &w.top_right_style, &w.top_left_pattern, &w.top_right_pattern,
                                     &w.bottom_left_pattern, &w.bottom_right_pattern })
                    *v = in.u16();
            }
        }
        if (version >= 6)
            for (std::vector<uint8_t> *a : { &vm.lot.altitude, &vm.lot.grass }) {
                const uint32_t n = in.u32();
                if (!in.ok || n > 65 * 65)
                    break;
                a->assign(n, 0);
                in.raw(a->data(), n);
            }
        if (version >= 16) {
            const float pitch = in.f32();
            const std::string name = in.str();
            if (in.ok && pitch >= 0 && pitch <= 2) {
                vm.lot.hous.roof_pitch = pitch;
                vm.lot.hous.roof_name = name;
            }
        }
        if (version >= 21) {
            const uint32_t n = in.u32();
            if (in.ok && n <= 64 * 64) {
                vm.lot.pool_ring.assign(n, 0);
                in.raw(vm.lot.pool_ring.data(), n);
            }
        }
        // (Older saves keep the lot file's ring as it was loaded: remade from scratch it differs on six shipped
        // lots, where the file's ring carries its own history: corners of a ring floored over later, islands in
        // a pool never ringed. A pool laid since gets its ring the next time the Pool Tool is used.)
        vm.lot_changed = true;
    }
    std::set<const Entity *> resumed;   // what carries on where it was
    if (version >= 7)
        for (uint32_t n = in.u32(); in.ok && n--;) {
            Entity *e = vm.entity(int16_t(in.u16()));
            if (get_running(in, vm, e, version, arrival))
                resumed.insert(e);
        }
    if (version >= 19)
        for (int i = 0; i < 6 && in.ok; i++) {
            const int32_t t = in.i32(), b = in.i32();
            if (in.ok && t >= 0 && b >= 0) {
                vm.layout_t[i] = t;
                vm.layout_b[i] = b;
            }
        }
    if (version >= 20) {
        for (int k = 0; k < 8 && in.ok; k++)
            vm.book_today[k] = in.i32();
        for (int d = 0; d < 5 && in.ok; d++)
            for (int k = 0; k < 8 && in.ok; k++)
                vm.book_days[d][k] = in.i32();
    } else {   // a save from before them: none kept (not the house file's, which a lot played since outdates)
        std::fill(&vm.book_today[0], &vm.book_today[0] + 8, 0);
        std::fill(&vm.book_days[0][0], &vm.book_days[0][0] + 5 * 8, 0);
    }
    if (!in.ok) {
        // (where the reading stopped: the field that ran out or failed lies there, a misread before it may lie earlier)
        error = "the save is cut short (read to byte " + std::to_string(in.at) + " of " + std::to_string(size) + ")";
        return false;
    }
    if (TS_ENV("TS_SAVE_READ_LOG"))   // debug: a save read whole ends where its file does
        std::printf("save read: %d of %d bytes\n", int(in.at), int(size));
    if (version < 10)   // made before interactions ending reset it (Thread::interaction_ended): a Sim
        for (Pending &p : pending)   // left non-interruptible for good is freed, with what the
            if (p.e->person && p.e->person_data[71] != 0) {   // route waiting animation would put back
                p.e->person_data[71] = 0;
                if (p.e->thread)
                    for (Frame &fr : p.e->thread->stack)
                        if (fr.routine && fr.routine->name == "route waiting animation" && fr.locals.size() > 1)
                            fr.locals[1] = 0;
            }
    for (Pending &p : pending) {   // what holds what, and which parts make an object
        if (p.container)
            if (Entity *holder = vm.entity(int16_t(p.container))) {
                const int16_t x = p.e->x16, y = p.e->y16;
                holder->place_in_slot(p.e, p.slot);
                p.e->x16 = x;
                p.e->y16 = y;
            }
        for (uint16_t id : p.group)
            if (Entity *part = vm.entity(int16_t(id)))
                p.e->group.push_back(part);
    }
    // The parts of a multi-tile object the lot's file has and the save lacks (a build that failed to make them
    // wrote every save without them: Vm::repair_missing_parts). Made now, they start as load_lot starts the file's:
    // Load for one the file has saved state for, else Init and user place. TS_SAVE_PARTS_OLD=1: none.
    std::set<const Entity *> parts_new;   // (those started by Init)
    {
        std::vector<bool> parts_restored;
        const std::vector<Entity *> parts_made = vm.repair_missing_parts(parts_restored);
        for (size_t i = 0; i < parts_made.size(); i++) {
            pending.push_back({ parts_made[i], 0, -1, {} });
            if (!parts_restored[i])
                parts_new.insert(parts_made[i]);
        }
    }
    vm.build_room_map();
    vm.refresh_rooms();
    // A side part of a multi-tile object given its Init's category by the fill-in below before it skipped side
    // parts (Vm::init_category, release issue 11): back to the 0 the lot's file has for it. (Any rental mark the
    // wrong part took then matters no more: nothing finds it by category.) TS_PART_CATEGORY_OLD=1: kept.
    if (!TS_ENV("TS_PART_CATEGORY_OLD"))
        for (Pending &p : pending) {
            if (p.e->person || !p.e->info || p.e->data[VarCategory] == 0)
                continue;
            const uint16_t sub = p.e->info->objd.get(Objd::SubIndex);
            if (p.e->info->objd.get(Objd::MasterID) == 0 || sub == 0 || sub == 0xffff)
                continue;
            for (const LotObject &lo : vm.lot.objects)
                if (lo.id == p.e->id && lo.guid == p.e->info->guid) {
                    if (lo.restored && lo.data[VarCategory] == 0) {
                        std::printf("save: #%d %s (a side part) had category %d, the lot's file 0: put right\n", int(p.e->id),
                                    p.e->info->label.c_str(), int(p.e->data[VarCategory]));
                        p.e->data[VarCategory] = 0;
                    }
                    break;
                }
        }
    for (Pending &p : pending)   // a category left at 0 (saves made before load_lot filled it): its Init's
        if (!p.e->person && p.e->data[VarCategory] == 0)
            if (const int16_t c = vm.init_category(*p.e))
                p.e->data[VarCategory] = c;
    if (fresh) {   // as load_lot: nobody here, and every object starts over
        for (Pending &p : pending) {
            if (p.e->thread)
                p.e->thread->stack.clear();
            if (p.e->person) {
                p.e->leave_container();
                for (Entity *held : p.e->slots)
                    if (held)
                        held->leave_container();
                p.e->set_position(-1, -1, p.e->level);
                p.e->dead = true;
            }
        }
        vm.free_all_in_use("a visit's lot started afresh");   // (nobody's code is left in anything: before Init, which may mark its own)
        resumed.clear();
        for (Pending &p : pending)
            if (!p.e->dead)
                p.e->run_entry(vm, 0, true);   // init
        // And its Load, as the game runs it for every object of a lot it opens: Init starts an object new but
        // leaves the attributes the save brought back, and what an object left switched on does is its Load's to
        // start again. The diner's jukebox, on in the save (attribute 0), plays its station from "set sound by
        // state", which its Main calls only when Load (or Turn On) has set attribute 2: it stood there on, its
        // menu "Turn Off", and silent (the user, 2026-11-17: "the juke box is on but no music is playing").
        // TS_FRESH_NO_LOAD=1: Init alone, as before.
        static const bool no_load = TS_ENV("TS_FRESH_NO_LOAD") != nullptr;
        if (!no_load)
            for (Pending &p : pending)
                if (!p.e->dead && !p.e->person)
                    p.e->run_entry(vm, 2, true);   // Load
    } else {
        for (Pending &p : pending)
            p.e->run_entry(vm, parts_new.count(p.e) ? 0 : 2, true);   // Load (a part made just now from the file: Init)
        for (Pending &p : pending)
            if (parts_new.count(p.e) && p.e->in_world())
                p.e->run_entry(vm, 11, true);   // (and its user place, as load_lot's)
    }
    if (arrival)   // a lot from another console, its first load here: as the exe treats an imported lot
        vm.import_arrival(*arrival);
    for (Pending &p : pending)
        if (!resumed.count(p.e) && !p.e->dead)
            p.e->run_entry(vm, 1, false);  // main, on its thread (one that was under way carries on)
    if (version < 10)   // made when a cancelled action's Queue Skipped didn't run (Thread::cancel): a social
        for (Pending &p : pending) {   // whose other Sim (attribute 0) no longer has its half is called off
            Entity *social = p.e;
            if (social->person || !social->info || social->info->where.find("Social") == std::string::npos ||
                social->entry_points.size() <= 4 || social->entry_points[4].action == 0)
                continue;
            Entity *b = vm.entity(social->attribute(0));
            if (!b || !b->person || b->dead || !b->thread)
                continue;
            bool has_it = false;
            for (const QueuedAction &q : b->thread->queue)
                has_it = has_it || q.callee == int16_t(social->id);
            if (!has_it) {
                std::printf("save: %s #%d called off (#%d no longer has its half)\n", social->info->label.c_str(),
                            int(social->id), int(b->id));
                social->run_entry(vm, 4, true, int16_t(b->id));
            }
        }
    // A Sim left hidden with nothing running that could show them again. Makin' Magic's hole hides the Sim who
    // jumped in (their object data 34) before it asks where to go, and shows them further down the same
    // routine. The chooser's map saved the house as it opened (to 2026-11-24), the Sim hidden and their code
    // waiting on that question; code waiting on a dialog isn't put back (get_running), so the game closed at
    // the map (it has no way back) came back with the Sim in the world, hidden for good, and every save after
    // it kept them so: "Your sim never leave the hole after they jump in" (a player on v1.2, GitHub issue 4).
    // A person standing in the world (in nothing: a tent or a booth holds who it hides) is shown again unless
    // a routine they are in sets their own data 34 (the one that hid them, still to show them). Any save.
    // TS_UNHIDE_OLD=1: left hidden.
    if (!TS_ENV("TS_UNHIDE_OLD"))
        for (auto &e : vm.entities) {
            if (!e->person || e->dead || !e->in_world() || e->container || e->value(VarHidden) == 0)
                continue;
            bool shows = false;
            if (e->thread)
                for (const Frame &f : e->thread->stack)
                    if (f.routine)
                        for (const BhavInstruction &i : f.routine->code)   // "my 34 := ..." (expression, my object's data)
                            shows = shows || (i.opcode == 2 && i.operand[0] == VarHidden && i.operand[1] == 0 &&
                                              i.operand[5] == 5 && i.operand[6] == 3);
            if (shows)
                continue;
            std::printf("load: #%d %s is hidden and nothing they run shows them again: shown\n", int(e->id),
                        e->info ? e->info->label.c_str() : "?");
            e->data[VarHidden] = 0;
        }
    // Left by builds before removal put what an object held out of the world and unhidden (remove_entity,
    // 2026-11-03): a hidden, dirty dish on the lot holding another hidden, dirty dish. The food's "Clean Up
    // TEST" refuses a dish with something in its slot, and the one inside is in a slot, so no Sim could
    // ever take either, and their flies stayed (the Bobs' save of 15:51). The game never leaves such a
    // stack (a pet's finished meal is hidden and dirty on purpose, but holds nothing): both go. Any save.
    for (Pending &p : pending) {
        Entity *dish = p.e;
        if (dish->dead || dish->person || !dish->in_world() || dish->container || dish->value(VarHidden) == 0 ||
            dish->value(VarDirtyLevel) <= 0 || dish->slots.empty())
            continue;
        std::vector<Entity *> inside;
        for (Entity *s : dish->slots)
            if (s && !s->dead && !s->person)
                inside.push_back(s);
        bool stuck = !inside.empty();
        for (Entity *s : inside) {
            stuck = stuck && s->value(VarHidden) != 0 && s->value(VarDirtyLevel) > 0;
            for (Entity *t : s->slots)
                stuck = stuck && !t;   // (the inner one holds nothing itself)
        }
        if (!stuck)
            continue;
        inside.push_back(dish);
        for (Entity *e : inside) {
            std::printf("save: hidden dirty %s #%d at (%d, %d) removed (stuck in a stack nobody can clean)\n",
                        e->info ? e->info->label.c_str() : "?", int(e->id), e->tile_x(), e->tile_y());
            e->leave_container();
            e->set_position(-1, -1, e->level);
            e->dead = true;
            if (e->thread)
                e->thread->stack.clear();
        }
    }
    // Left by the builds of 2026-11-27 to 2026-12-01, whose paper carrier never dropped her paper (primitives_world.cpp,
    // animation_table_base): a newspaper made hidden in her hand and turned out onto the lot still hidden when her
    // second paper took the hand, one each visit. Nobody can see, read or clear one, and each counts towards the
    // five of a kind that stop the delivery ("won't be delivered since you already have too many", NPCController
    // 4129, which counts every copy on the lot, shown or not). A paper lying on the lot is hidden at no other time:
    // the carrier shows it as she puts it down ("CT - Put"), and one being read is in a hand. They go. Any save.
    // TS_PAPER_REPAIR_OFF=1: left.
    if (!TS_ENV("TS_PAPER_REPAIR_OFF"))
        for (Pending &p : pending) {
            Entity *paper = p.e;
            if (paper->dead || paper->person || !paper->info || !paper->in_world() || paper->container || paper->value(VarHidden) == 0)
                continue;
            if (paper->info->guid != 0xE6B26801u && paper->info->guid != 0x7AFDD7E3u)   // Newspaper.iff, Tabloid.iff
                continue;
            std::printf("save: hidden %s #%d at (%d, %d) removed (left by a delivery that was never put down)\n", paper->info->label.c_str(),
                        int(paper->id), paper->tile_x(), paper->tile_y());
            paper->set_position(-1, -1, paper->level);
            paper->dead = true;
            if (paper->thread)
                paper->thread->stack.clear();
        }
    // A person left "not to be interrupted" (person data 71) who will never be let off it. The queue is not looked
    // at while it is set (Thread::input_waiting, as the exe). A great deal of the game sets it and
    // puts it back (349 instructions in 119 routines: the waiters' and clerks' own code, the cats' and the dogs',
    // "check motive failure", the baths, the walk's "route waiting animation"), and an interaction's end puts it
    // back to 0 whatever it was (Thread::interaction_ended). So nearly everyone found marked in a save is as the
    // game means them and is left alone: a first form of this, which freed whoever was marked outside the waiting
    // routine, freed 510 people in 223 of 1,123 saves, staff at their work, and was never installed.
    // The one freed here is in none of those cases at once: marked; in no interaction, so no end of one will put
    // it back; with nothing on their stack that writes the mark, so none of what they are running will; and with
    // an order waiting that outranks what they are doing, which the mark alone keeps them from. A police officer
    // made already marked from her record in the neighbourhood (clear_lot_marks, vm.cpp) goes after the thief in
    // her own main routine, her half of the arrest queued and never started, the thief waiting in his: "the
    // burglar and the officer do not finish and just stand there" (the owner's save of 2026-12-02: with the value
    // put back, the arrest is done 50 ticks later). Any save. This mends what a save holds; clear_lot_marks is
    // what stops it being made. TS_DEAF_REPAIR_OFF=1: left.
    if (!TS_ENV("TS_DEAF_REPAIR_OFF"))
        for (Pending &p : pending) {
            Entity *e = p.e;
            if (e->dead || !e->person || !e->thread || e->person_data.size() <= 71 || e->person_data[71] == 0)
                continue;
            bool in_interaction = false, writes = false;
            for (const Frame &fr : e->thread->stack) {
                in_interaction = in_interaction || fr.action_tree;
                if (fr.routine)
                    for (const BhavInstruction &i : fr.routine->code)   // "my person 71 := ..." (an expression: opcode 2)
                        writes = writes || (i.opcode == 2 && i.operand[0] == 71 && i.operand[1] == 0 && i.operand[6] == 0x12);
            }
            if (in_interaction || writes)
                continue;
            const QueuedAction *held_back = nullptr;
            for (const QueuedAction &q : e->thread->queue)
                if (!held_back && !q.cancelled && q.mode != QueueMode::Idle && (q.head || q.priority > e->person_data[33]))
                    held_back = &q;
            if (!held_back)
                continue;
            std::printf("save: %s #%d was left not to be interrupted, in no interaction and with nothing running that would end it, "
                        "\"%s\" (at %d) waiting on it: freed\n",
                        e->info ? e->info->label.c_str() : "?", int(e->id), held_back->name.c_str(), int(held_back->priority));
            e->person_data[71] = 0;
        }
    // Left by builds whose removal kept what an object held (remove_entity, till 2026-11-10): a dirty dish
    // out of the world, held by nothing, its code running: it spoils there and its flies buzz where no Sim
    // can go; what it holds (a platter stacked on it, still drawn where it stood) can't be cleaned either.
    // The game never leaves one (the wash removes the stack whole): it goes, with what it holds. Any save.
    for (Pending &p : pending) {
        Entity *dish = p.e;
        if (dish->dead || dish->person || dish->in_world() || dish->container || dish->value(VarDirtyLevel) <= 0 || !dish->thread ||
            dish->thread->stack.empty())
            continue;
        std::vector<Entity *> all{ dish };
        for (size_t i = 0; i < all.size(); i++)
            for (Entity *s : all[i]->slots)
                if (s && !s->dead && !s->person)
                    all.push_back(s);
        for (Entity *e : all) {
            std::printf("save: dirty %s #%d removed (out of the world, held by %s)\n", e->info ? e->info->label.c_str() : "?", int(e->id),
                        e == dish ? "nothing" : "a dish that is");
            e->leave_container();
            e->set_position(-1, -1, e->level);
            e->dead = true;
            if (e->thread)
                e->thread->stack.clear();
        }
    }
    // Left by builds whose roaches stopped at furniture (the snap's roach test, till 2026-11-11): a roach
    // resting 6/16 short of its tile's middle, where the fourth of a tile's eight steps of 2 was refused.
    // Its "move" (Roaches.iff 4099) only ever adds whole tiles to that, and with the exe's test, where a
    // wall across its tile-wide box stops a step, one left beside a wall would never move again. Put back
    // on the middle of its tile, or, saved part way through a move (the frame of 4099 waiting in its idle
    // at node 5 after local 0 + 1 steps of slot param 0), that many steps on from a middle. Any save.
    // (The exe's own stops, against a slope, water or the lot's rim, go the same way: a roach there is
    // then a few sixteenths from where the original would have left it.) TS_ROACH_BLOCK_OLD=1: left.
    if (!TS_ENV("TS_ROACH_BLOCK_OLD"))
        for (Pending &p : pending) {
            Entity *e = p.e;
            if (e->dead || e->person || !e->in_world() || e->container || !e->info || !e->group.empty() ||
                e->info->where.find("Roaches.iff") == std::string::npos || !e->flag(0x4))   // (the swarm: zero extent; not its controller)
                continue;
            int done = 0, sx = 0, sy = 0;   // steps of the move under way, and its step
            if (e->thread)
                for (const Frame &f : e->thread->stack)
                    if (f.routine && f.routine->id == 4099 && f.callee == e && f.ip == 5 && !f.locals.empty() && !f.args.empty() &&
                        f.args[0] >= 0 && f.args[0] < 8) {
                        static const int kStep[8][2] = { { 0, -2 }, { 2, -2 }, { 2, 0 }, { 2, 2 }, { 0, 2 }, { -2, 2 }, { -2, 0 }, { -2, -2 } };
                        const int dx = kStep[f.args[0]][0], dy = kStep[f.args[0]][1];
                        switch (e->direction & 6) {   // the slot's offset turned with the roach (slot_spot)
                        case 0: sx = dx, sy = dy; break;
                        case 2: sx = -dy, sy = dx; break;
                        case 4: sx = -dx, sy = -dy; break;
                        default: sx = dy, sy = -dx; break;
                        }
                        done = std::clamp(int(f.locals[0]) + 1, 1, 8);
                    }
            // Where it would be had the move begun on a tile's middle: the middle nearest to (here less the steps done).
            const int from_x = e->x16 - done * sx, from_y = e->y16 - done * sy;
            const int mid_x = (from_x / 16) * 16 + 8, mid_y = (from_y / 16) * 16 + 8;
            const int16_t want_x = int16_t(mid_x + done * sx), want_y = int16_t(mid_y + done * sy);
            if (want_x == e->x16 && want_y == e->y16)
                continue;
            if (TS_ENV("TS_SAVE_REPAIRS"))   // debug
                std::printf("save: roach #%d at %d %d (sixteenths) put at %d %d (%d steps into a move)\n", int(e->id), int(e->x16),
                            int(e->y16), int(want_x), int(want_y), done);
            e->place_whole(want_x, want_y, e->level, e->direction);
        }
    // Left by builds whose depreciation raised a worthless object to its limit (new_day, till 2026-11-10):
    // an object out of the world and held by nothing (the games' controllers) with a value. Nothing off
    // the lot was ever bought: its value goes, so a burglar's "most valuable" isn't one of them. Any save.
    for (Pending &p : pending) {
        Entity *e = p.e;
        if (e->dead || e->person || e->in_world() || e->container || e == vm.held.obj || e->data[VarCurrentValue] <= 0)
            continue;
        if (TS_ENV("TS_SAVE_REPAIRS"))   // debug
            std::printf("save: %s #%d off the lot, its value %d cleared\n", e->info ? e->info->label.c_str() : "?", int(e->id),
                        int(e->data[VarCurrentValue]));
        e->data[VarCurrentValue] = 0;
    }
    // A sofa left "in use" (object data 8 flag 6) with nobody on it. Only its Nap sets the flag, on every
    // part ("set couch in use"), and clears it as the napper stands ("clear couch in use"); a seat's own
    // stand clears its own part only. A Sim taken off the lot mid-nap by our 2026-11-02 trip bug (the
    // chooser's Cancel, "house 200") never got there, and Sit's test refuses a part so marked: the Bobs'
    // left seat turned everyone away from then on (John "refusing" the sofa, the 2026-11-04 report).
    // The game itself never leaves the flag with no nap running, so it goes when no Sim's code is on the sofa.
    for (Pending &p : pending) {
        Entity *sofa = p.e;
        if (sofa->dead || sofa->person || !sofa->info || !sofa->flag(0x20))
            continue;
        std::string glob = sofa->info->semi_global;
        for (char &c : glob)
            c = char(std::tolower(uint8_t(c)));
        if (glob != "sofaglobals")
            continue;
        std::vector<Entity *> parts = sofa->group.empty() ? std::vector<Entity *>{ sofa } : sofa->group;
        bool used = false;
        for (Entity *part : parts)
            for (Entity *s : part->slots)
                used = used || (s && s->person);
        for (const auto &e : vm.entities)
            if (e && e->person && !e->dead && e->thread)
                for (const Frame &f : e->thread->stack)
                    for (Entity *part : parts)
                        used = used || f.callee == part || f.stack_id == int16_t(part->id);
        if (used)
            continue;
        for (Entity *part : parts)
            if (part->flag(0x20)) {
                part->data[VarFlags] = int16_t(uint16_t(part->data[VarFlags]) & ~0x20u);
                std::printf("save: %s #%d no longer in use (nobody napping on it)\n", part->info->label.c_str(),
                            int(part->id));
            }
    }
    // A Sim stood up without the seat's stand function (the walk's stale "tried" mark, fixed
    // 2026-11-04): the sofa's sit left person data 59 (the seat) and 79 flag 1 set, its stand never
    // cleared them, and the sofa socials' tests then hid every social with Sims on sofas. Cleared
    // on anyone not seated (a negative 59 is Cuddle's own and kept).
    for (Pending &p : pending) {
        Entity *e = p.e;
        if (e->dead || !e->person || e->person_data.size() <= 79)
            continue;
        const bool seated = e->person_data[0] == 1 && e->container && !e->container->person;
        if (seated || (e->person_data[59] <= 0 && !(e->person_data[79] & 1)))
            continue;
        std::printf("save: %s's seat marks cleared (person data 59 %d, 79 %d; not seated)\n",
                    e->info ? e->info->label.c_str() : "?", int(e->person_data[59]), int(e->person_data[79]));
        if (e->person_data[59] > 0)
            e->person_data[59] = 0;
        e->person_data[79] = int16_t(e->person_data[79] & ~1);
    }
    if (!resumed.empty())
        std::printf("save: %lu of %lu carry on where they were" "\n", (unsigned long)(resumed.size()), (unsigned long)(pending.size()));
    // Each Sim's inventory from the neighbourhood (its record: this save's own when it was applied, else the
    // neighbourhood's as it stands, a trip's purchases in it): a lot's save keeps the tokens only in its
    // neighbours, and ours never gave them back to the Sims, so every lot opened from a save had its
    // Sims' inventories empty, and the next save wrote them back empty. John's roses, bought downtown,
    // were gone once home ("no Give Gift", the user's report 2026-11-06). TS_SAVE_TOKENS_OLD=1: as before.
    if (vm.hood && !std::getenv("TS_SAVE_TOKENS_OLD"))
        for (auto &e : vm.entities)
            if (e->person && !e->dead && e->person_data.size() > 31 && e->person_data[31] != 0)
                if (const Neighbor *n = vm.hood->by_id(e->person_data[31]); n && (!e->info || n->guid == e->info->guid))
                    e->tokens = n->tokens;
    if (std::getenv("TS_LIST_TOKENS"))   // debug: each Sim's inventory as loaded
        for (const auto &e : vm.entities)
            if (e->person && !e->dead)
                for (const Token &t : e->tokens)
                    std::printf("token of #%d %s: kind %d guid %08x count %d (%s)\n", int(e->id), e->info ? e->info->label.c_str() : "?",
                                int(t.kind), unsigned(t.guid), int(t.count),
                                vm.content.object(t.guid) ? vm.content.object(t.guid)->label.c_str() : "?");
    vm.collect_free_ids();
    // The global objects a save lacks (it was made before an expansion, or before the gift tokens
    // were among them: the social menu's "Give Gift" looks for those on the lot, and John's roses
    // still weren't offered in the user's saved house, 2026-11-07): made now, as a lot file's are.
    {
        const std::vector<Entity *> added = vm.add_missing_globals(12);   // (the gift tokens only)
        for (Entity *e : added)
            e->run_entry(vm, 0, true);   // init
        for (Entity *e : added)
            e->run_entry(vm, 1, false);   // main, on its thread
        if (!added.empty()) {
            std::printf("save: %lu global objects added\n", (unsigned long)added.size());
            vm.collect_free_ids();
        }
    }
    vm.free_unused_portals("as the save loaded");   // (a staircase a save kept in use with nobody on it)
    return true;
}

} // namespace ts::vm
