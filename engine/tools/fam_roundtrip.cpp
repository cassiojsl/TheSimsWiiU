// The family files' writer checked against the PC game's own files (docs/ROADMAP.md, "PC <-> Vita
// lots", stage 2): each chunk the engine can write is read, written back and compared byte for byte.
//   fam_roundtrip <file.FAM | HouseNN.iff> [-v]
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "files/iff.h"
#include "files/lot_chunks.h"
#include "files/objm.h"
#include "files/iff_write.h"
#include "files/chunks.h"
#include "world/fam_file.h"
#include "core/bytes.h"

namespace {

bool read_all(const char *path, std::vector<uint8_t> &out)
{
    FILE *f = std::fopen(path, "rb");
    if (!f)
        return false;
    std::fseek(f, 0, SEEK_END);
    out.resize(size_t(std::ftell(f)));
    std::fseek(f, 0, SEEK_SET);
    const bool ok = std::fread(out.data(), 1, out.size(), f) == out.size();
    std::fclose(f);
    return ok;
}

// Where two byte strings first differ, or -1.
long first_difference(const uint8_t *a, size_t an, const std::vector<uint8_t> &b)
{
    const size_t n = an < b.size() ? an : b.size();
    for (size_t i = 0; i < n; i++)
        if (a[i] != b[i])
            return long(i);
    return an == b.size() ? -1 : long(n);
}

} // namespace

int main(int argc, char **argv)
{
    using namespace ts;
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <file.FAM | HouseNN.iff> [-v]\n", argv[0]);
        return 2;
    }
    const bool verbose = argc > 2 && std::strcmp(argv[2], "-v") == 0;
    std::vector<uint8_t> file;
    if (!read_all(argv[1], file)) {
        std::fprintf(stderr, "can't read %s\n", argv[1]);
        return 1;
    }
    IffFile iff;
    std::string err;
    if (!parse_iff(file.data(), file.size(), iff, err)) {
        std::fprintf(stderr, "not an IFF: %s\n", err.c_str());
        return 1;
    }
    int bad = 0;
    // ObjM: every record decoded to its fields and encoded again; then the whole chunk.
    const IffChunk *objt_c = iff.find("objt", 0);
    const IffChunk *objm_c = iff.find("ObjM", 1);
    if (objt_c) {   // objt read as the exe reads it: entries until a GUID of 0, ending at the chunk's end
        const uint8_t *p = file.data() + objt_c->offset;
        const size_t n = objt_c->size;
        uint32_t version = 0;
        if (n >= 12)
            std::memcpy(&version, p + 4, 4);
        size_t r = 12;
        int entries = 0;
        const char *how = "ran past the chunk's end (no GUID 0 to end it)";
        while (r + 4 <= n) {
            uint32_t guid;
            std::memcpy(&guid, p + r, 4);
            r += 4;
            if (!guid) {
                how = r == n ? "ends at the chunk's end" : "ends before the chunk's end";
                break;
            }
            r += (version > 0 ? 8 : 0) + 2 + (version >= 2 ? 2 : 0);
            size_t len = 0;
            while (r + len < n && p[r + len])
                len++;
            r += len + 1 + (len % 2 == 0 ? 1 : 0) + (version >= 3 ? 4 : 0);
            entries++;
        }
        std::printf("objt (v%u, read as the exe): %d entries, %s\n", unsigned(version), entries, how);
        bad += std::strcmp(how, "ends at the chunk's end") == 0 ? 0 : 1;
    }
    if (objt_c && objm_c) {
        std::vector<ObjtEntry> objt;
        parse_objt(file.data() + objt_c->offset, objt_c->size, objt, err);
        ObjmFull full;
        const uint8_t *body = file.data() + objm_c->offset;
        if (!parse_objm_records(body, objm_c->size, full, err)) {
            std::printf("ObjM: can't be split: %s\n", err.c_str());
            return 1;
        }
        std::vector<std::vector<ObjmToken>> all;
        int same = 0, differ = 0, undecoded = 0;
        for (size_t i = 0; i < full.records.size() && i < full.id_to_type.size(); i++) {
            const uint16_t type = full.id_to_type[i].second;
            const ObjtEntry *t = type >= 1 && type <= objt.size() ? &objt[type - 1] : nullptr;
            ObjmInstance inst;
            std::vector<ObjmToken> tokens;
            std::string e;
            if (!t || !decode_objm_instance(full, full.records[i], t->objd_type, t->name.empty(), inst, e, &tokens, t->guid)) {
                undecoded++;
                std::printf("ObjM record %zu (%s): not decoded: %s\n", i, t ? t->name.c_str() : "?", e.c_str());
                all.push_back({});
                continue;
            }
            if (verbose && i < 40) {   // the fields after the known ones
                std::string tail;
                bool after = false;
                for (const ObjmToken &k : tokens) {
                    if (k.kind == '|')
                        after = true;
                    else if (after)
                        tail += " " + std::to_string(k.value);
                }
                std::printf("ObjM record %zu (%s, objd type %d): after the known fields:%s\n", i, t->name.c_str(), int(t->objd_type), tail.c_str());
                for (const ObjmToken &k : tokens)
                    if (k.kind == '|') {   // the bits from there to the record's end
                        const std::vector<uint8_t> &b = full.records[i].bytes;
                        std::string bitsline;
                        for (size_t at = size_t(k.value); at < b.size() * 8; at++) {
                            bitsline += char('0' + ((b[at / 8] >> (7 - at % 8)) & 1));
                            if (at % 8 == 7)
                                bitsline += ' ';
                        }
                        std::printf("   from bit %lld of %zu: %s\n", (long long)k.value, b.size() * 8, bitsline.c_str());
                    }
            }
            if (const char *dump = std::getenv("TS_DUMP_RECORD"); dump && (std::atoi(dump) == int(i) || std::string(dump) == "all")) {   // one record's fields, in order
                std::printf("record %zu id %d (%s, objd type %d, guid %08x):", i, int(full.id_to_type[i].first), t->name.c_str(), int(t->objd_type), unsigned(t->guid));
                for (const ObjmToken &k : tokens) {
                    if (k.kind == 's' || k.kind == 't')
                        std::printf(" \"%s\"", k.text.c_str());
                    else if (k.kind == '|')
                        std::printf(" |");
                    else
                        std::printf(" %lld", (long long)k.value);
                }
                std::printf("\n");
            }
            const std::vector<uint8_t> again = encode_objm_record(tokens, full.records[i].odd);
            const std::vector<uint8_t> &orig = full.records[i].bytes;
            const long d = first_difference(orig.data(), orig.size(), again);
            if (d < 0) {
                same++;
            } else {
                differ++;
                if (verbose || differ <= 8)
                    std::printf("ObjM record %zu (%s, objd type %d, %s, %zu fields): %zu bytes, written %zu, first difference at %ld\n", i,
                                t->name.c_str(), int(t->objd_type), full.records[i].odd ? "odd" : "even", tokens.size(), orig.size(),
                                again.size(), d);
                if (verbose && orig.size() == again.size()) {   // every byte that differs, the original's and ours
                    std::printf("   differing bytes:");
                    for (size_t k = 0; k < orig.size(); k++)
                        if (orig[k] != again[k])
                            std::printf(" @%zu %02x/%02x", k, orig[k], again[k]);
                    std::printf("\n");
                }
                if (verbose) {
                    std::printf("   original tail:");
                    for (size_t k = orig.size() > 8 ? orig.size() - 8 : 0; k < orig.size(); k++)
                        std::printf(" %02x", orig[k]);
                    std::printf("\n   written tail: ");
                    for (size_t k = again.size() > 8 ? again.size() - 8 : 0; k < again.size(); k++)
                        std::printf(" %02x", again[k]);
                    std::printf("\n");
                }
            }
            all.push_back(std::move(tokens));
        }
        // The "objects" grids (Arry 3, 103): what each tile holds, against the records' places.
        if (std::getenv("TS_GRID_CHECK")) {
            for (uint16_t gid : { uint16_t(3), uint16_t(103) }) {
                const IffChunk *g = iff.find("Arry", gid);
                LotArray a;
                if (!g || !parse_arry(file.data() + g->offset, g->size, a, err))
                    continue;
                const int level = gid == 3 ? 1 : 2;
                std::map<int, std::vector<std::string>> on;   // tile -> the records there (id, name, lead or part)
                for (size_t i = 0; i < full.records.size() && i < full.id_to_type.size(); i++) {
                    const uint16_t type = full.id_to_type[i].second;
                    const ObjtEntry *t = type >= 1 && type <= objt.size() ? &objt[type - 1] : nullptr;
                    ObjmInstance inst;
                    std::string e;
                    if (!t || !decode_objm_instance(full, full.records[i], t->objd_type, t->name.empty(), inst, e, nullptr, t->guid))
                        continue;
                    if (inst.level != level || inst.x < 0 || inst.y < 0)
                        continue;
                    on[std::getenv("TS_GRID_XY") ? (inst.x >> 4) + (inst.y >> 4) * a.width : (inst.y >> 4) + (inst.x >> 4) * a.width].push_back(std::to_string(full.id_to_type[i].first) + (t->objd_type == 2 ? "p" : ""));
                }
                int cells = 0, match = 0, held = 0;
                for (int y = 0; y < a.height; y++)
                    for (int x = 0; x < a.width; x++) {
                        const size_t at = size_t(x + y * a.width) * size_t(a.stride);
                        const int v = a.data[at] | (a.stride > 1 ? a.data[at + 1] << 8 : 0);
                        auto it = on.find(x + y * a.width);
                        if (v == 0 && it == on.end())
                            continue;
                        cells++;
                        bool found = false;
                        if (it != on.end())
                            for (const std::string &s : it->second)
                                found = found || s == std::to_string(v);
                        match += found ? 1 : 0;
                        if (it != on.end() && v != 0)
                            held++;
                        if (!found && cells - match <= 12) {
                            std::string all;
                            if (it != on.end())
                                for (const std::string &s : it->second)
                                    all += " " + s;
                            std::printf("grid %d (%d, %d): %d; records there:%s\n", int(gid), x, y, v, all.c_str());
                        }
                    }
                std::printf("grid %d: %d tiles with a value or a record, %d the value one of the records there (%d with both)\n", int(gid), cells, match, held);
            }
        }
        uint32_t pad = 0;
        std::memcpy(&pad, body, 4);
        std::vector<ObjmToken> trailer;
        decode_objm_trailer(full, trailer);
        const std::vector<uint8_t> chunk = write_objm(pad, full.version, full.id_to_type, all, trailer);
        const long d = first_difference(body, objm_c->size, chunk);
        std::printf("ObjM: %zu records: %d the same, %d differ, %d not decoded; the whole chunk %s (%u bytes, written %zu%s)\n",
                    full.records.size(), same, differ, undecoded, d < 0 ? "THE SAME" : "differs", unsigned(objm_c->size), chunk.size(),
                    d < 0 ? "" : (", first difference at " + std::to_string(d)).c_str());
        bad += differ + undecoded + (d < 0 ? 0 : 1);
    }
    // Arry: each grid decoded and encoded again.
    {
        int same = 0, total = 0;
        for (const IffChunk &c : iff.chunks) {
            if (std::strcmp(c.type, "Arry") != 0)
                continue;
            total++;
            LotArray a;
            const uint8_t *body = file.data() + c.offset;
            if (!parse_arry(body, c.size, a, err)) {
                std::printf("Arry %d (%s): not read: %s\n", int(c.id), c.label.c_str(), err.c_str());
                bad++;
                continue;
            }
            int32_t unknown = 0;
            std::memcpy(&unknown, body + 16, 4);
            const std::vector<uint8_t> again = encode_arry(a.width, a.height, a.stride, unknown, a.data);
            const long d = first_difference(body, c.size, again);
            if (d < 0) {
                same++;
            } else {
                bad++;
                std::printf("Arry %d (%s): %u bytes, written %zu, first difference at %ld\n", int(c.id), c.label.c_str(), unsigned(c.size),
                            again.size(), d);
            }
        }
        std::printf("Arry: %d of %d the same\n", same, total);
    }
    // String chunks (CTSS, uChr, FAMs, STR#): read and written again; a last odd byte (the PC's pad, sometimes leftover memory) allowed.
    {
        int same = 0, total = 0;
        for (const IffChunk &c : iff.chunks) {
            const std::string type = c.type;
            if (type != "CTSS" && type != "uChr" && type != "FAMs" && type != "STR#")
                continue;
            total++;
            StringTable t;
            const uint8_t *body = file.data() + c.offset;
            if (!parse_str(body, c.size, t, err)) {
                std::printf("%s %d: not read: %s\n", c.type, int(c.id), err.c_str());
                bad++;
                continue;
            }
            std::vector<uint8_t> again = write_str(t);
            const bool padded = again.size() + 1 == c.size;
            const long d = first_difference(body, padded ? c.size - 1 : c.size, again);
            if (d < 0 || size_t(d) == again.size()) {   // (after the strings: the PC game's leftover memory, up to some 40 bytes)
                same++;
            } else {
                bad++;
                std::printf("%s %d (%s): %u bytes, written %zu, first difference at %ld\n", c.type, int(c.id), c.label.c_str(), unsigned(c.size),
                            again.size(), d);
            }
        }
        std::printf("strings: %d of %d the same\n", same, total);
    }
    // The family's chunks: NBRS 1, FAMI, FINV 2, EXPi 0, each read field for field and written again.
    for (const IffChunk &c : iff.chunks) {
        const std::string type = c.type;
        const uint8_t *body = file.data() + c.offset;
        std::vector<uint8_t> again;
        bool read = true;
        if (type == "NBRS") {
            NbrsTable t;
            read = read_nbrs(body, c.size, t);
            again = write_nbrs(t);
        } else if (type == "FAMI") {
            FamiRecord f;
            read = read_fami(body, c.size, f);
            again = write_fami(f);
        } else if (type == "FINV") {
            FinvTable t;
            read = read_finv(body, c.size, t);
            again = write_finv(t);
        } else if (type == "EXPi") {
            ExpiRecord e;
            read = read_expi(body, c.size, e);
            again = write_expi(e);
        } else {
            continue;
        }
        const long d = first_difference(body, c.size, again);
        std::printf("%s %d: %s%s (%u bytes, written %zu%s)\n", c.type, int(c.id), read ? "" : "NOT READ WHOLE, ", d < 0 ? "the same" : "differs",
                    unsigned(c.size), again.size(), d < 0 ? "" : (", first difference at " + std::to_string(d)).c_str());
        bad += d < 0 && read ? 0 : 1;
    }
    // The whole file written again from its chunks (the resource map made anew), read back: the same chunks.
    {
        std::vector<IffOutChunk> out;
        for (const IffChunk &c : iff.chunks) {
            IffOutChunk o;
            o.type = c.type;
            o.id = c.id;
            o.flags = c.flags;
            o.label.assign(reinterpret_cast<const char *>(file.data() + c.offset - 64), 64);
            o.body.assign(file.data() + c.offset, file.data() + c.offset + c.size);
            out.push_back(std::move(o));
        }
        const std::vector<uint8_t> again = write_iff(out);
        IffFile back;
        int same = 0;
        if (!parse_iff(again.data(), again.size(), back, err)) {
            std::printf("the file written again can't be read: %s\n", err.c_str());
            bad++;
        } else {
            for (const IffChunk &c : iff.chunks) {
                if (std::strcmp(c.type, "rsmp") == 0)
                    continue;
                const IffChunk *b = back.find(c.type, c.id);
                if (b && b->size == c.size && b->flags == c.flags && std::memcmp(again.data() + b->offset, file.data() + c.offset, c.size) == 0)
                    same++;
                else
                    std::printf("chunk %s %d: not the same written again\n", c.type, int(c.id));
            }
            // The map: each entry's offset at that chunk's head.
            const IffChunk *map = back.find("rsmp", 0);
            int listed = 0, wrong = 0;
            if (map) {
                ByteReader r(again.data() + map->offset, map->size);
                r.skip(16);
                const uint32_t types = r.u32le();
                for (uint32_t t = 0; t < types && r.ok(); t++) {
                    char tc[5] = {};
                    for (int k = 3; k >= 0; k--)
                        tc[k] = char(r.u8());
                    const uint32_t n = r.u32le();
                    for (uint32_t e = 0; e < n && r.ok(); e++) {
                        const uint32_t at = r.u32le();
                        const uint16_t id = r.u16le();
                        r.u16le();
                        const std::string name = r.cstring();
                        if ((name.size() + 1) % 2)
                            r.u8();
                        const IffChunk *b = back.find(tc, id);
                        listed++;
                        if (!b || b->offset != at + 76)
                            wrong++;
                    }
                }
            }
            std::printf("whole file: %d of %zu chunks the same written again (%zu bytes, the PC's %zu); its map lists %d, %d wrong\n", same,
                        iff.chunks.size() - 1, again.size(), file.size(), listed, wrong);
            bad += wrong + int(iff.chunks.size() - 1) - same;
        }
    }
    return bad ? 1 : 0;
}
