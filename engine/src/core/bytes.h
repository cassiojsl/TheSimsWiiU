// Bounds-checked readers over in-memory buffers. Game files mix byte orders:
// IFF chunk headers are big-endian, most chunk bodies little-endian.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

namespace ts {

class ByteReader {
public:
    ByteReader(const uint8_t *data, size_t size) : data_(data), size_(size) {}

    size_t pos() const { return pos_; }
    size_t size() const { return size_; }
    size_t remaining() const { return pos_ <= size_ ? size_ - pos_ : 0; }
    bool ok() const { return !overrun_; }
    void seek(size_t p) { pos_ = p; if (p > size_) overrun_ = true; }
    void skip(size_t n) { seek(pos_ + n); }
    const uint8_t *ptr() const { return data_ + pos_; }

    uint8_t u8() { return take(1) ? data_[pos_ - 1] : 0; }
    uint16_t u16le() { return take(2) ? uint16_t(at(0) | at(1) << 8) : 0; }
    uint32_t u32le() { return take(4) ? uint32_t(at(0) | at(1) << 8 | at(2) << 16 | uint32_t(at(3)) << 24) : 0; }
    uint16_t u16be() { return take(2) ? uint16_t(at(0) << 8 | at(1)) : 0; }
    uint32_t u32be() { return take(4) ? uint32_t(uint32_t(at(0)) << 24 | at(1) << 16 | at(2) << 8 | at(3)) : 0; }
    int16_t s16le() { return int16_t(u16le()); }
    int32_t s32le() { return int32_t(u32le()); }
    float f32le()
    {
        uint32_t bits = u32le();
        float f;
        std::memcpy(&f, &bits, 4);
        return f;
    }

    // Byte order picked at run time, for formats that come in both.
    uint16_t u16(bool big) { return big ? u16be() : u16le(); }
    uint32_t u32(bool big) { return big ? u32be() : u32le(); }

    // NUL-terminated; a missing terminator is an overrun.
    std::string cstring()
    {
        const uint8_t *end = static_cast<const uint8_t *>(std::memchr(ptr(), 0, remaining()));
        if (overrun_ || !end) {
            overrun_ = true;
            return {};
        }
        std::string s(reinterpret_cast<const char *>(ptr()), size_t(end - ptr()));
        pos_ += s.size() + 1;
        return s;
    }

    // Length-prefixed by one byte.
    std::string pascal_string() { return fixed_bytes(u8()); }

    // Length-prefixed by a 7-bit varint (.NET BinaryWriter style).
    std::string varint_string()
    {
        uint32_t len = 0;
        for (int shift = 0; shift < 35; shift += 7) {
            uint8_t b = u8();
            len |= uint32_t(b & 0x7f) << shift;
            if (!(b & 0x80))
                break;
        }
        return fixed_bytes(len);
    }

    // Exactly n bytes, NULs included.
    std::string fixed_bytes(size_t n)
    {
        if (!take(n))
            return {};
        return std::string(reinterpret_cast<const char *>(data_ + pos_ - n), n);
    }

    // Fixed-size field, trimmed at the first NUL.
    std::string fixed_string(size_t n)
    {
        if (!take(n))
            return {};
        const char *s = reinterpret_cast<const char *>(data_ + pos_ - n);
        return std::string(s, strnlen(s, n));
    }

private:
    // After take(n) succeeds the n bytes end at pos_; at(i) indexes them.
    uint32_t at(size_t i) const { return data_[pos_ - last_ + i]; }
    bool take(size_t n)
    {
        if (overrun_ || n > remaining()) {
            overrun_ = true;
            return false;
        }
        pos_ += n;
        last_ = n;
        return true;
    }

    const uint8_t *data_;
    size_t size_;
    size_t pos_ = 0;
    size_t last_ = 0;
    bool overrun_ = false;
};

} // namespace ts
