// Draws a lot the way the original game frames it (isometric sprites at one
// of three zooms and four camera angles), as a draw list that the software
// canvas or the GL renderer can draw.
#pragma once

#include <atomic>

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

#include "files/content.h"
#include "render/canvas.h"
#include "render/draw_list.h"
#include "render/projection.h"
#include "render/sim_painter.h"
#include "world/rooms.h"
#include "render/sprite_cache.h"
#include "render/wall_painter.h"
#include "world/characters.h"
#include "world/lot.h"

namespace ts {

// Where compose_frame is (a step's name and the object or Sim it's on), for the viewer's
// watchdog: the 2026-10-27 Vita freezes were in it.
extern const char *volatile g_compose_step;
extern volatile int g_compose_item;

class ObjectCode;
struct PlacedList;   // (lot_painter.cpp: the objects' placements kept between frames)

struct PaintStats {
    int floors = 0, floors_missing = 0, walls = 0, walls_missing = 0;
    int objects_drawn = 0, objects_offlot = 0, objects_no_art = 0, objects_cut = 0, people = 0, roofs = 0;
    int people_drawn = 0;
    std::vector<std::string> notes;
};

struct PaintOptions {
    Zoom zoom = Zoom::Near;
    int rotation = 0;       // 0-3, the game's four camera angles
    WallMode walls = WallMode::Up;
    int view_level = kLotLevels;   // storeys drawn: 1 = ground floor only, 2 = both
    bool roofs = true;             // with the walls up and every storey shown
    bool people = true;            // the Sims, in 3D
    bool people_later = false;     // leave them out of the list, as slots for compose_frame()
    bool objects_later = false;    // leave objects out too: compose_frame() draws them where they are now
    float sim_time_ms = 0;         // where the Sims are in their idle animation
    // paint_lot: also resolve overlaps per pixel with the sprites' z-buffers.
    // Experimental: walls and floors use FreeSims' depth gradients, which
    // don't fully agree with the game's sprites yet; painter's order is
    // the default.
    bool depth_test = false;
    // The cutaway as the game does it (FreeSO UILotControl.UpdateCutaway): only the rooms pointed
    // at (RoomMap numbers on the storey viewed; the last few) are cut, so with the cursor out on
    // the grass every wall stands. Off: every indoor room cut, as before.
    bool cut_follows = false;
    std::vector<uint16_t> cut_rooms;
    // Only the tiles from (x0, y0) to (x1, y1) drawn (ground, floors, walls, objects): the
    // neighbourhood's picture of a lot, without its road and pavement. x0 < 0: every tile.
    int tile_box[4] = { -1, -1, -1, -1 };
    // The caller's number for what the scene reads of the lot (its walls, floors, ground, styles, and the
    // doors', windows' and upper storey's objects: scene_lot_same, scene_object_refs), the same number only
    // while all that is the same and the lot at the same address; 0: not known. With the scene before given
    // (build_lot_scene's `room`) and the same number, what the cutaway's rooms don't change is kept from it.
    uint64_t lot_stamp = 0;
};

// What a scene built with objects_later takes from the lot's objects: the doors' and windows' holes in the
// walls (WallPainter: their kind, tile, storey, facing and the walls they need) and what stands on the upper
// storey (no roof under a staircase). Two lists the same: that part of the scene the same.
struct SceneObjectRef {
    uint32_t guid = 0;
    int16_t x = 0, y = 0, level = 0, flags2 = 0, placement = 0, direction = 0;
    bool operator==(const SceneObjectRef &o) const
    {
        return guid == o.guid && x == o.x && y == o.y && level == o.level && flags2 == o.flags2 && placement == o.placement &&
               direction == o.direction;
    }
};
void scene_object_refs(const std::vector<LotObject> &objects, std::vector<SceneObjectRef> &out);
// The rest of what build_lot_scene reads of a lot the same in both (all but the objects): the size, the
// relief, the house number, the HOUS camera and roof, the custom styles, the floors, walls, grass and heights.
bool scene_lot_same(const Lot &a, const Lot &b);

// A lot as seen from one camera. Draws are in scene pixels: (0, 0) is the
// top-left of a width x height box that holds the whole lot.
// A draw's room tag (DrawCmd::room): the storey (0 ground) and the room on it (RoomMap's numbers).
inline uint16_t light_room(int level, uint16_t room) { return room ? uint16_t(level << 12 | (room & 0xfff)) : 0; }
// The grass's own tag: it darkens less at night than the rest outdoors (0.77 against 0.5).
constexpr uint16_t kGrassLight = 0x0fff;

struct LotScene {
    DrawList list;
    RoomMap rooms[kLotLevels];   // each storey's rooms, for the draws' room tags
    std::vector<DrawBounds> bounds;   // of each draw in `list`
    Projector projector;   // lot space -> scene pixels
    int width = 0, height = 0;
    // With PaintOptions::people_later, the Sims aren't in `list`: each is
    // drawn per frame (they move) where its slot says, by compose_frame().
    struct PersonSlot {
        size_t at;   // index in `list` the Sim's triangles go before
        SimLook look;
        float x, y, z;
        int direction;
        uint16_t id;
    };
    std::vector<PersonSlot> people;
    // Where things standing on each tile go in `list` (after the tile's own
    // objects), by level, x + y * edge: for Sims that walk around.
    int edge = 0;
    std::vector<uint32_t> tile_end[kLotLevels];
    // With the roof shown: the tiles it covers, by level, x + y * edge (empty: none). What stands
    // there isn't drawn, as in the original, where the roof hides the rooms under it: drawn, the
    // objects' sprites won the depth test against the roof over them and left holes in it
    // (the user's 2026-11-02 screenshots, the Goths' eaves).
    std::vector<uint8_t> roofed[kLotLevels];
    // Each tile's place in the back-to-front order (x + y * edge): tiles with nothing of their own
    // share an end above, and what stands on them is put in this order there.
    std::vector<uint32_t> tile_rank;
    // Where each storey's floor tiles end in `list` (its walls and objects come after),
    // and, after compose_frame, in the frame it made: where something lying on the floor
    // (buy mode's grid) goes so walls and furniture cover it.
    uint32_t floors_end[kLotLevels] = {};
    mutable size_t frame_floors_end[kLotLevels] = {};
    // What drawing objects later needs: the walls as cut, the object code
    // scanner, the camera, and which build this is (for caches of its draws).
    std::shared_ptr<WallPainter> walls;
    std::shared_ptr<ObjectCode> code;
    Zoom zoom = Zoom::Near;
    int rotation = 0;
    int top_level = kLotLevels - 1;   // the highest storey drawn (0 = ground)
    uint32_t generation = 0;
    // Shared with the scene before when only the cutaway's rooms changed (the caller sets it:
    // the camera, the walls' mode, the storeys and the house the same): the objects' and Sims'
    // draws are kept across it, only those the cutaway hides looked at again. 0: not shared.
    uint32_t look_generation = 0;
    // What it was built from, for the next build given it as `room`: the start of its list (the grass, the
    // storeys below the top one with their walls, the top one's floors: up to floors_end[top_level]) is the
    // same in a build that differs only in the cutaway's rooms, and is kept in place there.
    struct Made {
        bool valid = false;
        const Lot *lot = nullptr;
        uint64_t lot_stamp = 0;
        const Content *content = nullptr;
        const SpriteCache *sprites = nullptr;
        unsigned sprites_generation = 0;
        Zoom zoom = Zoom::Near;
        int rotation = 0, top_level = 0, width = 0, height = 0;
        WallMode walls = WallMode::Up;
        bool roofs = false, objects_later = false;
        float off_x = 0, off_y = 0;
    } made;
    // What drawing the list up to each storey's floors' end added to the PaintStats (counts, notes; from the
    // grass on): added again when it's kept.
    PaintStats prefix_stats[kLotLevels];
    // The draws kept from the scene before (0: none): the renderer need only prepare those after them.
    size_t kept_prefix = 0;
};

// Parsed SLOT chunks by object GUID.
using SlotCache = std::map<uint32_t, std::vector<SlotItem>>;

// What compose_frame put in over the scene's own list, for redrawing only what changed:
// each object (key: its id) and Sim (key: 0x10000 + id), what it looks like now (a version:
// the same means drawn the same) and where (scene pixels; empty when nothing shows).
struct FrameItem {
    uint32_t key = 0;
    uint64_t version = 0;
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};

// Objects drawn per frame keep their draws while they look the same.
void drop_poses();   // (below)
struct ObjectDrawCache {
    // First: poses under way hold pointers into `sims` (finished and forgotten before any of it goes, also when
    // another cache is assigned over this one: members go in this order).
    struct PoseGuard {
        PoseGuard() = default;
        PoseGuard(PoseGuard &&) noexcept {}
        PoseGuard &operator=(PoseGuard &&) noexcept
        {
            drop_poses();
            return *this;
        }
        ~PoseGuard() { drop_poses(); }
    } pose_guard;
    struct Entry {
        uint32_t guid = 0;
        int16_t graphic = 0, direction = 0, flags = 0, placement = 0;
        float x = 0, y = 0, z = 0;
        int level = 0, tx = 0, ty = 0;
        uint64_t dynamic_sprites = 0;
        bool used = false;
        std::vector<DrawCmd> cmds;
        std::vector<DrawBounds> bounds;     // of each of them
        uint32_t version = 0;               // new whenever its draws are made again
        float x0 = 0, y0 = 0, x1 = 0, y1 = 0;   // their bounds on the scene
        bool cut_hidden = false;            // hidden by the cutaway when made
        uint32_t cut_for = 0;               // the scene generation that was checked for
        bool pending = false;               // its draws still to be made (over the next frames)
        uint32_t parked_view = 0;           // pending and left far off the screen in this view (view_stamp): not looked at again in it
        uint8_t waits = 0;                  // frames waited for its sprites to be read ahead
    };
    bool pending_left = false;              // some entries' draws still to be made: compose again
    // Set by the viewer: a piece of a file to read ahead (the reader thread) into the read-ahead
    // store, for the pending objects' sprites taken out of their files: drawn next frame, they
    // find their sprites read instead of reading the card themselves (a batch waiting on the
    // card was 70-190 ms).
    std::function<void(const FileRef &)> read_ahead;
    std::function<std::string(const FileRef &)> read_ahead_where;   // debug (TS_WAIT_LOG): where that request is now
    std::set<std::tuple<std::string, uint64_t, uint32_t>> requested;   // (once each, while any are pending)
    uint32_t generation = 0;
    uint32_t look_generation = 0;
    uint32_t next_version = 0;
    // Each Sim's draws, kept while they're posed the same (paused, buy mode, a dialog).
    struct SimEntry {
        // This entry among all made in this run: a pose not waited for (g_pose_async) is taken by the compose
        // after the one that started it, and only by the entry it was made for; the Sim's id finds an entry,
        // this says whether it is that one (the viewer's texture trim lets go of them all in between).
        static uint32_t next_serial()
        {
            static std::atomic<uint32_t> made{ 0 };
            return ++made;
        }
        uint32_t serial = next_serial();
        uint64_t version = 0;
        std::unique_ptr<DrawMesh> mesh = std::make_unique<DrawMesh>();   // the frame's draw points at it
        std::unique_ptr<DrawMesh> spare;   // with double_buffer: the next pose goes here, then the two change places
        // Poses not waited for (g_pose_async): a pose started in one compose takes the mesh's place at the start of
        // the next, so the mesh shown in the frame before may still be being drawn when the next pose starts: that
        // one goes into a third. Each: the compose in which it was last the one shown.
        std::unique_ptr<DrawMesh> third;
        int spare_shown = -9, third_shown = -9;
        bool posed = false;
        bool used = false;
        bool in_frame = false;   // placed in the frame this compose (not on a storey above the shown one)
        int posed_frame = 0;   // the compose that last posed it (a late frame poses the longest-waiting half)
        PoseLookups lookups;   // what its poses resolved by name, kept between them (sim_painter.h)
        // For the log (a Sim seen invisible, or frozen and then somewhere else: the user at the diner, 2026-11-17,
        // with no log left to say why): where it was in the last compose, and the poses that drew nothing.
        bool first = false;   // this compose: the selected Sim or one of the two nearest (posed ahead of the rest)
        float last_x = 0, last_y = 0;
        int last_level = 0, seen_frame = -1, undrawn = 0;
    };
    std::map<uint16_t, SimEntry> sims;
    // Set by a caller whose last frame may still be being drawn (from its list, on another thread) while this
    // one is composed: a pose is made in the Sim's other mesh and the two change places, so the mesh the
    // frame being drawn points at stays as it is; and the meshes of Sims gone, or of a view let go, are kept
    // here until the caller clears them (once that frame is done).
    bool double_buffer = false;
    std::vector<std::unique_ptr<DrawMesh>> retired;
    // The frame's pieces in their order, kept from the last compose_frame for copy_frame (the frame's list,
    // whole or only what touches some areas; the cursor's pick): where in the scene's list each goes, and an
    // object's draws with their bounds, or a Sim (sims[sim]'s mesh). They point into this cache: cleared
    // wherever its draws or meshes are let go outside a compose (the viewer's trims).
    struct FrameInsert {
        uint32_t at;
        int order;
        const std::vector<DrawCmd> *cmds;
        const std::vector<DrawBounds> *bounds;
        uint16_t sim;
        DrawBounds box;   // an object's draws' bounds as one, when `boxed`: the whole piece passed over by it
        bool boxed;
    };
    std::vector<FrameInsert> frame_inserts;
    // The scene's draws' bounds in sixteens (copy_frame: a run of the scene's list passed over by its box), for
    // the scene of this generation and size.
    std::vector<DrawBounds> scene_blocks;
    uint32_t scene_blocks_generation = 0;
    size_t scene_blocks_draws = 0;
    // The scene's draws by place (copy_frame with areas): a grid of cells over the scene, each with the draws
    // whose bounds lie on it, in the list's order; made once for a scene (its generation and size). `seen`
    // and `stamp`: a draw taken once though it lies on several cells; `candidates`: the copy's working list.
    struct SceneIndex {
        uint32_t generation = 0;
        size_t draws = ~size_t(0);
        float x0 = 0, y0 = 0, cell = 64;
        int w = 0, h = 0;
        std::vector<uint32_t> start, items, seen, candidates;
        uint32_t stamp = 0;
    } scene_index;
    // What the frame's last copy went over (the lean frame's log): the scene's sixteens tested and passed over,
    // its draws tested one by one, the objects' pieces passed over by their box, the pieces' draws tested, kept.
    struct CopyCounts {
        unsigned blocks = 0, blocks_passed = 0, scene_draws = 0, pieces_passed = 0, piece_draws = 0, kept = 0;
        unsigned candidates = 0;   // with areas: the scene's draws the index gave
    } copy_counts;
    uint32_t frame_inserts_generation = 0;   // the scene's (LotScene::generation) they were made for
    // compose_frame leaves `out` alone: the caller makes the list with copy_frame once it knows which
    // areas of the screen it will draw (the viewer's lean frame).
    bool defer_copy = false;
    // The caller's objects, as a number that changes whenever they do (0: unknown, placed
    // afresh every frame); while it's the same, where they go is kept from before.
    uint64_t objects_version = 0;
    int requested_age = 0;   // frames since `requested` was last cleared (compose_frame)
    // Composes left of a new view's fill-in (a turn, a zoom: every object's draws to make): while it
    // counts down, the objects in the view are drawn past the usual per-frame limits (compose_frame).
    int fresh_view = 0;
    // When the last compose drew its objects (ms, the fast clock's; 0: none yet): uncapped, a frame's share
    // of the usual pace is by the time since (compose_frame).
    double last_paced_ms = 0;
    // That, only while the sprite cache holds less than this (set by the viewer: the Vita's memory). A heavy
    // lot's far zoom drawn all at once had 38 MB of pictures decoded at the same moment (the pet shop, the
    // 2026-11-16 soak: five run-outs); over the limit the objects come at the usual pace, the trims between.
    size_t fresh_sprite_limit = SIZE_MAX;
    // Objects far off the screen (more than 400 pixels out) aren't drawn afresh while the sprite cache holds
    // this much or more (set by the viewer: the Vita's trim budget). A late frame left them already; a frame
    // with time to spare made them, and with it every picture of the lot at this zoom: 33 MB decoded at a
    // restaurant's near view where the late frames' 22-25 was all the trims could keep to (the main Vita,
    // 2026-11-19, once the drawing ran on its own thread and the frames had the time).
    size_t offscreen_sprite_limit = SIZE_MAX;
    // The view (the caller's rectangle) as a number that changes when it does, and how many pending objects
    // were left far off the screen in it: those aren't made jobs of again until it moves (some 370 of them
    // were, every frame, at that restaurant's near view: looked up, measured and sorted for nothing, ~2.5 ms
    // of each frame on the Vita).
    uint32_t view_stamp = 1;
    DrawBounds view_seen{};
    bool view_known = false;
    uint32_t parked = 0;
    // Instancing: objects of one type in one state (graphic, direction, flags, dynamic sprites,
    // the view) share their composed draws, an appearance, made once at the first of them and
    // placed for the others by the screen offset between their tiles (the depth shifted by the
    // tiles' depth difference). The pet shop's 17 identical sconces, its fans, banners and the
    // pens' puppies animate every few ticks: each was composed anew, ~1 ms apiece on the Vita
    // (2026-10-31). Let go whenever sprites are (their draws point at the sprites' pictures).
    struct Appearance {
        std::vector<DrawCmd> cmds;
        std::vector<DrawBounds> bounds;
        float bx = 0, by = 0;   // the projector's box of the tile it was made at
        float depth = 0;        // and its depth there
    };
    std::unordered_map<uint64_t, Appearance> appearances;
    struct Placed {
        uint32_t at;
        int order;
        const std::vector<DrawCmd> *cmds;
        const std::vector<DrawBounds> *bounds;
        DrawBounds box;   // all its draws' bounds as one (the entry's x0..y1)
    };
    uint64_t placed_version = 0;
    std::vector<Placed> placed;
    std::vector<FrameItem> placed_items;
    // The caller's objects' places (where each stands, what holds it, its facing), as a number
    // that changes whenever they do (0: unknown): while it's the same, each object's placement
    // (place_objects: the slot offsets up the chain of holders, ~1 ms a frame for a downtown lot's
    // 600 objects on the Vita) and their order back to front are kept from before, and only
    // their looks are looked at again (most ticks only an animation changed, 2026-11-07).
    uint64_t position_version = 0;
    std::shared_ptr<PlacedList> placed_on;   // (compose_frame's; the type is the painter's own)
    size_t placed_sorted = 0;     // how many of the frame's placements are the kept, ordered ones (the free objects follow)
    size_t placed_in_order = 0;   // how many of `placed` are in the frame's order already (the rest are merged in)
    // The entries by object id, a table: a std::map's two lookups an object a frame, 650 objects at
    // Solana, were ~3 ms of a frame on the Vita. An entry stays where it is (its own block) while
    // the table grows; iterated over the ids in use.
    class Entries {
    public:
        Entry *find(uint16_t id) { return id < slots_.size() ? slots_[id].get() : nullptr; }
        Entry &operator[](uint16_t id)
        {
            if (id >= slots_.size())
                slots_.resize(size_t(id) + 64);
            if (!slots_[id]) {
                slots_[id] = std::make_unique<Entry>();
                ids_.push_back(id);
            }
            return *slots_[id];
        }
        template <class F> void for_each(F &&f)
        {
            for (uint16_t id : ids_)
                f(id, *slots_[id]);
        }
        template <class F> void for_each(F &&f) const
        {
            for (uint16_t id : ids_)
                f(id, const_cast<const Entry &>(*slots_[id]));
        }
        void erase_unused()
        {
            size_t w = 0;
            for (uint16_t id : ids_)
                if (slots_[id]->used)
                    ids_[w++] = id;
                else
                    slots_[id].reset();
            ids_.resize(w);
        }
        void clear()
        {
            slots_.clear();
            ids_.clear();
        }
        size_t size() const { return ids_.size(); }

    private:
        std::vector<std::unique_ptr<Entry>> slots_;
        std::vector<uint16_t> ids_;
    };
    Entries entries;
    // The shadows under objects, each storey's drawn over its floors (draw_shadows).
    std::vector<DrawCmd> shadows[kLotLevels];
    std::vector<DrawBounds> shadow_bounds[kLotLevels];
    std::vector<FrameItem> shadow_items[kLotLevels];   // for the kept picture's diff: a shadow gone is redrawn over
    uint64_t shadows_key = 0;   // what they were made from (objects animating don't change them)
    // Each object's shadow as last made, by id, with what it was made from (the object, its
    // multi-tile group, the view): when the shadows are made again, only those whose inputs changed
    // are worked out afresh (a car on the street crossing a tile made every shadow again).
    struct ShadowMemo {
        uint64_t fp = 0;
        uint32_t stamp = 0;   // the rebuild that last met it (the rest forgotten after)
        bool casts = false;
        DrawCmd cmd;
        DrawBounds bounds;
        FrameItem item;
    };
    std::unordered_map<uint16_t, ShadowMemo> shadow_memo;
    uint32_t shadow_stamp = 0;
    // What an object's kind says of its shadow, by the object's id, kept while the id holds that object: none
    // from it (no info, a person or a cursor, a part on the storey above), and its multi-tile group's number
    // (0: a single tile's). Looked up in the content for every placed object at every rebuild before.
    struct ShadowKind {
        uint32_t guid = 0;
        uint32_t group = 0;
        bool known = false, none = false;
        bool level_offset = false;       // a part on another storey
        int16_t shadow = -1, sub = -1;   // its OBJD's Shadow and SubIndex
    };
    std::vector<ShadowKind> shadow_kinds;
    // Each group's number, from 1: by its file, its place in it and its master id (master ids are numbered
    // within each object file).
    std::map<std::tuple<std::string, uint64_t, uint16_t>, uint32_t> shadow_groups;
    std::vector<uint64_t> shadow_group_fp;                        // a rebuild's own: each group's parts' ids and places
    std::vector<std::vector<const LotObject *>> shadow_parts;    // and, if a shadow is worked out afresh, its parts
    // The caller's number for all that the shadows are made from but the view (which objects stand where,
    // facing which way, hidden or not), changing whenever any of it does; 0: not given, and the placed
    // objects are walked each frame for it (0.3 ms a frame for a downtown lot's 500 on the Vita).
    uint64_t shadow_version = 0;
    // A shadow's picture by its code, zoom and brightness (shadow_picture makes its name of them each time,
    // and looks that up in the sprites' store under its lock): kept as the memos' own pointers are.
    std::unordered_map<uint32_t, const Image *> shadow_pictures;
    // The sprite cache's size as last walked (SpriteCache::bytes counts every picture: 0.3-0.6 ms with a
    // downtown lot's in it, the Vita), and the composes since: walked again every eighth. It is asked whether
    // objects far off the screen wait (offscreen_sprite_limit): a quarter of a second late either way, those
    // wait a little longer or a few more are made.
    size_t sprite_bytes_seen = 0;
    int sprite_bytes_age = -1;
    // Debug (TS_SHADOW_KEY_CHECK): the walked number and the given one as last seen, and how often the walked
    // one changed where the given one had not (never, if the given one covers all the walked one reads).
    uint64_t shadow_check_walked = 0, shadow_check_given = 0;
    uint32_t shadow_check_scene = 0;
    int shadow_check_top = 0;
    SlotCache slots;
    PaintStats stats;
};

// A Sim as the simulation has them this frame.
struct LiveSim {
    SimLook look;
    float x = 0, y = 0, z = 0;   // lot space, like objects (tile corner); z in tiles above the ground
    int level = 0;               // 0 ground
    float direction = 0;         // 0-8, north = 0 (between the eight while a walk turns)
    const CharAnimation *animation = nullptr;
    float time_ms = 0;
    bool hold_end = false;          // SimPose::hold_end
    float weight = 1;               // against the layers' (SimPose)
    SimPose::Layer layers[2];       // mixed in: the walk's standing pose and walk-half
    const CharAnimation *carry = nullptr;   // the arm pose holding something (SimPose::carry)
    float head_yaw = 0;                     // SimPose::head_yaw
    float light = 1;                        // SimPose::light
    SimPose::Lamp lamps[6];                 // SimPose::lamps
    int lamp_count = 0;
    uint16_t id = 0;
    uint32_t colour = 0xffffffffu;   // multiplied in (0xAABBGGRR): ghosts are pale and see-through
    uint8_t censor = 0;   // the parts pixelated (the bath, the shower): DrawMesh::part_x's bits, 128 all of them
    PoseLookups::Who who;   // debug (TS_LOOK_DRAWN): the entity this is, for its pose's line; no part of the draw
};

// Debug timing of compose_frame (TS_PROFILE): milliseconds in each part, summed.
class WorkPool;
// The threads that pose the Sims (and draw the objects afresh): the viewer's profile reads its latency.
WorkPool &pose_pool();

struct ComposeProfile {
    double objects_ms = 0, sims_ms = 0, copy_ms = 0;
    double place_ms = 0, redraw_ms = 0, shadows_ms = 0, order_ms = 0;   // parts of objects_ms
    double draw_object_ms = 0, cutaway_ms = 0;                          // parts of redraw_ms
    double setup_ms = 0, pool_start_ms = 0;   // before the placing: the Sims in view and their pose jobs; the pool's start()
    // And: from the pool's start to the placing; from the shadows' end to the poses' finish (the inserts);
    // from the poses' finish to the end (the Sims put among the lot).
    double resets_ms = 0, inserts_ms = 0, sims_place_ms = 0;
    // redraw_ms in finer parts: the per-object loop (entries kept or marked for drawing), the
    // jobs' loop (sprites read ahead checked, batches drawn), the draws placed among the lot.
    double entries_ms = 0, jobs_ms = 0, place_draws_ms = 0;
    // Counts, summed: objects placed, entries made anew (not the same as kept), cutaway checks
    // run, jobs (objects to draw afresh) looked at, of them waiting on their sprites.
    int placed_n = 0, remade_n = 0, cut_calls = 0, jobs_n = 0, jobs_waiting = 0, jobs_offscreen = 0;
    int jobs_instanced = 0;   // objects placed from another's draws (ObjectDrawCache::Appearance)
    int onscreen_left = 0;    // the last compose: objects in the view whose draws are still to come (the pop-in)
    int fresh_stopped = 0;    // composes whose new-view fill-in stopped at the sprite limit (fresh_sprite_limit)
    int frames = 0;
    int objects_drawn = 0;            // objects whose draws were made afresh
    int scenes_kept = 0, scenes_new = 0;   // new scenes whose draws were kept, or all dropped
    // Frames that ran late and did less (g_compose_time_left): Sims left posed as they were, and
    // the shadows left as they were, this frame.
    int lean_frames = 0, sims_deferred = 0, shadows_deferred = 0;
    int sims_out_of_view = 0;   // poses not made: the Sim out of the view (g_pose_out_of_view_every)
    int poses_behind = 0;       // poses started and not waited for (g_pose_async)
    double poses_taken_ms = 0;  // the wait for those of the compose before, at this one's start (of sims_ms)
    int thirds_made = 0;        // third meshes made for them
    int poses_lost = 0;         // poses made and not taken: their Sim's entry was gone by then
    double poses_settled_ms = 0;   // finish_poses' own waits (the frame's end, a draw's start)
    int shadow_rebuilds = 0;   // the shadows made again (their fingerprint changed)
    int shadow_hits = 0, shadow_misses = 0;          // objects' shadows kept or worked out afresh
    double shadow_pre_ms = 0, shadow_loop_ms = 0;    // the groups' pass, the objects' pass
    double shadow_key_ms = 0;                        // each frame's: what the shadows are made from, as a number
    double sprite_bytes_ms = 0;                      // the sprite cache's size walked (of jobs_ms)
    int shadow_key_missed = 0, shadow_key_checked = 0;   // TS_SHADOW_KEY_CHECK: the given number missed a change; frames checked
};
extern ComposeProfile g_compose_profile;
// How much of the frame is left for compose_frame, in ms, set by the caller before each call:
// past it the frame would miss its 30 fps refresh, so compose does less (draws fewer objects
// afresh, poses half the Sims whose pose changed, leaves the shadows for the next frame).
// Under 0: no limit (the PC, and shots, which must come out the same every run).
extern double g_compose_time_left;
// The frame's length the caller paces by, in ms (30: capped at 30 fps; 16: no cap). The objects drawn afresh
// at the usual pace are so many a frame at 30 fps and half as many a frame with no cap: the same a second.
// (By frames alone a heavy lot's far zoom filled in twice as fast uncapped, and its pictures decoded at once
// went from 31-34 MB to 36-40: five run-outs a soak against one; the main Vita, 2026-11-16.)
extern double g_compose_frame_ms;
// The Sims' poses run on the pool's workers under the objects' compose (true), or before it
// (false: TS_POSE_OVERLAP_OFF=1, the remote's "overlap 0"), for an A/B on the Vita.
extern bool g_pose_overlap;
// The poses not waited for: a compose starts them and goes on with the meshes it has, and the next compose
// takes them (each Sim drawn as it stood a frame earlier; a Sim never posed is waited for as before). 0: waited
// for, as before; 1: not, in the console's live frames (the frame has a deadline); 2: in every frame (a
// shot's frames too: for trying on the PC). TS_POSE_ASYNC, the remote's `poseasync`.
extern int g_pose_async;
// The poses started and not yet taken, finished (the caller waits; taking the parts not begun itself). Before
// anything they read can change: the Sims' list, the scene, the characters' library, and at each frame's start.
void finish_poses();
// The same, and what they made forgotten: before their Sims' entries go (an ObjectDrawCache let go).
void drop_poses();
// At most this many Sims posed a frame (6; 12 before 2026-11-17: TS_POSE_CAP, the remote's "posecap <n>");
// 0: none posed again after their first (what the posing costs, by the difference).
extern int g_pose_cap;
// At the far zoom, in a frame with a deadline (the console's live frames): at most this many (4; TS_POSE_CAP_FAR,
// the remote's "posecapfar <n>"; 0: as g_pose_cap). The Sims are a few dozen pixels tall there and a crowd's poses
// are most of what the frame redraws (the user, 2026-11-19: "at far view can be lowered for all").
extern int g_pose_cap_far;
// A Sim out of the view (neither where its last pose drew it, with what floats over its head, nor where it
// stands now, by a margin of its own size) is posed again only every this many frames (30; TS_POSE_OUT_OF_VIEW,
// the remote's "poseout <n>"; 0: every Sim in turn, as before). Sims up to 400 pixels beyond the screen are kept
// posed so they are ready when the view reaches them: at the near zoom that is four times the screen's area,
// and most of a lot's poses were of Sims nobody could see (the user, 2026-11-19).
extern int g_pose_out_of_view_every;
// The Sim the player controls (0 none), set by the viewer before compose_frame: they and the two Sims nearest
// them are posed every frame, ahead of the others' turns (TS_POSE_FIRST_OFF=1: all in turn, as before).
extern uint16_t g_pose_first;

// The last build_lot_scene's parts, in ms (the slow-frame log: what a new scene costs).
struct BuildProfile {
    int faces_made = 0;   // wall faces composited anew (a look not seen before)
    double walls_only_ms = 0, objects_ms = 0;   // the walls phase split: the walls' own draws, the objects'
    double roofs_ms = 0, rooms_ms = 0, grass_ms = 0, order_ms = 0, floors_ms = 0, walls_ms = 0, bounds_ms = 0;
    double painter_ms = 0;   // of rooms_ms: the wall painter made (the cutaway worked out)
    size_t kept = 0;         // draws kept from the scene before (the grass, the lower storeys, the floors)
    bool painter_kept = false;   // the wall painter made from the one before (only the cutaway's level again)
};
extern BuildProfile g_build_profile;

// Sprites come from `sprites`, which must outlive the scene. `room`: the scene this one replaces,
// whose draw list and bounds give theirs their room (a megabyte and more, asked of the heap
// afresh at each rebuild otherwise); left without them.
LotScene build_lot_scene(const Lot &lot, Content &content, SpriteCache &sprites, const PaintOptions &options,
                         PaintStats &stats, LotScene *room = nullptr);

// The grass lists of the four rotations at this zoom made and kept (those not kept already), so
// a camera turn's rebuild finds its ground ready (~40 ms a rotation on the Vita otherwise); how
// many were made. Called as a lot opens, on the thread that builds scenes.
int warm_grass(const Lot &lot, Zoom zoom);
// The kept grass lists let go (memory tight: ~1.1 MB each on the Vita; a turn makes its own again).
void drop_grass_lists();

// The scene's list with the Sims drawn into their slots at `time_ms` of
// their idle animations (what a frame shows when PaintOptions::people_later).
void compose_frame(const LotScene &scene, CharacterLibrary &library, float time_ms, DrawList &out);

// The scene's list with live Sims drawn in on their tiles.
void compose_frame(const LotScene &scene, CharacterLibrary &library, const std::vector<LiveSim> &sims, DrawList &out);

// The same with the objects as they are now (a scene built with
// objects_later): each on its tile, then the Sims there.
// With `view` (scene pixels), Sims standing well outside it aren't drawn at all.
void compose_frame(const LotScene &scene, const Lot &lot, const std::vector<LotObject> &objects, Content &content,
                   SpriteCache &sprites, ObjectDrawCache &cache, const std::vector<LiveSim> &sims, DrawList &out,
                   std::vector<FrameItem> *items = nullptr, std::vector<DrawBounds> *out_bounds = nullptr,
                   const DrawBounds *view = nullptr);

// The frame's list from the last compose_frame's pieces (ObjectDrawCache::frame_inserts): everything on or near
// `view`, or with `areas` (scene pixels) only the draws that touch one of them (by a grid of 32 pixels: a few
// more than touch, never fewer). `for_frame` false: a list for something else (the cursor's pick), the scene's
// frame marks and the timings left alone.
void copy_frame(const LotScene &scene, ObjectDrawCache &cache, DrawList &out, std::vector<DrawBounds> *out_bounds,
                const DrawBounds *view, const std::vector<DrawBounds> *areas = nullptr, bool for_frame = true);

// The bounds of draws [first, last) of `list` (scene pixels); false if there are none.
bool draws_bounds(const DrawList &list, size_t first, size_t last, float &x0, float &y0, float &x1, float &y1);

// The scene drawn in software.
Canvas paint_lot(const Lot &lot, Content &content, const PaintOptions &options, PaintStats &stats);

// The neighbourhood's picture of a lot, as the original makes one when a lot is saved (its
// Thumbnail, into BMP_ 513 with the roof and 512 without): the lot's own ground (no
// road or pavement: tile flag 0x20) and what stands on it, from the default camera at the far
// zoom, a quarter size (8 pixels a tile, as the game's own), transparent round it. No Sims.
// anchor: where the ground's front corner (the box's last tile's far corner) falls in them.
struct LotThumbnail {
    Image closed, open;
    int anchor_x = 0, anchor_y = 0;
    int box[4] = {};   // the tiles drawn
};
bool make_lot_thumbnail(const Lot &lot, Content &content, LotThumbnail &out);
// The tiles of a lot's own ground (not tile flag 0x20), as make_lot_thumbnail draws: false if none.
bool lot_ground_box(const Lot &lot, int box[4]);

// A catalogue picture of the object (every tile of a multi-tile one), facing the
// camera, centred on (cx, cy): at the near zoom, or further out when that is bigger
// than max_w x max_h. False if it has no art.
// `direction` (even, 0-6) is the way it faces; -1 the way the catalogue shows it.
// `graphic`: the object's current graphic (its data 0), -1 for the catalogue's.
// `first`: the nearest zoom tried (the catalogue asks for the medium one, for one size across its list).
bool draw_object_picture(DrawList &out, Content &content, SpriteCache &sprites, const ObjectInfo &info, float cx,
                         float cy, int max_w, int max_h, int direction = -1, int graphic = -1, Zoom first = Zoom::Near, uint64_t dynamic_sprites = 0);
// The way the catalogue shows an object: 4 (towards the camera), or as catalogue_facing says.
int catalogue_facing(const ObjectInfo &info);
// A staircase or one of its tiles: build mode type 3 on the object or on its multi-tile master (the parts'
// own definitions leave the field out). Cached by GUID.
bool is_staircase(Content &content, const ObjectInfo &info);

// An object's picture standing at lot position (x, y), z tiles up, as on the lot: its graphic
// `graphic` (DGRP base + graphic), facing `direction`. For things the game shows as objects that
// aren't on the lot: the build tools' cursors (Cursors.iff: the wall tool's pole, the shovels).
// `owner` goes on the draws. False if it has no art at this zoom.
bool draw_object_at(DrawList &out, const Projector &p, Content &content, SpriteCache &sprites, const ObjectInfo &info,
                    float x, float y, float z, int direction, int graphic, Zoom zoom, int rotation, uint16_t owner = 0);

} // namespace ts
