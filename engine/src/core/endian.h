// Little-endian loads and stores that work on any host.
//
// The game's files, the saves, the content index and the Ad hoc packets are little-endian, the
// byte order of the PC and the Vita. A big-endian host (the Wii U's PowerPC) has to swap them, so
// code that reads or writes those bytes goes through these instead of a plain memcpy.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace ts {

inline uint16_t load_le16(const void *p)
{
    const uint8_t *b = static_cast<const uint8_t *>(p);
    return uint16_t(b[0] | b[1] << 8);
}

inline uint32_t load_le32(const void *p)
{
    const uint8_t *b = static_cast<const uint8_t *>(p);
    return uint32_t(b[0]) | uint32_t(b[1]) << 8 | uint32_t(b[2]) << 16 | uint32_t(b[3]) << 24;
}

inline uint64_t load_le64(const void *p)
{
    const uint8_t *b = static_cast<const uint8_t *>(p);
    return uint64_t(load_le32(b)) | uint64_t(load_le32(b + 4)) << 32;
}

inline float load_lef32(const void *p)
{
    const uint32_t bits = load_le32(p);
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

inline void store_le16(void *p, uint16_t v)
{
    uint8_t *b = static_cast<uint8_t *>(p);
    b[0] = uint8_t(v);
    b[1] = uint8_t(v >> 8);
}

inline void store_le32(void *p, uint32_t v)
{
    uint8_t *b = static_cast<uint8_t *>(p);
    b[0] = uint8_t(v);
    b[1] = uint8_t(v >> 8);
    b[2] = uint8_t(v >> 16);
    b[3] = uint8_t(v >> 24);
}

inline void store_le64(void *p, uint64_t v)
{
    uint8_t *b = static_cast<uint8_t *>(p);
    store_le32(b, uint32_t(v));
    store_le32(b + 4, uint32_t(v >> 32));
}

// Reads or writes n values of `size` bytes each (1, 2, 4 or 8) between little-endian bytes and
// native ones: a straight copy on a little-endian host, a swap of each value on a big-endian one.
inline void copy_le(void *dst, const void *src, size_t n, size_t size)
{
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    uint8_t *d = static_cast<uint8_t *>(dst);
    const uint8_t *s = static_cast<const uint8_t *>(src);
    for (size_t i = 0; i < n; i++, d += size, s += size)
        for (size_t k = 0; k < size; k++)
            d[k] = s[size - 1 - k];
#else
    std::memcpy(dst, src, n * size);
#endif
}

} // namespace ts
