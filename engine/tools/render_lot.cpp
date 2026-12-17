// Renders a lot from a House##.iff to a PNG, using the install's art.
//
// usage: render_lot <game dir> <House##.iff> <out.png> [near|medium|far] [rotation 0-3] [up|cut|down]
//                   [level 1|2] [crop x y w h] [terrain] [depth]
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "core/png.h"
#include "files/content.h"
#include "render/lot_painter.h"
#include "world/lot.h"

int main(int argc, char **argv)
{
    if (argc < 4) {
        std::fprintf(stderr,
                     "usage: %s <game dir> <House##.iff> <out.png> [near|medium|far] [rotation 0-3] [up|cut|down] "
                     "[level 1|2] [crop x y w h]\n",
                     argv[0]);
        return 2;
    }
    ts::PaintOptions options;
    if (argc > 4 && std::strcmp(argv[4], "medium") == 0)
        options.zoom = ts::Zoom::Medium;
    else if (argc > 4 && std::strcmp(argv[4], "far") == 0)
        options.zoom = ts::Zoom::Far;
    options.rotation = argc > 5 ? std::atoi(argv[5]) : 0;
    if (argc > 6)
        options.walls = std::strcmp(argv[6], "down") == 0  ? ts::WallMode::Down
                        : std::strcmp(argv[6], "cut") == 0 ? ts::WallMode::Cutaway
                                                           : ts::WallMode::Up;
    int arg = 7;
    if (argc > arg + 1 && std::strcmp(argv[arg], "level") == 0) {
        options.view_level = std::atoi(argv[arg + 1]);
        arg += 2;
    }

    std::string err;
    std::vector<uint8_t> bytes;
    ts::Lot lot;
    if (!ts::read_file(argv[2], bytes) || !ts::load_lot(bytes.data(), bytes.size(), lot, err)) {
        std::fprintf(stderr, "can't load lot %s: %s\n", argv[2], err.c_str());
        return 1;
    }
    for (int i = 4; i < argc; i++) {
        if (std::strcmp(argv[i], "terrain") == 0)   // experimental: draw the terrain relief
            lot.terrain = true;
        if (std::strcmp(argv[i], "depth") == 0)   // experimental: per-pixel depth on top of painter's order
            options.depth_test = true;
    }
    std::printf("lot: size %d, %zu objects, %zu warnings\n", lot.size, lot.objects.size(), lot.warnings.size());
    if (std::getenv("TS_ALT")) {   // debug: the altitude corners, every other one
        const int V = ts::kLotArraySize + 1;
        for (int cy = 0; cy < V && !lot.altitude.empty(); cy += 2) {
            for (int cx = 0; cx < V; cx += 2)
                std::printf("%3d", int(lot.altitude[size_t(cx) + size_t(cy) * V]));
            std::printf("\n");
        }
    }
    for (size_t i = 0; i < lot.warnings.size() && i < 10; i++)
        std::printf("  warning: %s\n", lot.warnings[i].c_str());

    ts::Content content;
    if (!content.open(argv[1], err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    if (argc > 4 && std::strcmp(argv[4], "thumb") == 0) {   // the neighbourhood's picture: <out>.closed.png and .open.png
        ts::LotThumbnail t;
        if (!ts::make_lot_thumbnail(lot, content, t)) {
            std::fprintf(stderr, "no thumbnail\n");
            return 1;
        }
        const std::string base = argv[3];
        ts::write_png(base + ".closed.png", t.closed.width, t.closed.height, t.closed.rgba);
        ts::write_png(base + ".open.png", t.open.width, t.open.height, t.open.rgba);
        std::printf("thumbnail %dx%d (open %dx%d), anchor %d,%d, tiles %d,%d - %d,%d\n", t.closed.width, t.closed.height,
                    t.open.width, t.open.height, t.anchor_x, t.anchor_y, t.box[0], t.box[1], t.box[2], t.box[3]);
        return 0;
    }
    ts::PaintStats st;
    ts::Canvas canvas = ts::paint_lot(lot, content, options, st);
    if (argc > arg + 4 && std::strcmp(argv[arg], "crop") == 0) {   // crop to a pixel rectangle
        int cx = std::atoi(argv[arg + 1]), cy = std::atoi(argv[arg + 2]), cw = std::atoi(argv[arg + 3]),
            ch = std::atoi(argv[arg + 4]);
        ts::Canvas part(cw, ch, 0xff000000u);
        for (int y = 0; y < ch; y++)
            for (int x = 0; x < cw; x++)
                if (cx + x >= 0 && cx + x < canvas.width && cy + y >= 0 && cy + y < canvas.height)
                    part.rgba[size_t(y) * cw + x] = canvas.rgba[size_t(cy + y) * canvas.width + cx + x];
        canvas = std::move(part);
    }
    if (!ts::write_png(argv[3], canvas.width, canvas.height, canvas.rgba)) {
        std::fprintf(stderr, "can't write %s\n", argv[3]);
        return 1;
    }
    std::printf("%dx%d written. floors %d (%d missing art), walls %d (%d missing), objects drawn %d, off-lot %d, "
                "no art %d, hidden by the cutaway %d, Sims %d (%d drawn)\n",
                canvas.width, canvas.height, st.floors, st.floors_missing, st.walls, st.walls_missing,
                st.objects_drawn, st.objects_offlot, st.objects_no_art, st.objects_cut, st.people, st.people_drawn);
    for (size_t i = 0; i < st.notes.size() && i < 80; i++)
        std::printf("  %s\n", st.notes[i].c_str());
    return 0;
}
