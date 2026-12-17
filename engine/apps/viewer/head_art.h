// What shows over the Sims' heads: the game's headlines (thought balloons, the skill
// meter, "Can't Route", ...: the pictures of GameData/Sprites.iff) and the green
// plumbob over the selected Sim (the "head-arrow" mesh).
#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "files/chunks.h"
#include "files/iff.h"
#include "render/draw_list.h"

namespace ts {

class CharacterLibrary;

class HeadArt {
public:
    // GameData/Sprites.iff of the install; nothing shows if it can't be read.
    explicit HeadArt(const std::string &sprites_iff);

    // A headline's picture: frame `zoom` (0 near, 1 medium, 2 far) of animation step
    // `step` of SPR# `id` (three frames a step); null where there's none (far, mostly).
    const Image *frame(int id, int zoom, int step);
    // How many animation steps SPR# `id` has.
    int steps(int id);

private:
    struct Sprite {
        bool tried = false;
        Spr spr;
        std::map<int, std::unique_ptr<Image>> images;   // by frame, decoded on first use
    };
    Sprite *sprite(int id);

    std::vector<uint8_t> bytes_;
    IffFile iff_;
    std::map<uint16_t, Palette> palettes_;
    std::map<int, Sprite> sprites_;
};

// The SPR# id of a headline's picture: its group's first (FreeSO UIHeadlineRenderer
// GroupOffsets: 1 balloons 100, 2 conversation 400, 3 motives 200, 4 relationship 300,
// 5 headlines 500, 6 debug 600, 8 route failures 700, 9 progress 800, 10 magic 900)
// plus its index; -1 for none (group 7, an object's own picture, and unknown groups).
int headline_sprite(int group, int index);

// The plumbob, `height` pixels tall and centred on (cx, cy), turned `spin` radians about
// its upright axis: lit triangles, back to front, onto `out`; green for a good `mood`
// (-100 to 100), through yellow, to red for a bad one.
// `date`: Hot Date's second plumbob, over the Sim on a date or an outing with the selected one (the exe's
// "PlumbBob - Date", mesh head-arrow-date): smaller, blue, a deeper blue the better the date's mood.
// `star`: Superstar's five-star marker in the same place, over a Sim of fame level 10 or more who isn't the
// selected one (the exe's "[PlumbBob - Star]", mesh head-star): a flat gold star, 0.43 of the plumbob's height.
void draw_plumbob(DrawList &out, CharacterLibrary &library, float cx, float cy, float height, float spin,
                  int mood = 100, bool date = false, bool star = false);

} // namespace ts
