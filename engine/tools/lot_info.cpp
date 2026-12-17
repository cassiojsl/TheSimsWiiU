// Prints what a lot file holds: size, styles, object types, the arrays as
// text maps, and the raw object map values (for working out its layout).
//
// usage: lot_info <House##.iff> [objm | find <name> | record <id>]
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "files/iff.h"
#include "files/install.h"
#include "files/lot_chunks.h"
#include "world/lot.h"

namespace {

void print_map(const char *title, const ts::LotArray &a, int size, int byte_index)
{
    std::printf("\n%s (%dx%d, %d bytes/cell), showing %dx%d, byte %d:\n", title, a.width, a.height, a.stride,
                size, size, byte_index);
    for (int y = 0; y < size && y < a.height; y++) {
        for (int x = 0; x < size && x < a.width; x++) {
            uint8_t v = a.cell(x, y)[byte_index];
            std::putchar(v == 0 ? '.' : "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"[v % 62]);
        }
        std::putchar('\n');
    }
}

} // namespace

int main(int argc, char **argv)
{
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <House##.iff> [objm]\n", argv[0]);
        return 2;
    }
    std::vector<uint8_t> file;
    std::string err;
    ts::IffFile iff;
    if (!ts::read_file(argv[1], file) || !ts::parse_iff(file.data(), file.size(), iff, err)) {
        std::fprintf(stderr, "can't load %s %s\n", argv[1], err.c_str());
        return 1;
    }
    const uint8_t *data = file.data();
    auto body = [&](const char *type, uint16_t id) -> const ts::IffChunk * { return iff.find(type, id); };

    int size = 64;
    if (const ts::IffChunk *c = body("SIMI", 1)) {
        ts::Simi s;
        if (ts::parse_simi(data + c->offset, c->size, s, err)) {
            size = s.globals[23];
            std::printf("SIMI v%u: lot size %d, lot type %d, values lot $%d objects $%d architecture $%d\n",
                        s.version, s.globals[23], s.globals[35], s.lot_value, s.objects_value,
                        s.architecture_value);
            std::printf("  time %02d:%02d, day %d month %d year %d\n", s.globals[0], s.globals[5], s.globals[1],
                        s.globals[7], s.globals[8]);
        }
    }
    for (uint16_t id : { uint16_t(0), uint16_t(1) }) {
        ts::Hous h;
        if (const ts::IffChunk *c = body("HOUS", id); c && ts::parse_hous(data + c->offset, c->size, h, err))
            std::printf("HOUS #%u v%u: camera %d, roof '%s'\n", id, h.version, h.camera_dir, h.roof_name.c_str());
    }
    for (const char *type : { "FLRm", "WALm" })
        for (const ts::IffChunk &c : iff.chunks) {
            if (std::strcmp(c.type, type) != 0)
                continue;
            std::vector<ts::StyleEntry> m;
            ts::parse_style_map(data + c.offset, c.size, c.id, m, err);
            std::printf("%s #%u: %zu entries\n", type, c.id, m.size());
            for (const ts::StyleEntry &e : m)
                std::printf("  %3u = %s\n", e.id, e.name.c_str());
        }

    std::vector<ts::ObjtEntry> objt;
    if (const ts::IffChunk *c = body("objt", 0))
        ts::parse_objt(data + c->offset, c->size, objt, err);
    std::printf("objt: %zu types\n", objt.size());
    for (size_t i = 0; i < objt.size(); i++)
        if (objt[i].guid)
            std::printf("  %3zu  %08X  type %u  %s\n", i + 1, objt[i].guid, objt[i].objd_type, objt[i].name.c_str());

    std::map<uint16_t, ts::LotArray> arrays;
    for (const ts::IffChunk &c : iff.chunks)
        if (std::strcmp(c.type, "Arry") == 0) {
            ts::LotArray a;
            if (ts::parse_arry(data + c.offset, c.size, a, err))
                arrays[c.id] = std::move(a);
            std::printf("Arry #%-3u %-14s %dx%d x%d\n", c.id, c.label.c_str(), a.width, a.height, a.stride);
        }
    if (arrays.count(1))
        print_map("floors", arrays[1], size, 0);
    if (arrays.count(2))
        print_map("walls (segments)", arrays[2], size, 0);
    if (arrays.count(3))
        print_map("objects (low byte of id)", arrays[3], size, 0);
    if (arrays.count(9))
        print_map("pool (1-15 corners in water, 16 the dry ring)", arrays[9], size, 0);
    if (arrays.count(10))
        print_map("water", arrays[10], size, 0);
    if (arrays.count(11))
        print_map("floors (the 2-byte array, low byte)", arrays[11], size, 0);
    if (arrays.count(6))
        print_map("grass", arrays[6], size, 0);

    if (argc > 2 && std::strcmp(argv[2], "objm") == 0) {   // how much of the saved state could be read
        ts::Lot lot;
        if (ts::load_lot(file.data(), file.size(), lot, err)) {
            size_t restored = 0;
            for (const ts::LotObject &o : lot.objects)
                restored += o.restored;
            std::printf("objm: %zu of %zu objects restored\n", restored, lot.objects.size());
            for (const std::string &w : lot.warnings)
                if (w.find("ObjM") != std::string::npos)
                    std::printf("objm: %s\n", w.c_str());
        }
    }
    if (argc > 3 && std::strcmp(argv[2], "find") == 0) {   // where objects whose name has the text are
        ts::Lot lot;
        if (ts::load_lot(file.data(), file.size(), lot, err))
            for (const ts::LotObject &o : lot.objects)
                if (o.type_name.find(argv[3]) != std::string::npos)
                    std::printf("find: %u %s at tile %d,%d level %d\n", o.id, o.type_name.c_str(), o.x, o.y, o.level);
    }
    if (argc > 3 && std::strcmp(argv[2], "record") == 0) {   // one object's saved values around its data
        ts::Lot lot;
        if (ts::load_lot(file.data(), file.size(), lot, err))
            for (const ts::LotObject &o : lot.objects)
                if (o.id == std::atoi(argv[3])) {
                    std::printf("\nobject %u %s, %zu values before its data:\n", o.id, o.type_name.c_str(), o.before.size());
                    for (size_t i = 0; i < o.before.size(); i++)
                        std::printf("%6d%s", o.before[i], i % 16 == 15 ? "\n" : "");
                    std::printf("\ndata:\n");
                    for (int i = 0; i < ts::ObjDataCount; i++)
                        std::printf("%6d%s", o.data[i], i % 16 == 15 ? "\n" : "");
                    std::printf("\n%zu after:\n", o.after.size());
                    for (size_t i = 0; i < o.after.size(); i++)
                        std::printf("%6d%s", o.after[i], i % 16 == 15 ? "\n" : "");
                    std::printf("\n");
                    std::printf("decoded: %s, sprites %llx, attributes:", o.restored ? "yes" : "no",
                                (unsigned long long)o.dynamic_sprites);
                    for (int16_t a : o.attributes)
                        std::printf(" %d", a);
                    std::printf("\n");
                    if (o.person) {
                        std::printf("needs:");
                        for (float m : o.motives)
                            std::printf(" %.1f", m);
                        std::printf("\nperson data (%zu):", o.person_data.size());
                        for (size_t i = 0; i < o.person_data.size() && i < 96; i++)
                            std::printf("%s%d", i % 16 ? " " : "\n  ", o.person_data[i]);
                        std::printf("\n");
                    }
                }
    }
    if (argc > 2 && std::strcmp(argv[2], "objm") == 0)
        if (const ts::IffChunk *c = body("ObjM", 1)) {
            ts::Objm m;
            ts::parse_objm(data + c->offset, c->size, m, err);
            std::printf("\nObjM v%u: id table %zu entries:", m.version, m.id_table.size());
            for (uint16_t v : m.id_table)
                std::printf(" %u", v);
            std::printf("\nvalues (%zu):\n", m.values.size());
            for (size_t i = 0; i < m.values.size(); i++)
                std::printf("%6d%s", m.values[i], i % 16 == 15 ? "\n" : "");
            std::printf("\n");
        }
    return 0;
}
