#include "files/far.h"
#include "files/install.h"

#include <filesystem>
#include <fstream>

#include "core/bytes.h"
#include "core/strings.h"

namespace ts {

const FarEntry *FarArchive::find(const std::string &name) const
{
    for (const FarEntry &e : entries)
        if (iequals_path(e.name, name))
            return &e;
    return nullptr;
}

// Version 1a stores name lengths as 32-bit values, 1b as 16-bit. Both start
// the same way, so try 1a and fall back to 1b if the manifest doesn't fit.
// `data` holds the manifest only; `size` is the whole archive's.
static bool parse_manifest(const uint8_t *data, size_t data_size, uint64_t size, bool wide_len, FarArchive &out)
{
    ByteReader r(data, data_size);
    uint32_t count = r.u32le();
    if (!r.ok() || count > data_size / 12)
        return false;
    out.entries.clear();
    out.entries.reserve(count);
    for (uint32_t i = 0; i < count; i++) {
        FarEntry e;
        uint32_t unpacked = r.u32le();
        e.size = r.u32le();
        e.offset = r.u32le();
        uint32_t len = wide_len ? r.u32le() : r.u16le();
        if (!r.ok() || len > r.remaining() || len == 0 || len > 1024)
            return false;
        e.name.assign(reinterpret_cast<const char *>(r.ptr()), len);
        r.skip(len);
        (void)unpacked;   // equal to size: v1 archives are never compressed
        if (uint64_t(e.offset) + e.size > size)
            return false;
        out.entries.push_back(std::move(e));
    }
    return r.ok();
}

bool parse_far(const uint8_t *data, size_t size, FarArchive &out, std::string &error)
{
    ByteReader r(data, size);
    if (r.fixed_string(8) != "FAR!byAZ") {
        error = "not a FAR archive";
        return false;
    }
    uint32_t version = r.u32le();
    uint32_t manifest = r.u32le();
    if (!r.ok() || version != 1) {
        error = "unsupported FAR version " + std::to_string(version);
        return false;
    }
    if (manifest >= size) {
        error = "manifest offset out of range";
        return false;
    }
    const uint8_t *m = data + manifest;
    const size_t m_size = size - manifest;
    if (parse_manifest(m, m_size, size, true, out) || parse_manifest(m, m_size, size, false, out))
        return true;
    error = "corrupt manifest";
    return false;
}

bool read_far_manifest(const std::string &path, FarArchive &out, std::string &error)
{
    std::lock_guard<std::mutex> card(card_mutex());   // (one thread on the card at a time: the Vita's fd layer, 2026-11-05)
    std::ifstream f(std::filesystem::u8path(path), std::ios::binary | std::ios::ate);
    if (!f) {
        error = "can't open file";
        return false;
    }
    const uint64_t size = uint64_t(f.tellg());
    uint8_t header[16];
    f.seekg(0);
    if (size < 16 || !f.read(reinterpret_cast<char *>(header), 16)) {
        error = "not a FAR archive";
        return false;
    }
    ByteReader r(header, 16);
    if (r.fixed_string(8) != "FAR!byAZ") {
        error = "not a FAR archive";
        return false;
    }
    uint32_t version = r.u32le();
    uint32_t manifest = r.u32le();
    if (version != 1) {
        error = "unsupported FAR version " + std::to_string(version);
        return false;
    }
    if (manifest >= size) {
        error = "manifest offset out of range";
        return false;
    }
    std::vector<uint8_t> m(size_t(size - manifest));
    f.seekg(std::streamoff(manifest));
    if (!f.read(reinterpret_cast<char *>(m.data()), std::streamsize(m.size()))) {
        error = "can't read manifest";
        return false;
    }
    if (parse_manifest(m.data(), m.size(), size, true, out) || parse_manifest(m.data(), m.size(), size, false, out))
        return true;
    error = "corrupt manifest";
    return false;
}

} // namespace ts
