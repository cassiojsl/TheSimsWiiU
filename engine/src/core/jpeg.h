// JPEG pictures (the EA logo's frames, Music/eag_*.pak), with stb_image (public domain,
// third_party/stb).
#pragma once

#include <cstddef>
#include <cstdint>

#include "render/draw_list.h"

namespace ts {

// Decodes into `out` (RGBA). Reuses its pixels when the size is the same.
bool decode_jpeg(const uint8_t *data, size_t size, Image &out);

} // namespace ts
