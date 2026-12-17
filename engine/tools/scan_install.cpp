// Parses every FAR archive and IFF file in a Sims 1 install (including IFFs
// stored inside archives), decodes every chunk type the engine understands,
// including every sprite frame, and reports counts and anything malformed.
//
// usage: scan_install <game dir>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "files/chunks.h"
#include "files/iff.h"
#include "files/install.h"
#include "files/lot_chunks.h"

namespace {

struct TypeStats {
    int ok = 0, errors = 0;
};

struct Stats {
    int iff_files = 0, errors = 0;
    int frames = 0, frames_failed = 0, frames_no_palette = 0, frames_masks = 0;
    std::map<std::string, int> chunk_types;
    std::map<std::string, TypeStats> decoded;
};

void report(Stats &st, const std::string &what, const std::string &where, const std::string &err)
{
    TypeStats &ts = st.decoded[what];
    if (ts.errors++ < 5)
        std::printf("ERROR %s %s: %s\n", what.c_str(), where.c_str(), err.c_str());
    st.errors++;
}

template <typename Image, typename Frames, typename Decode>
void decode_frames(Stats &st, const std::string &where, const Frames &frames,
                   const std::map<uint16_t, ts::Palette> &palettes, uint16_t (*palette_of)(const Frames &, size_t),
                   Decode decode)
{
    Image img;
    std::string err;
    for (size_t i = 0; i < frames.size(); i++) {
        st.frames++;
        auto it = palettes.find(palette_of(frames, i));
        const ts::Palette *pal = it == palettes.end() ? nullptr : &it->second;
        if (!pal && palette_of(frames, i) == 0xffff)
            st.frames_masks++;   // wall-cut shapes: palette 0xFFFF, only the outline matters
        else if (!pal && st.frames_no_palette++ < 8)
            std::printf("NOTE no palette %d for %s #%zu\n", palette_of(frames, i), where.c_str(), i);
        if (!decode(frames[i], pal, img, err)) {
            if (st.frames_failed++ < 5)
                std::printf("ERROR frame %s #%zu: %s\n", where.c_str(), i, err.c_str());
            st.errors++;
        }
    }
}

void scan_iff(const uint8_t *data, size_t size, const std::string &where, Stats &st)
{
    st.iff_files++;
    ts::IffFile iff;
    std::string err;
    if (!ts::parse_iff(data, size, iff, err)) {
        report(st, "IFF", where, err);
        return;
    }

    // Palettes first: sprites refer to them by chunk id within the same file.
    std::map<uint16_t, ts::Palette> palettes;
    for (const ts::IffChunk &c : iff.chunks) {
        st.chunk_types[c.type]++;
        if (std::string(c.type) != "PALT")
            continue;
        ts::Palette p;
        if (ts::parse_palt(data + c.offset, c.size, p, err))
            palettes[c.id] = std::move(p);
    }

    for (const ts::IffChunk &c : iff.chunks) {
        const uint8_t *body = data + c.offset;
        const std::string type = c.type;
        const std::string at = where + " " + type + "#" + std::to_string(c.id);
        bool ok = true, known = true;

        if (type == "STR#" || type == "CTSS" || type == "TTAs") {
            ts::StringTable t;
            ok = ts::parse_str(body, c.size, t, err);
        } else if (type == "PALT") {
            ts::Palette p;
            ok = ts::parse_palt(body, c.size, p, err);
        } else if (type == "SPR2") {
            ts::Spr2 s;
            ok = ts::parse_spr2(body, c.size, s, err);
            if (ok)
                decode_frames<ts::Image>(st, at, s.frames, palettes,
                    +[](const std::vector<ts::Spr2Frame> &f, size_t i) { return f[i].palette_id; },
                    ts::decode_spr2_frame);
        } else if (type == "SPR#") {
            ts::Spr s;
            ok = ts::parse_spr(body, c.size, s, err);
            if (ok) {
                // SPR# frames share the palette named in the chunk header.
                static uint16_t shared;
                shared = s.palette_id;
                decode_frames<ts::Image>(st, at, s.frames, palettes,
                    +[](const std::vector<ts::SprFrame> &, size_t) { return shared; },
                    ts::decode_spr_frame);
            }
        } else if (type == "DGRP") {
            ts::DrawGroup g;
            ok = ts::parse_dgrp(body, c.size, g, err);
        } else if (type == "BHAV") {
            ts::Bhav b;
            ok = ts::parse_bhav(body, c.size, b, err);
        } else if (type == "BCON") {
            ts::Bcon b;
            ok = ts::parse_bcon(body, c.size, b, err);
        } else if (type == "GLOB") {
            std::string name;
            ok = ts::parse_glob(body, c.size, name, err);
        } else if (type == "OBJf") {
            std::vector<ts::ObjFunction> f;
            ok = ts::parse_objf(body, c.size, f, err);
        } else if (type == "OBJD") {
            ts::Objd o;
            ok = ts::parse_objd(body, c.size, o, err);
        } else if (type == "TTAB") {
            ts::Ttab t;
            ok = ts::parse_ttab(body, c.size, t, err);
        } else if (type == "Arry") {
            ts::LotArray a;
            ok = ts::parse_arry(body, c.size, a, err);
        } else if (type == "WALm" || type == "FLRm") {
            std::vector<ts::StyleEntry> m;
            ok = ts::parse_style_map(body, c.size, c.id, m, err);
        } else if (type == "objt") {
            std::vector<ts::ObjtEntry> o;
            ok = ts::parse_objt(body, c.size, o, err);
        } else if (type == "ObjM") {
            ts::Objm o;
            ok = ts::parse_objm(body, c.size, o, err);
        } else if (type == "HOUS") {
            ts::Hous h;
            ok = ts::parse_hous(body, c.size, h, err);
        } else if (type == "SIMI") {
            ts::Simi si;
            ok = ts::parse_simi(body, c.size, si, err);
        } else if (type == "SLOT") {
            std::vector<ts::SlotItem> sl;
            ok = ts::parse_slot(body, c.size, sl, err);
        } else {
            known = false;
        }
        if (!known)
            continue;
        if (ok)
            st.decoded[type].ok++;
        else
            report(st, type, at, err);
    }
}

} // namespace

int main(int argc, char **argv)
{
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <game dir>\n", argv[0]);
        return 2;
    }
    Stats st;
    ts::InstallVisitor v;
    v.iff = [&](const ts::IffSource &s) { scan_iff(s.data, s.size, s.where, st); };
    v.error = [&](const std::string &where, const std::string &err) { report(st, "FAR", where, err); };
    int archives = ts::walk_install(argv[1], v);

    std::printf("FAR archives: %d\n", archives);
    std::printf("IFF files:    %d\n", st.iff_files);
    std::printf("Chunk types:\n");
    for (const auto &kv : st.chunk_types) {
        auto d = st.decoded.find(kv.first);
        if (d == st.decoded.end())
            std::printf("  %-4s %6d\n", kv.first.c_str(), kv.second);
        else
            std::printf("  %-4s %6d  decoded %d, failed %d\n", kv.first.c_str(), kv.second, d->second.ok,
                        d->second.errors);
    }
    std::printf("Sprite frames: %d decoded, %d failed, %d wall-cut masks, %d with a missing palette\n",
                st.frames - st.frames_failed, st.frames_failed, st.frames_masks, st.frames_no_palette);
    std::printf("Errors: %d\n", st.errors);
    return st.errors ? 1 : 0;
}
