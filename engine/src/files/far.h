// FAR v1 archives ("FAR!byAZ"): an uncompressed bundle of named files with a
// manifest at the end.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ts {

struct FarEntry {
    std::string name;     // as stored, using '/' or '\' separators
    uint32_t offset = 0;
    uint32_t size = 0;    // stored size
};

struct FarArchive {
    std::vector<FarEntry> entries;
    const FarEntry *find(const std::string &name) const;   // case-insensitive
};

// Parses the manifest of an archive held in memory. Returns false and sets
// `error` if the archive is malformed.
bool parse_far(const uint8_t *data, size_t size, FarArchive &out, std::string &error);

// The same from a file on disk, reading only the header and the manifest.
bool read_far_manifest(const std::string &path, FarArchive &out, std::string &error);

} // namespace ts
