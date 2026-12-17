// The families the game brings into a neighbourhood the first time it is shown: Unleashed's
// Burbs, Charmings, Goth Srs, Hicks, Kats and the Strays. The install has none of them in
// its neighbourhoods: each UserData*/Patch folder holds them as family files (*.FAM, the same
// six as TemplateFamilyUnleashed), and the exe brings every one in when the neighbourhood's
// screen first comes up (for a neighbourhood
// whose NGBH is older than version 0x45), each through its family import
// (one step reads the file, another brings it in): a new family (the file's id when no
// family has it, else the lowest free), a new character for each of its Sims (a copy of the
// template person, dog or cat with a GUID of its own) with the
// file's bodystring, name, bio and person data, the relationships between them, and the file
// itself moved to Houses/House##.iff: a family file is its house's lot with the family in it.
//
// The engine never writes the game's folders, so here they are made Sims and a made family
// (create_sim.h). The engine's neighbourhood save keeps the family, its Sims' neighbours and a
// mark that each file has been brought in (Neighborhood::imports), not what its Sims are made of
// (names, bios, bodystrings: 18 KB the hourly save needn't carry: the user's went from 9.6 KB to
// 17.6 with the six families, not to 35.3), which is read from the files again at each loading
// (their family chunks alone, without the neighbour table: 0.7-1.4 ms on the PC). The family file is read in
// place of the house's own (Neighborhood::house_files), and its lot's Sims, under the GUIDs they
// had where the file was made, are these (Neighborhood::guid_alias). A house that isn't as the install left it (a family in it, a save
// of ours, built on, named or bulldozed by the player) is not taken: the family waits in the
// bin with its money and its house's worth (the exe evicts whoever is there instead).
//
// Not here yet, the townies the exe makes at the same time and on first entering a house (random
// Sims: Hot Date's family 2000, Vacation's 3000-3009, Superstar's 5000 and 5500, Makin' Magic's
// 6000): they would be
// made Sims of made families too, added to in import_families.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "world/neighborhood.h"

namespace ts {

class Content;

struct ImportResult {
    int families = 0;   // brought in now
    int sims = 0;
    int housed = 0;     // of them, those that took their house
    double ms = 0;      // what it took (the files' reading too)
    std::vector<std::string> lines;   // what happened, a line a file (TS_IMPORTS=1 prints them)
};

// After a neighbourhood and the engine's save of it are loaded (and its made Sims registered):
// brings in the family files not brought in yet, and works out what follows from those that are
// (house_files, guid_alias, each import's path, their Sims made again). `folder` is the neighbourhood's (UserData3);
// the files are its Patch/*.FAM, else the install's TemplateFamilyUnleashed/*.FAM.
// `house_has_save(house)`: whether the engine has a save of that lot (its house then isn't taken).
// TS_IMPORT_OFF=1: nothing is brought in (as before). The caller saves the neighbourhood when
// `families` isn't 0 (else it is brought in again, the same, at the next loading).
// `cache`: a file of the engine's own (beside its saves) keeping what the family files give their
// Sims (name, bio, bodystring, template), written when it lacks one and read at each loading in
// the files' place: walking the six files' chunks for them took 0.3 s a start on the Vita. Empty:
// none, the files read each time.
ImportResult import_families(Content &content, Neighborhood &hood, const std::string &folder,
                             const std::function<bool(int house)> &house_has_save, const std::string &cache = std::string());

// The small face the family file has for one of its Sims (BMP_ <its id there>, 25 x 25, the
// family screens' picture of them), as the file's bytes of a .bmp. False if `guid` isn't a Sim
// brought in or the file hasn't one.
bool imported_face(const Neighborhood &hood, uint32_t guid, std::vector<uint8_t> &bmp);

// The player's own import (the Import button of the main neighbourhood's bar, as the
// exe's): one family file, as the PC game writes one for
// each family at every save of its lot (UserData/Export/<Family>_<id>.FAM), brought in with the
// house it carries. As the exe: the family goes to the lot number in its file, a family living
// there is evicted to the bin (a family away on a trip refuses it), the family file becomes the
// lot (its house as last saved; the engine's save of that lot is the caller's to let go), and its
// Sims are made Sims. Not the exe's (the user's choice, 2026-11-12): a family here of the same
// name with a Sim of the same name is taken for this one's earlier version and replaced: each Sim
// of the same name stays the same Sim (one of the game's own keeps its character, updated from
// the file; one made here keeps its GUID and neighbour id, its look and records updated), the
// others are made new, and those not in the file leave the family.
struct FamilyImportPlan {
    std::string family_name;
    int house = 0;                  // its lot (the file's, when this neighbourhood has it), 0: none (the family to the bin)
    int16_t evicted = 0;            // the family living there now, to the bin
    std::string evicted_name;
    bool vacant_house = false;      // a house nobody lives in is there (else an empty lot)
    bool vacation = false;          // refused: the family there (or the earlier version) is away on a trip
    int16_t replaced = 0;           // the family taken for this one's earlier version (0: none)
    std::vector<std::string> sims;  // the file's Sims, by name
    std::vector<std::string> kept, added, left;   // replacing: the Sims that stay (updated), new ones, and those no longer in the family
    int16_t family = 0;             // applied: the family's id here
};
// What bringing in the family file at `path` would do; false with `error` when it can't be brought in.
bool plan_family_import(Content &content, const Neighborhood &hood, const std::string &path, FamilyImportPlan &plan, std::string &error);
// Brings it in. `stored`: the file's name in the import store (set_import_store), where the
// caller keeps it from now on: the lot's file and its Sims' names, bios and looks are read from it.
// `folder`: the neighbourhood's (UserData3). The caller saves the neighbourhood after.
bool apply_family_import(Content &content, Neighborhood &hood, const std::string &folder, const std::string &path,
                         const std::string &stored, FamilyImportPlan &plan, std::string &error);
// Where the player's imported family files are kept (beside the engine's saves: "<saves>/Imported");
// a record's file "Imported/<name>" is found there.
void set_import_store(const std::string &dir);

} // namespace ts
