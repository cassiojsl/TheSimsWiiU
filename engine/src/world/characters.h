// The people's 3D content, by the names the game uses: skeletons ("adult"),
// suits ("b004mafit_01", hands "hmro"), meshes, animations and textures,
// loaded from the install on first use and kept.
//
// And what a Sim looks like, read from the "bodystring" (STR# 200) of the
// Sim's character file: skeleton, body and head suits with their textures.
#pragma once

#include <chrono>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <unordered_set>
#include <vector>

#include "core/math3d.h"
#include "files/character.h"
#include "files/chunks.h"
#include "files/content.h"

namespace ts {

struct PoseCache;

class CharacterLibrary {
public:
    explicit CharacterLibrary(Content &content);
    ~CharacterLibrary();

    const CharSkeleton *skeleton(const std::string &name);
    // (A name no file has is said in the log, once a name: "suit not found: ...". Nothing is drawn for it.)
    const Suit *suit(const std::string &name);
    const CharMesh *mesh(const std::string &name);
    // An animation with its keyframes, by its name or its file's name (the first in the file).
    const CharAnimation *animation(const std::string &name);
    // Whether animation(name) would read nothing (it's in, or known missing); and the files it
    // would read next (its bundle, then its .cfp), for reading them ahead: the game's thread then
    // waits a tick for the reader instead of reading the card itself (35-100 ms a tick at Solana).
    bool animation_loaded(const std::string &name);
    std::vector<FileRef> animation_files(const std::string &name);
    const Image *texture(const std::string &name);             // a .bmp by base name
    // A plain white picture, the library's own and never let go: for a mesh whose own texture no file has
    // (the painter's TS_TEXTURE_FLAT).
    const Image *flat_texture();
    // Debug (TS_LOOK_DRAWN): the name a texture of this library was read by; "(flat)" for flat_texture()'s,
    // "(not the library's)" for any other picture.
    std::string texture_name(const Image *image) const;
    // True the first time it is asked about this (a kind and a name, "texture coffeecup"): for saying once in the
    // log that a thing was not found.
    bool first_not_found(const std::string &what);
    // Lets go of the pixels of the textures not in `wanted` (the lot's Sims' looks, lower-case names)
    // nor looked up in the last `recent_seconds`; the Images stay (posed Sims point at them) and
    // texture() reads one in again when asked. Returns them, for the renderer to forget; the pose
    // cache's parts go with them. (128 textures, 18 MB, at Solana: tourists come and go, 2026-11-05.)
    std::vector<const Image *> let_go_textures(const std::unordered_set<std::string> &wanted, double recent_seconds);
    // Lets go of animations until their keyframes are under `budget` bytes: the longest since looked
    // up first, never one in `playing` (a Sim's now) nor one looked up in the last `recent_seconds`.
    // Returns what went, for the VMs' lookup caches to drop; the pose cache's entries for them go too.
    // (They were kept for good: 349, 15.7 MB, after a home and a downtown lot, 2026-11-05.)
    std::vector<const CharAnimation *> let_go_animations(size_t budget, double recent_seconds,
                                                         const std::unordered_set<const CharAnimation *> &playing);
    // Debug (the memory line): the animations kept and their keyframes' size.
    size_t animations_kept() const { return animations_.size(); }
    size_t animation_bytes() const;
    // And the people's textures and meshes (count, bytes).
    size_t textures_kept() const { return textures_.size(); }
    size_t texture_bytes() const;
    size_t meshes_kept() const { return meshes_.size(); }
    size_t mesh_bytes() const;
    // What draw_sim works out once and keeps (it points into this library).
    PoseCache &pose_cache() { return *pose_cache_; }
    // Held while looking things up (and so reading files) for Sims posed on several threads
    // at once: the library and its pose cache are one thread's at a time.
    std::recursive_mutex &lock() { return lock_; }
    // How many times textures or animations were let go: a pose's lookups kept from before
    // (PoseLookups, sim_painter.h) hold only while this is the same. Read without the lock.
    unsigned let_go_count() const { return let_go_count_.load(std::memory_order_relaxed); }

private:
    // A character file by base name ("adult-skeleton", "hmro"), text or binary.
    // (`reads`: one added for each file it read from the card, for the searches' own count.)
    const CharacterFile *character_file(const std::string &base, int *reads = nullptr);
    // An accessory suit ("suit-trashbag") found by the suit names inside the accessory files.
    const Suit *accessory_suit(const std::string &name);

    const Suit *suit_lookup(const std::string &name);   // suit()'s search
    std::set<std::string> suits_not_found_;              // the names already said as not found
    std::unique_ptr<Image> flat_;                        // flat_texture()'s
    Content &content_;
    std::map<std::string, const Suit *> accessory_suits_;   // by folded suit name; null: tried, missing
    // A suit in a file not named after it (B634FA_Petrova.cmx holds B634FAFitlgt_Petrova): found by
    // looking in the files with its first four letters and its last word, once a name.
    const Suit *suit_elsewhere(const std::string &name);
    std::map<std::string, const Suit *> elsewhere_suits_;   // by folded suit name; null: tried, missing
    std::map<std::string, std::unique_ptr<CharacterFile>> files_;   // null: tried, missing
    std::map<std::string, std::unique_ptr<CharMesh>> meshes_;
    struct KeptAnimation {
        std::unique_ptr<CharAnimation> anim;   // null: tried, missing
        std::chrono::steady_clock::time_point used;   // last looked up
    };
    std::map<std::string, KeptAnimation> animations_;
    std::map<std::string, std::unique_ptr<Image>> textures_;
    std::map<std::string, std::chrono::steady_clock::time_point> texture_used_;   // last looked up
    std::unique_ptr<PoseCache> pose_cache_;
    std::atomic<unsigned> let_go_count_{ 0 };
    // Recursive: the painter holds it round its lookups, which lock it again; the simulation's
    // thread takes it for animations. Not held while a file is read.
    mutable std::recursive_mutex lock_;
};

struct SimLook {
    std::string skeleton;   // "adult" or "child"
    // Each suit with the textures its meshes take: mesh tag ("BODY",
    // "HEAD-HEAD", as the mesh name ends) -> texture name.
    struct Part {
        std::string suit;
        std::map<std::string, std::string> textures;
    };
    std::vector<Part> parts;   // body, head, hands (the open pair: hands[0])
    char gender = 'm';         // 'm', 'f'
    bool child = false;
    std::string tone = "lgt";  // skin: lgt, med, drk
    // The hands for each gesture the animations set (the exe's person data 22 left, 23 right;
    // FreeSO SimHandGesture): 0 open, 1 pointing, 2 fist, 3 none (the puppets), 4 the bodystring's
    // fifth pair; each left then right, from the bodystring's entries 17-26 (as the exe).
    // An empty suit: no hand. `hands_fixed`: the outfit's own hands whatever the gesture (formal
    // wear's gloves, entries 28-29).
    Part hands[5][2];
    bool hands_fixed = false;
    // The two hand parts in `parts` set to these gestures (none removed: an empty suit draws nothing).
    void set_hands(int left, int right);
};

// draw_sim's look-ups by name, made once: bones by index (each bone's parent, an
// animation's motions, a mesh's bindings), the skeleton's rest pose, and a look part's
// meshes with their textures (and the problems finding them, as draw_sim reports them).
struct PoseCache {
    std::map<const CharSkeleton *, std::vector<int>> parents;
    std::map<const CharSkeleton *, int> pelvis;   // its PELVIS bone (else the first)
    std::map<const CharSkeleton *, std::vector<int>> censor_bones;   // DrawMesh::part_x's, -1 if none
    std::map<const CharSkeleton *, std::vector<Transform>> rest;
    std::map<std::pair<const CharAnimation *, const CharSkeleton *>, std::vector<int>> motion_bones;
    std::map<std::pair<const CharMesh *, const CharSkeleton *>, std::vector<int>> binding_bones;
    struct Mesh {
        const CharMesh *mesh;
        const Image *texture;
    };
    struct Part {
        SimLook::Part part;
        std::vector<Mesh> meshes;
        std::string problem;
    };
    std::multimap<uint64_t, Part> parts;   // by a hash of the part's names
};

// Reads the look of the Sim whose character object this is. False if it has no bodystring.
// `outfit` is what the game's code dresses them in (Change Suit, person data
// 8): 0 everyday, 1 naked, 2 swimwear, 3 work, 4 formal, 5 bedtime, 6-7 the electrocuted
// skeleton, 8-16 House Party's costumes, 17-18 bought winter and high fashion, 19-37 Superstar's
// roles, 38-60 Makin' Magic's (as the exe's). Those the Sim has no clothes for are
// the everyday ones. Work (3) is the uniform of their career level (work.iff's CARR: meshes and
// skin named with $g gender, $b body, $c skin tone). `variant` is person data 21: which costume
// of the trunk's kind, and the mummy's state.
struct JobUniform {
    std::string male, female, skin;
};
bool read_sim_look(Content &content, const ObjectInfo &person, SimLook &out, int outfit = 0,
                   const JobUniform *uniform = nullptr, int variant = 0);

// A Sim's bodystring as it stands: changed in play (content.body_strings), a made Sim's own, or
// the character file's STR# 200. Empty if it has none.
std::vector<std::string> sim_body_strings(Content &content, const ObjectInfo &person);

} // namespace ts
