#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#include "stb_image.h"

#include "core/jpeg.h"

#include <cstring>

namespace ts {

bool decode_jpeg(const uint8_t *data, size_t size, Image &out)
{
    int w = 0, h = 0, n = 0;
    stbi_uc *px = stbi_load_from_memory(data, int(size), &w, &h, &n, 4);
    if (!px)
        return false;
    out.width = w;
    out.height = h;
    out.rgba.resize(size_t(w) * size_t(h));
    std::memcpy(out.rgba.data(), px, out.rgba.size() * 4);   // R, G, B, A bytes: R lowest, as Image keeps them
    stbi_image_free(px);
    return true;
}

} // namespace ts
