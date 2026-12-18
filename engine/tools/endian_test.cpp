// Checks that the file formats come out and read back the same on a big-endian host (the Wii U's
// PowerPC) as on a little-endian one (the PC, the Vita). Needs no game data: it writes the
// original's family-file chunks, a string table, an Arry and an IFF, compares fixed bytes with
// what the PC game writes, reads everything back, and prints a hash of all it wrote. Run on both
// kinds of host, the hash must be the same.
//
//   endian_test            prints "ok <hash>", or what failed (exit code 1)

#include "core/bytes.h"
#include "core/endian.h"
#include "files/chunks.h"
#include "files/iff.h"
#include "files/iff_write.h"
#include "files/lot_chunks.h"
#include "world/fam_file.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace ts;

static int failures = 0;
static uint32_t hash = 2166136261u;

static void check(bool ok, const char *what)
{
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        failures++;
    }
}

static void mix(const std::vector<uint8_t> &b)
{
    for (uint8_t c : b)
        hash = (hash ^ c) * 16777619u;
}

int main()
{
    // The helpers themselves.
    const uint8_t le[8] = { 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08 };
    check(load_le16(le) == 0x0201, "load_le16");
    check(load_le32(le) == 0x04030201u, "load_le32");
    check(load_le64(le) == 0x0807060504030201ull, "load_le64");
    uint8_t out[8] = {};
    store_le32(out, 0x04030201u);
    check(out[0] == 1 && out[3] == 4, "store_le32");
    uint16_t pair[2];
    copy_le(pair, le, 2, 2);
    check(pair[0] == 0x0201 && pair[1] == 0x0403, "copy_le");
    ByteReader r(le, 8);
    check(r.u32le() == 0x04030201u && r.u32be() == 0x05060708u, "ByteReader");
    const uint8_t one[4] = { 0x00, 0x00, 0x80, 0x3f };   // 1.0f
    check(load_lef32(one) == 1.0f, "load_lef32");

    // FAMI: fixed bytes, as the PC game's little-endian file has them.
    FamiRecord fami;
    fami.house = 3;
    fami.budget = 20000;
    fami.members = { 0x12345678u };
    const std::vector<uint8_t> fami_bytes = write_fami(fami);
    mix(fami_bytes);
    check(fami_bytes.size() >= 16 && fami_bytes[4] == 9 && fami_bytes[5] == 0 && fami_bytes[12] == 3 && fami_bytes[15] == 0,
          "FAMI written little-endian");
    FamiRecord fami_back;
    check(read_fami(fami_bytes.data(), fami_bytes.size(), fami_back), "FAMI read");
    check(fami_back.house == 3 && fami_back.budget == 20000 && fami_back.members.size() == 1 &&
              fami_back.members[0] == 0x12345678u,
          "FAMI round trip");

    // NBRS with person data and a relationship.
    NbrsTable nbrs;
    NbrsRecord n;
    n.present = true;
    n.version = 0xA;
    n.name = "Bella";
    n.person_mode = 1;
    n.person_data.assign(0x100, 0);
    n.person_data[5] = -1234;
    n.id = 7;
    n.guid = 0xCAFEBABEu;
    n.relationships.push_back({ 0, 9, { 50, -20 } });
    nbrs.slots.push_back(n);
    const std::vector<uint8_t> nbrs_bytes = write_nbrs(nbrs);
    mix(nbrs_bytes);
    NbrsTable nbrs_back;
    check(read_nbrs(nbrs_bytes.data(), nbrs_bytes.size(), nbrs_back), "NBRS read");
    check(nbrs_back.slots.size() == 1 && nbrs_back.slots[0].guid == 0xCAFEBABEu && nbrs_back.slots[0].id == 7 &&
              nbrs_back.slots[0].person_data.size() == 0x100 && nbrs_back.slots[0].person_data[5] == -1234 &&
              nbrs_back.slots[0].relationships.size() == 1 && nbrs_back.slots[0].relationships[0].values[1] == -20,
          "NBRS round trip");
    check(write_nbrs(nbrs_back) == nbrs_bytes, "NBRS written back the same");

    // A string table and an Arry, inside an IFF.
    StringTable table;
    table.format = -3;
    table.items.push_back({ 1, "Hello", "a comment" });
    table.items.push_back({ 3, "Bonjour", "" });
    std::vector<uint8_t> arry_data(64 * 64, 0);
    for (size_t i = 0; i < arry_data.size(); i += 7)
        arry_data[i] = uint8_t(i);
    std::vector<IffOutChunk> chunks(2);
    chunks[0].type = "STR#";
    chunks[0].id = 128;
    chunks[0].label = "strings";
    chunks[0].body = write_str(table);
    chunks[1].type = "ARRY";
    chunks[1].id = 1;
    chunks[1].body = encode_arry(64, 64, 1, 0, arry_data);
    const std::vector<uint8_t> iff = write_iff(chunks);
    mix(iff);
    IffFile file;
    std::string error;
    check(parse_iff(iff.data(), iff.size(), file, error), "IFF read");
    const IffChunk *str = file.find("STR#", 128);
    check(str && str->label == "strings", "IFF chunk found");
    if (str) {
        StringTable back;
        check(parse_str(iff.data() + str->offset, str->size, back, error), "STR# read");
        check(back.items.size() == 2 && back.items[0].value == "Hello" && back.items[1].value == "Bonjour" &&
                  back.items[1].language == 3,
              "STR# round trip");
    }
    if (const IffChunk *a = file.find("ARRY", 1)) {
        LotArray back;
        check(parse_arry(iff.data() + a->offset, a->size, back, error) && back.data == arry_data, "Arry round trip");
    } else {
        check(false, "Arry chunk found");
    }

    if (failures) {
        std::printf("%d failed\n", failures);
        return 1;
    }
    std::printf("ok %08x\n", hash);
    return 0;
}
