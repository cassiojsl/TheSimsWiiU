// Minimal PNG writer (RGBA8, stored deflate blocks) for debug tools.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ts {

bool write_png(const std::string &path, int width, int height, const std::vector<uint32_t> &rgba);

} // namespace ts
