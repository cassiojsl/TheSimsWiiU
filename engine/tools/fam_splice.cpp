// Bisecting the PC game's view of our family files: a file's ObjM with some objects' records taken
// from another file's (the same ids and GUIDs), the frames' owner types put into the first file's
// objt order. Every other chunk is the first file's.
//
//   fam_splice <ours.FAM> <donor.iff|.FAM> <out.FAM> <id> [id ...]
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "files/install.h"
#include "files/iff.h"
#include "files/iff_write.h"
#include "files/lot_chunks.h"
#include "files/objm.h"

using namespace ts;

namespace {

struct Loaded {
    std::vector<uint8_t> file;
    IffFile iff;
    std::vector<ObjtEntry> objt;
    ObjmFull full;
    std::vector<std::vector<ObjmToken>> tokens;
};

bool load(const char *path, Loaded &l)
{
    std::string err;
    if (!read_file(path, l.file) || !parse_iff(l.file.data(), l.file.size(), l.iff, err))
        return false;
    const IffChunk *t = l.iff.find("objt", 0), *m = l.iff.find("ObjM", 1);
    if (!t || !m || !parse_objt(l.file.data() + t->offset, t->size, l.objt, err) || !parse_objm_records(l.file.data() + m->offset, m->size, l.full, err))
        return false;
    for (size_t i = 0; i < l.full.records.size() && i < l.full.id_to_type.size(); i++) {
        const uint16_t type = l.full.id_to_type[i].second;
        const ObjtEntry *e = type >= 1 && type <= l.objt.size() ? &l.objt[type - 1] : nullptr;
        ObjmInstance inst;
        std::vector<ObjmToken> tokens;
        if (!e || !decode_objm_instance(l.full, l.full.records[i], e->objd_type, e->name.empty(), inst, err, &tokens, e->guid)) {
            std::printf("%s: record %zu not decoded\n", path, i);
            return false;
        }
        l.tokens.push_back(std::move(tokens));
    }
    return true;
}

} // namespace

int main(int argc, char **argv)
{
    if (argc < 5) {
        std::printf("usage: fam_splice <ours.FAM> <donor> <out.FAM> <id> [id ...]\n");
        return 1;
    }
    Loaded ours, donor;
    if (!load(argv[1], ours) || !load(argv[2], donor)) {
        std::printf("can't read the files\n");
        return 1;
    }
    std::map<uint32_t, uint16_t> our_type;   // GUID -> its place in our objt
    for (size_t i = 0; i < ours.objt.size(); i++)
        if (ours.objt[i].guid)
            our_type[ours.objt[i].guid] = uint16_t(i + 1);
    const uint32_t v = ours.full.version;
    for (int a = 4; a < argc; a++) {
        const int id = std::atoi(argv[a]);
        size_t oi = SIZE_MAX, di = SIZE_MAX;
        for (size_t i = 0; i < ours.full.id_to_type.size(); i++)
            if (ours.full.id_to_type[i].first == id)
                oi = i;
        for (size_t i = 0; i < donor.full.id_to_type.size(); i++)
            if (donor.full.id_to_type[i].first == id)
                di = i;
        if (oi == SIZE_MAX || di == SIZE_MAX) {
            std::printf("id %d: not in both\n", id);
            continue;
        }
        const uint32_t og = ours.objt[ours.full.id_to_type[oi].second - 1].guid, dg = donor.objt[donor.full.id_to_type[di].second - 1].guid;
        if (og != dg) {
            std::printf("id %d: GUIDs differ (%08x, %08x)\n", id, unsigned(og), unsigned(dg));
            continue;
        }
        std::vector<ObjmToken> t = donor.tokens[di];
        // The frames' owner types: the donor's objt places -> ours.
        size_t i = 4 + 2 + (v > 0x18 ? 1 : 0) + 1 + (v == 0x37 ? 1 : 0);
        i += 1 + size_t(t[i].value) + 8 + 73;
        const size_t frames = size_t(t[i].value);
        i += 2;
        for (size_t f = 0; f < frames && i + 5 < t.size(); f++) {
            const size_t nl = size_t(t[i + 3].value), np = size_t(t[i + 4].value);
            const size_t owner = i + 5 + np + nl + 1;
            const int64_t d = t[owner].value;
            uint16_t mapped = ours.full.id_to_type[oi].second;
            if (d >= 1 && size_t(d) <= donor.objt.size())
                if (auto it = our_type.find(donor.objt[size_t(d) - 1].guid); it != our_type.end())
                    mapped = it->second;
            t[owner].value = mapped;
            i = owner + 1;
        }
        ours.tokens[oi] = std::move(t);
        std::printf("id %d (%08x): the donor's record\n", id, unsigned(og));
    }
    const IffChunk *m = ours.iff.find("ObjM", 1);
    uint32_t pad = 0;
    std::memcpy(&pad, ours.file.data() + m->offset, 4);
    std::vector<ObjmToken> trailer;
    decode_objm_trailer(ours.full, trailer);
    const std::vector<uint8_t> objm = write_objm(pad, v, ours.full.id_to_type, ours.tokens, trailer);
    std::vector<IffOutChunk> out;
    for (const IffChunk &c : ours.iff.chunks) {
        if (std::string(c.type) == "rsmp")
            continue;
        IffOutChunk o;
        o.type = c.type;
        o.id = c.id;
        o.flags = c.flags;
        o.label.assign(reinterpret_cast<const char *>(ours.file.data() + c.offset - 64), 64);
        if (&c == m)
            o.body = objm;
        else
            o.body.assign(ours.file.data() + c.offset, ours.file.data() + c.offset + c.size);
        out.push_back(std::move(o));
    }
    const std::vector<uint8_t> bytes = write_iff(out);
    FILE *f = std::fopen(argv[3], "wb");
    if (!f)
        return 1;
    std::fwrite(bytes.data(), 1, bytes.size(), f);
    std::fclose(f);
    std::printf("%s: %zu bytes\n", argv[3], bytes.size());
    return 0;
}
