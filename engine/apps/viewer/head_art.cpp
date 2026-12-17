#include "head_art.h"
#include "core/memory_kind.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "files/install.h"
#include "world/characters.h"

namespace ts {

HeadArt::HeadArt(const std::string &sprites_iff)
{
    std::string err;
    if (!read_file(sprites_iff, bytes_) || !parse_iff(bytes_.data(), bytes_.size(), iff_, err)) {
        iff_ = {};
        return;
    }
    for (const IffChunk &c : iff_.chunks)
        if (std::strcmp(c.type, "PALT") == 0)
            parse_palt(bytes_.data() + c.offset, c.size, palettes_[c.id], err);
}

HeadArt::Sprite *HeadArt::sprite(int id)
{
    Sprite &s = sprites_[id];
    if (!s.tried) {
        s.tried = true;
        std::string err;
        if (const IffChunk *c = iff_.find("SPR#", uint16_t(id)); !c || !parse_spr(bytes_.data() + c->offset, c->size, s.spr, err))
            s.spr = {};
    }
    return s.spr.frames.empty() ? nullptr : &s;
}

int HeadArt::steps(int id)
{
    const Sprite *s = sprite(id);
    return s ? std::max<int>(1, int(s->spr.frames.size()) / 3) : 0;
}

const Image *HeadArt::frame(int id, int zoom, int step)
{
    MemScope scope(MemKind::Interface);   // (counted with the interface's art on the Vita)
    Sprite *s = sprite(id);
    if (!s)
        return nullptr;
    const int i = zoom + 3 * (step % std::max(1, steps(id)));
    if (i < 0 || size_t(i) >= s->spr.frames.size())
        return nullptr;
    std::unique_ptr<Image> &img = s->images[i];
    if (!img) {
        img = std::make_unique<Image>();
        std::string err;
        auto pal = palettes_.find(s->spr.palette_id);
        if (!decode_spr_frame(s->spr.frames[size_t(i)], pal == palettes_.end() ? nullptr : &pal->second, *img, err))
            *img = {};
    }
    return img->width > 0 && img->height > 0 ? img.get() : nullptr;
}

int headline_sprite(int group, int index)
{
    static const int kFirst[11] = { 0, 100, 400, 200, 300, 500, 600, -1, 700, 800, 900 };
    if (group < 0 || group > 10 || kFirst[group] < 0)
        return -1;
    return kFirst[group] + index;
}

void draw_plumbob(DrawList &out, CharacterLibrary &library, float cx, float cy, float height, float spin, int mood, bool date, bool star)
{
    // Its colour by the mood: the game's green from a fair mood up, yellow at none, red at the worst.
    float base[3];
    {
        static const float kGreen[3] = { 39, 255, 39 }, kYellow[3] = { 240, 224, 40 }, kRed[3] = { 232, 40, 32 };
        const float t = std::clamp(float(mood), -100.0f, 100.0f);
        for (int i = 0; i < 3; i++)
            base[i] = t >= 0 ? kYellow[i] + (kGreen[i] - kYellow[i]) * std::min(1.0f, t / 50.0f)
                             : kYellow[i] + (kRed[i] - kYellow[i]) * (-t / 100.0f);
        if (date) {
            // The date's: a purple blue (the user's picture of the original's, 2026-11-20: periwinkle on its
            // lit side), "a deeper blue means a better mood" (the user's notes): from a pale, greyed blue at
            // the worst mood to a deep one at the best. The shades between are ours: not captured.
            static const float kPale[3] = { 168, 170, 205 }, kMid[3] = { 112, 124, 232 }, kDeep[3] = { 56, 64, 240 };
            for (int i = 0; i < 3; i++)
                base[i] = t >= 0 ? kMid[i] + (kDeep[i] - kMid[i]) * (t / 100.0f) : kMid[i] + (kPale[i] - kMid[i]) * (-t / 100.0f);
        }
        if (star) {
            // Gold, the object's own picture's (StarBob.iff SPR2 100 "starbob": mean (199-226, 192-221, 36-42),
            // highlights (255, 255, 40-96)), lit as the plumbob is. Its mesh names "white" (no such file), so the
            // 3D marker's colour is the exe's tint: not captured.
            // Captured 2026-11-29 (the original with a Sim set to fame level 10 by tools/og_remote,
            // a capture of the fame marker): its lit faces (255, 255, 12), the shaded ones about
            // (200, 197, 12); 19 x 26 pixels at the near zoom. Ours was the picture's paler gold, (255, 246, 58).
            // TS_STAR_GOLD_OLD=1: that.
            static const bool gold_old = std::getenv("TS_STAR_GOLD_OLD") != nullptr;
            static const float kGold[3] = { 255, 246, 58 }, kYellowStar[3] = { 255, 255, 12 };
            for (int i = 0; i < 3; i++)
                base[i] = gold_old ? kGold[i] : kYellowStar[i];
        }
    }
    static const Image white = [] {
        Image i;
        i.width = i.height = 4;
        i.rgba.assign(16, 0xffffffffu);
        return i;
    }();
    const CharMesh *standard = library.mesh("xskin-head-arrow-ROOT-ARROW");
    const CharMesh *m = standard;
    int force_up = -1;   // the mesh's upright, when its longest side isn't (the star is wider than it is tall)
    if (star) {
        // Its own mesh (ExpansionPack6.far, 142 points: 0.94 wide, 0.90 tall, 0.18 thick, z 0.42-1.32 over ROOT),
        // at its own height beside the plumbob's (z 0-2.10): 0.43 of it, its middle 0.18 lower (0.87 to 1.05).
        const CharMesh *own = library.mesh("xskin-head-star-ROOT-STAR");
        if (!own || own->positions.empty() || own->indices.size() < 3 || !standard || standard->positions.empty())
            return;
        float s_lo = 1e9f, s_hi = -1e9f, o_lo = 1e9f, o_hi = -1e9f;
        for (const Vec3 &p : standard->positions)
            s_lo = std::min(s_lo, p.z), s_hi = std::max(s_hi, p.z);
        for (const Vec3 &p : own->positions)
            o_lo = std::min(o_lo, p.z), o_hi = std::max(o_hi, p.z);
        const float per = height / std::max(1e-4f, s_hi - s_lo);
        cy += ((s_lo + s_hi) / 2 - (o_lo + o_hi) / 2) * per;   // (screen y grows downwards)
        height = (o_hi - o_lo) * per;
        m = own;
        force_up = 2;
    } else if (date) {
        // Its own mesh, at its own size beside the standard one's (smaller); without it, the standard at 0.7.
        const CharMesh *own = library.mesh("xskin-head-arrow-date-ROOT-ARROW-DATE");
        auto tall = [](const CharMesh *mesh) {
            float lo3[3] = { 1e9f, 1e9f, 1e9f }, hi3[3] = { -1e9f, -1e9f, -1e9f };
            for (const Vec3 &p : mesh->positions) {
                const float v[3] = { p.x, p.y, p.z };
                for (int i = 0; i < 3; i++) {
                    lo3[i] = std::min(lo3[i], v[i]);
                    hi3[i] = std::max(hi3[i], v[i]);
                }
            }
            return std::max(hi3[0] - lo3[0], std::max(hi3[1] - lo3[1], hi3[2] - lo3[2]));
        };
        if (own && !own->positions.empty() && own->indices.size() >= 3 && standard && !standard->positions.empty()) {
            height *= std::clamp(tall(own) / std::max(1e-4f, tall(standard)), 0.3f, 1.0f);
            m = own;
        } else {
            height *= 0.7f;
        }
    }
    if (!m || m->positions.empty() || m->indices.size() < 3)
        return;
    if (std::getenv("TS_PB_MESH")) {   // debug: the mesh's points
        static bool once = false;
        if (!once) {
            once = true;
            std::printf("plumbob mesh: %zu points, %zu triangles\n", m->positions.size(), m->indices.size() / 3);
            for (const Vec3 &p : m->positions)
                std::printf("  %.3f %.3f %.3f\n", p.x, p.y, p.z);
        }
    }
    // Its long axis is its upright (z in the game's file), the other two across.
    float lo[3] = { 1e9f, 1e9f, 1e9f }, hi[3] = { -1e9f, -1e9f, -1e9f };
    auto axis = [](const Vec3 &p, int i) { return i == 0 ? p.x : i == 1 ? p.y : p.z; };
    for (const Vec3 &p : m->positions)
        for (int i = 0; i < 3; i++) {
            lo[i] = std::min(lo[i], axis(p, i));
            hi[i] = std::max(hi[i], axis(p, i));
        }
    // The mesh as it is, eight-sided, as the original's (18 to 21 pixels across at 52 tall as it
    // turns, its dark faces counted: measured 2026-10-28 on 100 frames of the original's screen).
    const std::vector<Vec3> &points = m->positions;
    const size_t face_count = m->indices.size();
    auto corner = [&](size_t t) -> size_t { return size_t(m->indices[t]); };
    int up = 0;
    for (int i = 1; i < 3; i++)
        if (hi[i] - lo[i] > hi[up] - lo[up])
            up = i;
    if (force_up >= 0)
        up = force_up;
    const int a1 = (up + 1) % 3, a2 = (up + 2) % 3;
    const float k = height / std::max(1e-4f, hi[up] - lo[up]);
    const float mid = (lo[up] + hi[up]) / 2, c1 = (lo[a1] + hi[a1]) / 2, c2 = (lo[a2] + hi[a2]) / 2;
    // Turned about the upright, then seen from the game's camera, a little from above.
    const float cs = std::cos(spin), sn = std::sin(spin);
    const float tilt = 0.5f, ct = std::cos(tilt), st = std::sin(tilt);
    auto view = [&](const Vec3 &p, float &x, float &y, float &z) {
        const float px = axis(p, a1) - c1, pz = axis(p, a2) - c2;
        static const float across = std::getenv("TS_PB_ACROSS") ? float(std::atof(std::getenv("TS_PB_ACROSS"))) : 1.0f;   // debug
        const float rx = (px * cs - pz * sn) * across, rz = (px * sn + pz * cs) * across, ry = axis(p, up) - mid;
        x = rx;
        y = ry * ct - rz * st;   // up
        z = rz * ct + ry * st;   // towards the viewer
    };
    struct Tri {
        float x[3], y[3], depth;
        uint32_t tint;
    };
    std::vector<Tri> tris;
    static const float lx = std::getenv("TS_PB_LX") ? float(std::atof(std::getenv("TS_PB_LX"))) : -0.75f;   // the light: from the left, in front
    static const float ly = std::getenv("TS_PB_LY") ? float(std::atof(std::getenv("TS_PB_LY"))) : 0.3f;
    static const float lz = std::getenv("TS_PB_LZ") ? float(std::atof(std::getenv("TS_PB_LZ"))) : 0.6f;
    for (size_t t = 0; t + 2 < face_count; t += 3) {
        float x[3], y[3], z[3];
        bool bad = false;
        for (int i = 0; i < 3; i++) {
            const size_t v = corner(t + size_t(i));
            if (v >= points.size()) {
                bad = true;
                break;
            }
            view(points[v], x[i], y[i], z[i]);
        }
        if (bad)
            continue;
        // The face's own normal (the mesh's are per corner): which way it looks, and its light.
        float nx = (y[1] - y[0]) * (z[2] - z[0]) - (z[1] - z[0]) * (y[2] - y[0]);
        float ny = (z[1] - z[0]) * (x[2] - x[0]) - (x[1] - x[0]) * (z[2] - z[0]);
        float nz = (x[1] - x[0]) * (y[2] - y[0]) - (y[1] - y[0]) * (x[2] - x[0]);
        const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
        if (len < 1e-9f)
            continue;
        nx /= len, ny /= len, nz /= len;
        if (nz < 0)   // wound the other way: face it out
            nx = -nx, ny = -ny, nz = -nz;
        // As the original's, fitted to 100 frames of it turning (its screen, near zoom, 2026-10-28,
        // its dark faces counted): the faces' mean 167, left and right halves 220 and 112, upper and
        // lower 188 and 147, the darkest green 77 (ours 168, 230/109, 183/154, 81); red and blue
        // 18 + 0.08 of the green (39 at full, 24 at the darkest). TS_PB_LX/LY/LZ, TS_PB_AMB,
        // TS_PB_DIF: debug, the light.
        static const float ambient = std::getenv("TS_PB_AMB") ? float(std::atof(std::getenv("TS_PB_AMB"))) : 0.32f;   // debug
        static const float diffuse = std::getenv("TS_PB_DIF") ? float(std::atof(std::getenv("TS_PB_DIF"))) : 0.95f;   // debug
        const float light = std::min(1.0f, ambient + diffuse * std::max(0.0f, nx * lx + ny * ly + nz * lz));
        auto ch = [&](float c) { return uint32_t(std::clamp(c * light, 0.0f, 255.0f)); };
        const uint32_t green = ch(base[1]);
        // (By the mood the base isn't green: then the plain shading.)
        const bool is_green = base[1] > 200 && base[0] < 60 && base[2] < 60;
        const uint32_t rb = uint32_t(18.0f + 0.08f * float(green) + 0.5f);
        Tri tri;
        for (int i = 0; i < 3; i++) {
            tri.x[i] = cx + x[i] * k;
            tri.y[i] = cy - y[i] * k;
        }
        tri.depth = (z[0] + z[1] + z[2]) / 3;
        tri.tint = is_green ? 0xff000000u | rb << 16 | green << 8 | rb : 0xff000000u | ch(base[2]) << 16 | green << 8 | ch(base[0]);
        tris.push_back(tri);
    }
    std::sort(tris.begin(), tris.end(), [](const Tri &a, const Tri &b) { return a.depth < b.depth; });
    const float u[3] = { 1, 2, 2 }, v[3] = { 1, 1, 2 };
    for (const Tri &t : tris) {
        const uint32_t tint[3] = { t.tint, t.tint, t.tint };
        out.triangle(white, t.x, t.y, u, v, tint);
    }
}

} // namespace ts
