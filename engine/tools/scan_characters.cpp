// Parses every character file in an install (.bcf/.cmx, .bmf/.skn, and the
// .cfp of every animation) and reports what fails, to check the readers.
//
// usage: scan_characters <game dir> [xevt]   (xevt: list each animation's event markers)
//        scan_characters <game dir> mesh <name part>   (each matching mesh's bones and bindings)
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

#include "core/strings.h"
#include "files/character.h"
#include "files/install.h"

namespace {

std::string ext_of(const std::string &name)
{
    const std::string n = ts::fold_path(name);
    const size_t dot = n.find_last_of('.');
    return dot == std::string::npos ? std::string() : n.substr(dot + 1);
}

std::string base_of(const std::string &name)
{
    const std::string n = ts::fold_path(name);
    const size_t cut = n.find_last_of("/:");
    return cut == std::string::npos ? n : n.substr(cut + 1);
}

} // namespace

int main(int argc, char **argv)
{
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <game dir> [xevt]\n", argv[0]);
        return 2;
    }
    const bool list_events = argc > 2 && std::string(argv[2]) == "xevt";
    const std::string mesh_part = argc > 3 && std::string(argv[2]) == "mesh" ? argv[3] : "";
    std::map<std::string, ts::FileRef> files;   // base name -> first file
    std::vector<std::pair<std::string, ts::FileRef>> all;
    ts::InstallVisitor v;
    v.iff = [](const ts::IffSource &) {};
    v.error = [](const std::string &, const std::string &) {};
    v.other = [&](const std::string &where, const ts::FileRef &ref) {
        files.emplace(base_of(where), ref);
        all.emplace_back(where, ref);
    };
    ts::walk_install(argv[1], v);

    struct Count {
        int ok = 0, failed = 0;
    };
    std::map<std::string, Count> counts;
    int skeletons = 0, suits = 0, anims = 0, cfp_ok = 0, cfp_missing = 0, cfp_failed = 0, shown = 0;
    std::vector<uint8_t> buf, cfp;
    std::string err;
    for (const auto &[where, ref] : all) {
        const std::string ext = ext_of(where);
        if (ext == "bmp")
            continue;
        if (!ts::read_ref(ref, buf)) {
            counts[ext].failed++;
            continue;
        }
        bool ok = false;
        if (ext == "bcf" || ext == "cmx") {
            ts::CharacterFile f;
            ok = ext == "bcf" ? ts::parse_bcf(buf.data(), buf.size(), f, err) : ts::parse_cmx(buf.data(), buf.size(), f, err);
            if (ok) {
                skeletons += int(f.skeletons.size());
                suits += int(f.suits.size());
                if (!mesh_part.empty())   // the suits too: each binding's bone and mesh
                    for (const ts::Suit &s : f.suits)
                        if (s.name.find(mesh_part) != std::string::npos)
                            for (const ts::SuitBinding &b : s.bindings)
                                std::printf("suit %s (type %u): bone %s mesh %s\n", s.name.c_str(), s.type, b.bone.c_str(),
                                            b.mesh.c_str());
                for (ts::CharAnimation &a : f.animations) {
                    anims++;
                    if (!mesh_part.empty() && a.name.find(mesh_part) != std::string::npos) {   // an animation's motions too
                        std::printf("animation %s (%s): %.0f ms\n", a.name.c_str(), where.c_str(), a.duration);
                        for (const ts::AnimMotion &m : a.motions)
                            std::printf("  %-10s %u frames%s%s\n", m.bone.c_str(), m.frames, m.has_translation ? " moves" : "",
                                        m.has_rotation ? " turns" : "");
                    }
                    if (list_events) {   // each animation's "xevt" markers in time order
                        std::string line;
                        for (const ts::AnimEvent &e : a.events)
                            if (const std::string *v = e.get("xevt"))
                                line += " " + *v + "@" + std::to_string(e.time_ms);
                        if (!line.empty())
                            std::printf("xevt %s:%s\n", a.name.c_str(), line.c_str());
                    }
                    auto it = files.find(ts::fold_path(a.xskill + ".cfp"));
                    if (it == files.end()) {
                        cfp_missing++;
                        continue;
                    }
                    std::string cerr;
                    if (ts::read_ref(it->second, cfp) && ts::decode_cfp(cfp.data(), cfp.size(), a, cerr))
                        cfp_ok++;
                    else
                        cfp_failed++;
                }
            }
        } else if (ext == "bmf" || ext == "skn") {
            ts::CharMesh m;
            ok = ext == "bmf" ? ts::parse_bmf(buf.data(), buf.size(), m, err) : ts::parse_skn(buf.data(), buf.size(), m, err);
            if (ok && !mesh_part.empty() && where.find(mesh_part) != std::string::npos) {
                std::printf("mesh %s (%s): %zu vertices, %zu blends\n", where.c_str(), m.name.c_str(), m.positions.size(),
                            m.blends.size());
                if (std::getenv("TS_VERTS"))   // every vertex too
                    for (const ts::Vec3 &p : m.positions)
                        std::printf("  v %.2f %.2f %.2f\n", p.x, p.y, p.z);
                for (const auto &b : m.bindings) {
                    ts::Vec3 lo{ 1e9f, 1e9f, 1e9f }, hi{ -1e9f, -1e9f, -1e9f };
                    for (int v = b.first_vertex; v < b.first_vertex + b.vertex_count && size_t(v) < m.positions.size(); v++) {
                        const ts::Vec3 &p = m.positions[size_t(v)];
                        lo = { std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z) };
                        hi = { std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z) };
                    }
                    std::printf("  bone %s: %d vertices, %d blends; box (%.3f %.3f %.3f) - (%.3f %.3f %.3f)\n",
                                size_t(b.bone) < m.bones.size() ? m.bones[size_t(b.bone)].c_str() : "?", b.vertex_count,
                                b.blend_count, lo.x, lo.y, lo.z, hi.x, hi.y, hi.z);
                }
            }
        } else {
            continue;   // .cfp files are read through their animations
        }
        (ok ? counts[ext].ok : counts[ext].failed)++;
        if (!ok && shown++ < 12)
            std::printf("  %s: %s\n", where.c_str(), err.c_str());
    }
    for (const auto &[ext, c] : counts)
        std::printf("%-4s %6d parsed, %d failed\n", ext.c_str(), c.ok, c.failed);
    std::printf("skeletons %d, suits %d, animations %d (keyframes: %d decoded, %d missing .cfp, %d failed)\n", skeletons,
                suits, anims, cfp_ok, cfp_missing, cfp_failed);
    return 0;
}
