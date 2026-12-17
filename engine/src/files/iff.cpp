#include "files/iff.h"

#include <cstring>

#include "core/bytes.h"

namespace ts {

namespace {
constexpr size_t kHeaderSize = 64;       // 60-byte signature + rsmp offset
constexpr size_t kChunkHeaderSize = 76;  // type, size, id, flags, 64-byte label
} // namespace

const IffChunk *IffFile::find(const char *type, uint16_t id) const
{
    for (const IffChunk &c : chunks)
        if (c.id == id && std::memcmp(c.type, type, 4) == 0)
            return &c;
    return nullptr;
}

bool parse_iff(const uint8_t *data, size_t size, IffFile &out, std::string &error)
{
    ByteReader r(data, size);
    // 2.0 files (a couple of base-game lots) use the same chunk layout as 2.5.
    std::string magic = r.fixed_string(12);
    if (magic != "IFF FILE 2.5" && magic != "IFF FILE 2.0") {
        error = "not an IFF 2.0/2.5 file";
        return false;
    }
    out.chunks.clear();
    r.seek(kHeaderSize);
    while (r.remaining() >= kChunkHeaderSize) {
        size_t start = r.pos();
        IffChunk c;
        std::memcpy(c.type, r.ptr(), 4);
        r.skip(4);
        uint32_t total = r.u32be();
        c.id = r.u16be();
        c.flags = r.u16be();
        c.label = r.fixed_string(64);
        if (total < kChunkHeaderSize || total > size - start) {
            error = std::string("chunk ") + c.type + " #" + std::to_string(c.id) + " overruns the file";
            return false;
        }
        c.offset = uint32_t(start + kChunkHeaderSize);
        c.size = total - uint32_t(kChunkHeaderSize);
        out.chunks.push_back(std::move(c));
        r.seek(start + total);
    }
    // A few files carry padding after the last chunk; anything shorter than a
    // chunk header that isn't zero is suspicious but harmless.
    return true;
}

} // namespace ts
