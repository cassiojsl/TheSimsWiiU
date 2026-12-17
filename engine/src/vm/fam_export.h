/*
 * A lot of the Vita's written as the PC game's family file (.FAM), for its Import button
 * (docs/ROADMAP.md, "PC <-> Vita lots", stage 2; the layouts: world/fam_file.h, files/objm.h,
 * files/iff_write.h, all proved against the PC's own files by engine/tools/fam_roundtrip).
 */
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "files/chunks.h"

namespace ts {
struct Neighborhood;
struct Image;
namespace vm {

class Vm;

struct FamExportReport {
    int objects = 0, people = 0;        // records written
    int from_base = 0;                  // of them, with the lot file's record as their ground (its fields the engine keeps no track of)
    int sims = 0;                       // the family's Sims
    int tiles = 0, styles = 0;          // the house: tiles written from the lot (walls, floors, ground, water), patterns added to its maps
    int resumed = 0, restarted = 0;     // objects written asleep where they were, and started again at their main
    std::vector<std::string> notes;     // what was left as the lot's file had it, and why
};

// `vm`: the lot, loaded (its file and the engine's save of it), not running. `base`: the lot's own
// file as read (the install's house, or the family file it came in): the chunks this doesn't make
// are kept from it (the house's grids but "objects", the lot's settings, its pictures). `family`:
// the family living there, in `hood`; 0: the house alone, no one in it (a HouseNN.iff for the PC's Houses
// folder). False with `error` when it can't be written.
// `face`: a Sim's face drawn, for those with no picture in a character file (made in Create-A-Sim
// here); the PC's family files carry one for each (25 x 25 on its blue). Unset or false: none.
// `lot_strings`: the house alone as one of the PC game's lot files (.dtl, .mtl, ...): its STR# 2000, the lot's
// name, description and number (the exe's export writes the three into its copy of the house).
// `pictures`: the lot's pictures as it is now, in place of the base file's (the PC's Thumbnail chunks: BMP_ 513
// with the roof and 512 without, 1025 and 1024 the same at half the size, THMB 512 and 1024 where they go on the
// map). Without them a house built on here went to the PC with the pictures of what stood there before: its
// import box and its map showed the old house until the lot was saved there.
struct FamLotPictures {
    Image closed, open;     // with the roof, and with the walls cut away; the same size, clear where alpha is 0
    int32_t thmb[5] = {};   // THMB 512's five numbers
};
bool write_family_file(Vm &vm, const Neighborhood &hood, const std::vector<uint8_t> &base, int16_t family, std::vector<uint8_t> &out,
                       std::string &error, FamExportReport *report = nullptr,
                       const std::function<bool(uint32_t guid, Image &face)> &face = nullptr,
                       const std::vector<std::string> *lot_strings = nullptr, const FamLotPictures *pictures = nullptr);

} // namespace vm
} // namespace ts
