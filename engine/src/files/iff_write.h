/*
 * Writing the original's files: an IFF and its resource map, the Arry chunks of a lot.
 * (The PC <-> Vita family files, docs/ROADMAP.md "PC <-> Vita lots", stage 2.)
 */
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ts {

struct IffOutChunk {
    std::string type;               // four characters
    uint16_t id = 0;
    uint16_t flags = 0x10;
    std::string label;              // up to 64 bytes, NUL-padded
    std::vector<uint8_t> body;
};

// A whole IFF: the 64-byte header ("IFF FILE 2.5:TYPE FOLLOWED BY SIZE ... JAMIE DOORNBOS & MAXIS 1",
// the resource map's offset), each chunk (a 76-byte head: type, size with the head, id, flags, label;
// big-endian), and last a resource map ("rsmp" 0) listing every other chunk by type in the order
// the types first appear: its offset, id, flags and label (NUL-ended, padded to an even length),
// as the PC game's own files have it (their map's "size" word is 0 or leftover memory: 0 here).
// Chunks of type "rsmp" given are left out (the map is made again).
std::vector<uint8_t> write_iff(const std::vector<IffOutChunk> &chunks);

// An Arry chunk's body (the lot's grids: altitude, floors, walls, ...): its header (0, width,
// height, stride, `unknown`), then the bytes in runs as the PC game writes them: a run of 8 or
// more equal bytes a skip (a marker with the high bit, the byte, a pad; 32767 at most a marker,
// what is left of a longer run under 8 written as it is), the rest literal (a count, the bytes, a
// pad byte when the count is odd); after a skip the next literal's count follows its pad.
// Read back by parse_arry the same; the PC game's 162 chunks of its nine family files came out
// byte for byte the same (2026-11-12).
std::vector<uint8_t> encode_arry(int width, int height, int stride, int unknown, const std::vector<uint8_t> &data);

// A string chunk's body (STR#, CTSS, uChr, FAMs) in the layout the PC game writes them: format -3
// (0xfffd), the count, each string's language byte, its text and its comment, NUL-ended.
struct StringTable;
std::vector<uint8_t> write_str(const StringTable &table);

} // namespace ts
