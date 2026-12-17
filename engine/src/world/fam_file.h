/*
 * The original's family files (.FAM), field for field: what the PC game writes into its
 * UserData/Export at every save of a family's lot, and reads back from UserData/Import
 * (docs/ROADMAP.md, "PC <-> Vita lots"; as the exe writes and reads them).
 * Every field is kept, unknown ones too, so that what is read is written back the same
 * (engine/tools/fam_roundtrip checks it against the PC's own files).
 */
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ts {

// NBRS: the neighbour table ("0, 0x49, SRBN", a count, then each slot: present or not, and if
// it is the neighbour's record). A Sim's record sits at slot id - 1.
struct NbrsRecord {
    bool present = false;
    int32_t version = 0;      // 0xA: with `extra`
    int32_t extra = 0;
    std::string name;         // NUL-ended, padded to an even length with the NUL
    uint8_t name_pad = 0;     // the pad byte as it was (the PC's is sometimes leftover memory)
    int32_t unknown1 = 0;
    int32_t person_mode = 0;  // > 0: person data follows (0x50 values for version 4, else 0x100)
    std::vector<int16_t> person_data;
    int16_t id = 0;
    uint32_t guid = 0;
    int32_t unknown2 = 0;
    struct Relationship {
        int32_t unknown = 0;
        int32_t key = 0;      // the other neighbour's id
        std::vector<int32_t> values;
    };
    std::vector<Relationship> relationships;
};
struct NbrsTable {
    int32_t zero = 0, version = 0x49;
    std::vector<NbrsRecord> slots;
};
bool read_nbrs(const uint8_t *data, size_t size, NbrsTable &out);
std::vector<uint8_t> write_nbrs(const NbrsTable &table);

// FAMI <family id>: "0, 9, IMAF", the house, the family's number, money, net worth, friends, an
// unknown, its Sims' GUIDs, and four zeros.
struct FamiRecord {
    int32_t zero = 0, version = 9;
    int32_t house = 0, number = 0, budget = 0, net_worth = 0, friends = 0, unknown = 1;
    std::vector<uint32_t> members;
    std::vector<int32_t> tail = { 0, 0, 0, 0 };
};
bool read_fami(const uint8_t *data, size_t size, FamiRecord &out);
std::vector<uint8_t> write_fami(const FamiRecord &f);

// FINV 2: the family's Sims' inventories ("0, 0x49, VNIF", a count, each: present, the neighbour
// id, a count, and that many (kind, GUID, count) entries).
struct FinvTable {
    int32_t zero = 0, version = 0x49;
    struct Sim {
        int32_t present = 1;
        int16_t id = 0;
        struct Entry {
            int32_t kind = 0;
            uint32_t guid = 0;
            int16_t count = 0;
        };
        std::vector<Entry> entries;
    };
    std::vector<Sim> sims;
};
bool read_finv(const uint8_t *data, size_t size, FinvTable &out);
std::vector<uint8_t> write_finv(const FinvTable &t);

// EXPi 0: "0, 0x3f, iPXE", the family's id, up to eight Sims' neighbour ids (0 ends), the language (1 English).
struct ExpiRecord {
    int32_t zero = 0, version = 0x3f;
    int16_t family = 0;
    int16_t sims[8] = {};
    uint8_t language = 1;
};
bool read_expi(const uint8_t *data, size_t size, ExpiRecord &out);
std::vector<uint8_t> write_expi(const ExpiRecord &e);

} // namespace ts
