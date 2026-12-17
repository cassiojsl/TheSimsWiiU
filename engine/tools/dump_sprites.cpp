// Writes every sprite frame in one IFF as a PNG, for checking the decoders by eye.
//
// usage: dump_sprites <file.iff | archive.far:entry.iff> <out dir> [chunk id]
#include <cstdio>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "core/png.h"
#include "files/chunks.h"
#include "files/far.h"
#include "files/iff.h"
#include "files/install.h"

namespace fs = std::filesystem;

int main(int argc, char **argv)
{
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <file.iff | archive.far:entry.iff> <out dir> [chunk id]\n", argv[0]);
        return 2;
    }
    std::string src = argv[1], entry;
    size_t colon = src.rfind(':');
    if (colon != std::string::npos && colon > 1) {   // keep "D:" drive letters
        entry = src.substr(colon + 1);
        src.resize(colon);
    }
    int only = argc > 3 ? std::atoi(argv[3]) : -1;

    std::vector<uint8_t> file;
    if (!ts::read_file(src, file)) {
        std::fprintf(stderr, "can't read %s\n", src.c_str());
        return 1;
    }
    const uint8_t *data = file.data();
    size_t size = file.size();
    std::string err;
    if (!entry.empty()) {
        ts::FarArchive far;
        const ts::FarEntry *e = nullptr;
        if (!ts::parse_far(data, size, far, err) || !(e = far.find(entry))) {
            std::fprintf(stderr, "no %s in %s %s\n", entry.c_str(), src.c_str(), err.c_str());
            return 1;
        }
        data += e->offset;
        size = e->size;
    }
    ts::IffFile iff;
    if (!ts::parse_iff(data, size, iff, err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }

    std::map<uint16_t, ts::Palette> palettes;
    for (const ts::IffChunk &c : iff.chunks)
        if (std::string(c.type) == "PALT")
            ts::parse_palt(data + c.offset, c.size, palettes[c.id], err);
    auto palette = [&](uint16_t id) -> const ts::Palette * {
        auto it = palettes.find(id);
        return it == palettes.end() ? nullptr : &it->second;
    };

    fs::create_directories(fs::u8path(argv[2]));
    int written = 0;
    auto save = [&](const ts::IffChunk &c, size_t i, const ts::Image &img) {
        if (img.width == 0 || img.height == 0)
            return;
        std::string name = std::string(argv[2]) + "/" + (c.type[3] == '2' ? "spr2_" : "spr_") +
                           std::to_string(c.id) + "_" + std::to_string(i) + ".png";
        if (ts::write_png(name, img.width, img.height, img.rgba))
            written++;
    };
    for (const ts::IffChunk &c : iff.chunks) {
        if (only >= 0 && c.id != only)
            continue;
        std::string type = c.type;
        ts::Image img;
        if (type == "SPR2") {
            ts::Spr2 s;
            if (!ts::parse_spr2(data + c.offset, c.size, s, err))
                continue;
            for (size_t i = 0; i < s.frames.size(); i++)
                if (ts::decode_spr2_frame(s.frames[i], palette(s.frames[i].palette_id), img, err))
                    save(c, i, img);
        } else if (type == "SPR#") {
            ts::Spr s;
            if (!ts::parse_spr(data + c.offset, c.size, s, err))
                continue;
            for (size_t i = 0; i < s.frames.size(); i++)
                if (ts::decode_spr_frame(s.frames[i], palette(s.palette_id), img, err))
                    save(c, i, img);
        }
    }
    std::printf("%d frames written to %s\n", written, argv[2]);
    return 0;
}
