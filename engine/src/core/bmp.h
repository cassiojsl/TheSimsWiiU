// Windows BMP reader (uncompressed 8-, 24- and 32-bit), for roof textures
// and the BMP_ chunks in IFF files.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "files/chunks.h"

namespace ts {

bool decode_bmp(const uint8_t *data, size_t size, Image &out, std::string &error);

} // namespace ts
