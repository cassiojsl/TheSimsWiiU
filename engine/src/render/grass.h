// The lot's grass. The game has no art for it: it draws a fine green speckle
// whose colour drifts toward yellow-brown where the lot's grass array says
// it is worn. This makes a matching grey speckle texture to be tinted.
#pragma once

#include <cstdint>

#include "files/chunks.h"

namespace ts {

// A 64x64 grey speckle that tiles seamlessly, meant to be mapped 1:1 to
// screen pixels and multiplied by a grass colour.
const Image &grass_texture();

// The same at the medium and far zooms: the original has no blades there, only a fine speckle
// (each pixel on its own, about 10% either way). Its average brightness is grass_texture()'s,
// so grass_tint() serves both.
const Image &grass_speckle_texture();

// The ground's colours, by lot. The original keeps a light and a dark colour for lush ground
// and another pair for worn, dithers each pair into a speckle, and ramps from worn to lush by
// the tile's grass value (Arry 6: a signed byte, 127 full grass, -128 fully worn). Its lot
// loader picks the pairs by house number: snow on the mountain lots is a
// white "grass", sand on the beach lots a tan "worn" (their tiles are all -128), Magic Town's
// ground dark; so a lot's style is just its palette. 0xRRGGBB as in the game's code.
struct GroundStyle {
    uint32_t lush_light, lush_dark, worn_light, worn_dark;
    bool blades;   // the near zoom's blades and fringe (none on snow)
    bool green;    // the lush pair is a lawn (the plain lots, the beaches' grass): grass_tint's lawn calibration
    // The worn ground has blades too, few and faint (grass_blades_texture). Not the beaches' sand: the original's
    // is a plain speckle (captured on arriving at a beach lot, 2026-11-27), where its dirt has them.
    bool worn_blades = true;
};
const GroundStyle &ground_style(int house);

// The near zoom's ground where no blades grow (snow, sand, a bare patch): the original's is the
// light colour with about a fifth of the pixels a little darker (measured on a Vacation Island
// snow lot, 2026-10-31: 80% at the light colour, the rest up to 12% below it, a spread of 4%),
// not the medium and far zooms' coarse speckle (a spread of 14%: on white, television static).
const Image &ground_near_speckle_texture();
uint32_t ground_near_tint(float grass_value, const GroundStyle &style);

// Any of the three (the ground, to tell it from things standing on it).
bool is_grass_texture(const Image *image);

// The near zoom's blades as the original thins and fades them. Its ground draws a tile's blades from a pool,
// as many as the tile's grass value says (fGrassLowDensityValue -73 and below the fewest, 500 a
// tile at the high quality; fGrassHighDensityValue 85 and over the most, 1200; a straight line between), and in
// the ground's own darker colour, so on worn ground they are few and faint, not gone (the original's dirt
// track on lot 91 at the near zoom, captured 2026-11-28). Ours had a tile either
// all blades or none, switched at -73, each with its own calibration: a straight edge along the tiles and a
// lighter band beside it (the user, 2026-11-28).
// `density` 0 .. kGrassDensities - 1: the fewest to all (the top one with strength 0 is grass_texture());
// `strength` 0 .. kGrassStrengths - 1: the lawn's dark blades to the faintest. The same blades in each: a
// denser tile has its neighbour's and more, so no seam shows between tiles.
// The medium and far zooms' speckle by the ground's two colours: the original dithers its light and dark
// colour, so its grain goes by how far apart they are. Measured on the original at the medium zoom, the
// spread of a pixel over the mean: Magic Town's grass 16% (its dark 0.23 of its light), a lawn 10-12% (0.37),
// the beaches' sand 2.8% (0.85): each 0.2 x (1 - dark / light). Ours gave every ground but the lawn one mild
// speckle (3.6%): Magic Town's grass smooth where the original's is grainy (2026-11-28, lot 91).
// `level` 0 .. kGroundGrains - 1, the faintest to the strongest; -1 from ground_grain_level: the mild speckle as
// it was (ground_speckle_texture: sand and snow, whose colours are close, keep it).
constexpr int kGroundGrains = 4;
const Image &ground_grain_texture(int level);
int ground_grain_level(float grass_value, const GroundStyle &style);

constexpr int kGrassDensities = 8, kGrassStrengths = 4;
const Image &grass_blades_texture(int density, int strength);
int grass_density_level(float grass_value);
int grass_strength_level(float grass_value, const GroundStyle &style);


// The medium and far zooms' speckle for the grounds that aren't a lawn (snow, sand, Magic
// Town's): finer, as the original's light and dark pairs there differ less (its snow's spread
// is 5% where the lawn's is 10%, measured 2026-10-31).
const Image &ground_speckle_texture();

// The colour to multiply `texture` (one of the ground textures) by for a grass value (signed,
// -128..127) in a style. A lawn: calibrated against the Legacy's own lawn; anything else: the
// light colour less a fifth of the way to the dark one, which is where the original's snow
// measures at every zoom. 0xAABBGGRR.
uint32_t grass_tint(float grass_value, const GroundStyle &style, const Image &texture);

// The grass's edge where it meets a floor in front of it (the original's, at the near zoom):
// blade tips, 64 x 6, clear above them, to be drawn just over the floor's edge, tinted the same.
const Image &grass_fringe_texture();

} // namespace ts
