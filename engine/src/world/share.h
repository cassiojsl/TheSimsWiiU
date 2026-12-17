// Ad hoc Share (docs/ROADMAP.md): a lot, with or without the family living on it, packed on one
// console and unpacked on another, onto the same lot number of the neighbourhood open there. Ours,
// not the original's (which has no such thing): the user's design of 2026-11-11.
//
// The package: the lot's save as it stands (vm/save.cpp's, the same bytes), its picture for the
// neighbourhood's map, what the neighbourhood keeps of the lot (zone, the player's name and
// description, its values), and, when the family comes too, the family (name, money, net worth)
// and each of its Sims as a made Sim is kept (name, bio, bodystring, person data: skills,
// personality, job and its progress), with their tokens and what they feel for each other.
// Of the sender's other neighbours only what a lot's save always holds (each one's person data and
// relationships by number, no names or looks), which the receiver never applies.
//
// On the receiver the family gets a free family number and each Sim a GUID and neighbour id of
// its own there (made Sims, create_sim.h), whatever they were on the sender: the lot's save names
// them by the sender's, so the neighbourhood keeps a note of the arrival (ShareArrival) and the
// save's Sims are swapped as it loads, until the receiver has saved the lot itself. A family
// living on the lot is evicted to the bin, as the neighbourhood's own eviction does.
//
// The tags: the family and each Sim carry a number given at their first share and kept by every
// console they reach (Neighborhood::family_tags, share_tags). A family that arrives where its tag
// is already known replaces its earlier version there: each Sim with a known tag keeps the GUID
// and neighbour id it has there (so what the receiver's own Sims feel for it stays), the family
// is replaced whole (a Sim no longer in it goes), and when it lived on another lot there that
// house stays, empty. Sent back to where it began, it replaces the originals the same way.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "world/neighborhood.h"

namespace ts {

class Content;

struct SharedSim {
    uint64_t tag = 0;
    uint32_t guid = 0;       // on the sender (what the lot's save has it under)
    int16_t neighbor = 0;    // and its neighbour id there
    std::string name, bio;
    std::vector<std::string> body;
    std::vector<int16_t> person_data;
    uint32_t template_guid = 0;   // 0 the template person, else a pet's template
    std::vector<Token> tokens;
    std::map<int, std::vector<int16_t>> relationships;   // with the family's others, by their place in `sims`
    // And with Sims outside the family that the other console may have too: one of the game's own
    // (`guid` and `name`: the same character file there) or one that came by a share (`tag`). Both
    // ways (the game counts a friend only when each is the other's). Anyone else's stays behind.
    struct Outside {
        uint32_t guid = 0;
        uint64_t tag = 0;
        std::string name;
        std::vector<int16_t> to, from;   // this Sim's of the other, and the other's of this Sim
    };
    std::vector<Outside> outside;
};

struct SharedLot {
    uint32_t build = 0;   // the sender's build number (both consoles must run the same)
    int house = 0;
    int zone = 0;         // 0 residential, 1 community
    std::string name, description;   // as the player gave them (empty: none given)
    int objects_value = 0, architecture_value = 0;
    std::vector<uint8_t> lot_file;   // the lot's own file (the house as built, under what the save changes)
    std::vector<uint8_t> save;    // the lot's save
    std::vector<uint8_t> thumb;   // its picture (empty: none)
    uint32_t lot_bytes = 0;       // an offer's: the size of the whole package to come
    // The kinds of object the lot has (its save's, else its file's), each once, with the sender's
    // name for it: the receiver says which it hasn't got (custom content: they would be missing).
    struct Kind {
        uint32_t guid = 0;
        std::string name;
        int16_t pack = -1;   // the pack its files are in (`packs`), -1: the game's own, or not sendable
        std::string file;    // not an object but a floor or a wall of a file of its own (.flr, .wll): the file's name; guid 0
    };
    std::vector<Kind> kinds;
    // Added content the lot uses (custom objects: Content::add_folder's folder), as the sender has
    // it: a folder of that folder with everything in it, or a file of it with its same-named
    // companions (its sounds). The offer names each and says how big it is; the package carries the
    // files of the packs the receiver asked for (its answer's mask: bit i, pack i; 32 at most).
    struct Pack {
        std::string name;      // the folder's name, or the file's
        bool folder = false;
        bool install = false;  // the sender's install's own Downloads folder (where players put mods too), not the added folder
        uint32_t bytes = 0;    // its files' sizes together; 0: too big to send
        struct File {
            std::string name;  // within the folder ('/' between folders), or the file's own name
            std::vector<uint8_t> data;
        };
        std::vector<File> files;
    };
    std::vector<Pack> packs;
    // The Sims the lot's objects hold by neighbour id (a tombstone's ghost: vm::ghost_attribute),
    // named as the friendships outside the family are: one of the game's own (`guid`, `name`) or one
    // that came by a share (`tag`); neither: a Sim made on the sender alone. The receiver puts its
    // own number for that Sim in its place, or none (the exe's "import lot": the ghost stays behind).
    struct Named {
        int16_t neighbor = 0;   // on the sender
        uint32_t guid = 0;
        uint64_t tag = 0;
        std::string name;
    };
    std::vector<Named> named;
    bool with_family = false;
    uint64_t family_tag = 0;
    std::string family_name;
    int budget = 0, net_worth = 0, friends = 0;
    std::vector<SharedSim> sims;
};

// The offer: the package without the lot itself (its file and its save; its picture stays, the
// building the receiver is shown): who and what is coming, sent first, so the receiver can be shown what would be replaced and
// asked before anything is transferred (the user, 2026-11-11). `lot_bytes` says how much follows.
SharedLot share_offer(const SharedLot &lot);
// The sender, once the receiver has answered: the files of the packs in `mask` read into `lot`.
bool fill_packs(const Content &content, SharedLot &lot, uint32_t mask, std::string &error);

// The package's bytes ("TSSH", a version, the parts, a hash of it all at the end), and back: false
// with `error` when it isn't one, is cut short or doesn't match its hash.
void write_share(const SharedLot &lot, std::vector<uint8_t> &out);
bool read_share(const uint8_t *data, size_t size, SharedLot &lot, std::string &error);

// The sender's side: the package of `house` in this neighbourhood. `lot_file` the lot's own file
// (the house's, or the one a family brought in or an earlier share put in its place), `save` the
// lot's save (empty: the lot was never played or built on here, and is its file alone) and `thumb`
// its picture as they are on the card; `objects_value` and `architecture_value` the lot's
// values when the neighbourhood hasn't worked them out (a lot never built on: its file's).
// Gives the family and its Sims their tags when they have none yet (`random` moves on): the caller
// saves the neighbourhood then (`tagged`). Nothing else of the neighbourhood is changed.
bool make_share(Content &content, Neighborhood &hood, int house, bool with_family, std::vector<uint8_t> lot_file,
                std::vector<uint8_t> save, std::vector<uint8_t> thumb, int objects_value, int architecture_value, uint32_t build, uint32_t &random,
                SharedLot &out, bool &tagged, std::string &error);

// The receiver's side. What unpacking does, for the replace screen and the messages after.
struct ShareResult {
    int house = 0;
    int16_t evicted = 0;            // the family living on the lot, sent to the bin (0: none)
    std::string evicted_name;
    int16_t family = 0;             // the family that arrived, as numbered here (0: the lot alone)
    std::string family_name;
    bool replaced = false;          // it was here already (an earlier share): replaced by this version
    int old_house = 0;              // where it lived here, when that is another lot (its house stays, empty)
    std::vector<std::string> new_sims, replaced_sims, removed_sims;   // by name
    std::vector<std::string> missing;   // the kinds of object the lot has that aren't here and don't come with it, by the sender's names
    // Of the kinds that aren't here, those the sender can send: the packs to ask for (the answer's
    // mask), their names and size. And, unpacking: the packs whose files this package brought.
    uint32_t wanted = 0, wanted_bytes = 0;
    std::vector<std::string> wanted_names;
    std::vector<int> brought;
    int friendships = 0;                // the family's with Sims outside it that are here too (kept)
    int named = 0, named_here = 0;      // the Sims the lot's objects hold (tombstones' ghosts), and of them those who are here too
};
// `plan_only`: what would happen, the neighbourhood untouched (an offer will do). Else the neighbourhood is changed
// (the caller then writes the lot's file, save and picture, and the neighbourhood's save). `hood_name`
// the neighbourhood's folder name (the new Sims' GUIDs are made from it and their tags, the same
// whenever the same package is unpacked there). False with `error`: nothing changed.
bool apply_share(Content &content, Neighborhood &hood, const SharedLot &lot, const std::string &hood_name, bool plan_only,
                 ShareResult &result, std::string &error);

} // namespace ts
