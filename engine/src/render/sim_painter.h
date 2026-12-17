// Draws a Sim: the skeleton posed (bind pose or an animation frame), each
// suit's meshes skinned to its bones, lit, and turned into textured
// triangles in the lot's projection, sorted back to front.
#pragma once

#include <string>

#include "render/draw_list.h"
#include "render/projection.h"
#include "world/characters.h"

namespace ts {

// Debug timing of the Sims' poses (draw_sim_mesh), summed over all threads since last taken: the
// microseconds of each part of a pose (the library lookups, the bones, skinning, projecting and
// lighting the vertices, the triangles, their sort, the copy out), the poses and triangles made.
struct PoseProfile {
    uint64_t us[7] = {};
    uint64_t copy_us[4] = {};   // of the copy: the censor's points, the kept triangles, the depth list, the colour list
    uint64_t poses = 0, triangles = 0;
};
PoseProfile take_pose_profile();
// The poses' projecting and lighting four vertices at a time on the Vita (NEON; to about the last bit of a float):
// TS_POSE_NEON_OFF=1, the remote's "poseneon 0": one at a time.
extern bool g_pose_neon;

// What draw_sim_mesh resolves by name for one Sim (its skeleton, suits, meshes, textures, the
// bones each animation moves), kept by the caller between that Sim's poses: resolved again only
// when the look or an animation changes, or the library let something go (its let_go_count), or a
// texture's pixels went. The lookups, under the library's lock that the game's thread holds too,
// were 0.93 ms of a 3.3 ms pose on the Vita with three threads posing (2026-11-07).
struct PoseLookups {
    uint64_t look_key = 0;            // the look (skeleton and parts) these were made for; 0: none
    unsigned let_go = 0;              // CharacterLibrary::let_go_count() then
    const void *animation = nullptr, *layers[2] = { nullptr, nullptr }, *carry = nullptr;
    const CharSkeleton *skeleton = nullptr;
    const std::vector<Transform> *rest = nullptr;
    const std::vector<int> *parents = nullptr, *censor = nullptr;
    const std::vector<int> *motion_bone = nullptr, *carry_bone = nullptr, *layer_bone[2] = { nullptr, nullptr };
    int pelvis = 0;
    struct Use {
        const CharMesh *mesh;
        const Image *texture;
        const std::vector<int> *bones;
    };
    std::vector<Use> uses;
    std::string problem;   // what was missing (reported each pose, as when resolved)
    // Debug (TS_LOOK_DRAWN, see look_drawn()): who the next pose is of, set by the caller before it (the
    // viewer fills LiveSim::who from the entity), and what the last line said of this Sim. Read and written
    // by the pose alone, and only with the switch on.
    struct Who {
        bool known = false;       // filled from an entity (a pose of anything else says nothing)
        uint16_t id = 0;          // the entity's id
        uint32_t serial = 0;      // and its serial (Entity::serial: the look table's key)
        uint32_t guid = 0;        // its person object
        int16_t neighbour = -1;   // the neighbourhood's record of that guid (Neighbor::id); -1: none
        int16_t outfit = 0;       // person data 8 at the snapshot
        uint32_t tick = 0;        // the game's tick at the snapshot
    } who;
    uint64_t logged = 0;       // what the last line was about (the look asked for, what it was drawn from, who)
    uint32_t logged_poses = 0; // poses since that line
};

// Debug: TS_LOOK_DRAWN (env.txt on the console). For a report of one person drawn as another, with nothing
// wrong in either's data (the console, 2026-12-07; not reproduced on the PC). 0: off. 1: for each person on
// the lot, one line whenever who it is, the look its pose was asked for, or the meshes and textures the pose
// was actually drawn from change, and again every 600 poses; and one line for each look read afresh from
// the body strings (the viewer). 2: a line every pose. The line is made from the list the pose's triangles
// are taken from (each mesh and its texture, whether it came from the Sim's kept lookups or was resolved by
// name), not from the look beside it:
//   look drawn: #18 serial 453 neighbour 12 guid 0x7A3B1C02 data8 0 tick 20215 | asked adult; b004fafit_01[BODY=...];
//   c003fa_longhair[HEAD-HEAD=...] | drawn (kept) on adult: xskin-b004fafit_01-PELVIS-BODY=b004fafitmed_fatale01; ...
// Off, it costs one test a pose; on, a few dozen integer operations a pose and a line at a change.
int look_drawn();
// A look as that line gives it: "skeleton; suit[TAG=texture,...]; suit[...]" (parts with no suit left out).
std::string look_drawn_text(const SimLook &look);

struct SimPose {
    const CharAnimation *animation = nullptr;   // null: the skeleton's bind pose
    float time_ms = 0;
    // More animations mixed in, each with its weight against `weight` (the walk: the standing
    // pose, walk-full and walk-half, as the original mixes them; FreeSO StartWalkAnimation).
    struct Layer {
        const CharAnimation *animation = nullptr;
        float time_ms = 0, weight = 0;
    };
    float weight = 1;
    Layer layers[2];
    // The main animation held at its last frame past its end instead of round to its first
    // (one the game plays: it loops those itself; one that has ended is a tick or two past it).
    bool hold_end = false;
    // The carry pose (a2o-rarm-carry-loop, or the game's own): over the rest, the bones it moves
    // take its first frame (FreeSO VMAvatar's CarryAnimationState), so the arm holds the plate.
    const CharAnimation *carry = nullptr;
    // The head (and what hangs from it) turned about the up axis, radians, + to the left.
    float head_yaw = 0;
    // The light the Sim stands in (the original's L: its tile's light, 0.5 to 1 by day, to 0.8
    // otherwise): the ambient and the strength of the light from the camera's side.
    float light = 1;
    // The lit lamps of its room shining on it (up to 6): towards each from the Sim (lot space, z
    // up, not normalized) and how strongly (0-1, by distance).
    struct Lamp {
        float dx = 0, dy = 0, dz = 0, strength = 0;
    };
    Lamp lamps[6];
    int lamp_count = 0;
    // Drawn where it stands whatever the animation's root motion (the Create-A-Sim preview:
    // "a2o-cas-wave" and the like walk across the window otherwise).
    bool in_place = false;
};

// Draws the Sim standing at lot point (x, y, z) (z in tiles), facing
// `direction` (0-7, the objects' convention). Returns false and says why if
// something it needs is missing. `colour` (0xAABBGGRR) is multiplied in: a
// ghost is pale and see-through.
bool draw_sim(DrawList &out, const Projector &p, CharacterLibrary &library, const SimLook &look, float x, float y,
              float z, float direction, const SimPose &pose, std::string &problem, uint32_t colour = 0xffffffffu);
// The same triangles kept together as one mesh (the lot's frame draws each Sim so).
bool draw_sim_mesh(DrawMesh &out, const Projector &p, CharacterLibrary &library, const SimLook &look, float x, float y,
                   float z, float direction, const SimPose &pose, std::string &problem, uint32_t colour = 0xffffffffu,
                   PoseLookups *lookups = nullptr);

// A close-up of the Sim at `scale` times the near zoom, centred on screen point
// (cx, cy): the head alone (the pie menu's middle) or the whole Sim. `facing` as
// draw_sim's direction but it may lie between two (3 looks at the camera in its
// default angle), `pitch` tilts it up (radians).
// `mesh_filter`: only the suits' meshes whose name has it are drawn (a pet's head: "-HEAD", the
// head mesh of its coat; pets have no head part of their own).
bool draw_sim_portrait(DrawList &out, CharacterLibrary &library, const SimLook &look, float cx, float cy, float scale,
                       float facing, float pitch, const SimPose &pose, bool head_only, std::string &problem,
                       const char *mesh_filter = nullptr, const SimPose *anchor = nullptr);   // (anchor: the pose it is placed by)

// The game's portrait of a Sim (the live mode panel, family pictures): the whole head
// front on, filling most of the square (x, y, size), centred.
// How draw_sim_face frames the head: its turn and pitch, how much of the square the head's
// height takes, and where its bottom (the jaw) sits. Fitted 2026-11-12 (the viewer's TS_FACE_FIT)
// to ten shipped Sims' own pictures, drawn by the game: the portrait (BMP_ 2002, straight on, the
// face filling it) and the relationship picture (BMP_ 2003, turned). Before: the whole head small
// in the square, turned a little (the user: "the avatars of our created sims don't match").
struct FaceFraming {
    float facing = 2.995f, pitch = 0.28f;
    float fill = 1.15f;      // the head's height over the square's
    float bottom = 1.035f;   // the head's bottom, down the square
    float shift = 0.022f;    // across, a share of the square
    bool by_height = false;  // sized by the height alone (the hair or ears may run off the sides)
};
FaceFraming &face_framing();          // the portrait's (changeable: TS_FACE_FIT)
const FaceFraming &relation_framing(); // the relationship picture's, turned
bool draw_sim_face(DrawList &out, CharacterLibrary &library, const SimLook &look, int x, int y, int size,
                   std::string &problem, const FaceFraming *framing = nullptr);
// The game's pictures of a Sim have less contrast than ours drawn: each channel as theirs from
// ours (fitted the same day: about 0.82 x + 12). TS_FACE_TONE_OFF=1: as drawn.
void tone_like_portraits(Image &img);

// A standing idle for this kind of Sim, if the install has one.
const CharAnimation *standing_idle(CharacterLibrary &library, const SimLook &look);

} // namespace ts
