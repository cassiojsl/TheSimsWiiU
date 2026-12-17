// IFF resource files ("IFF FILE 2.5", or 2.0 in old lots): a sequence of typed chunks such as
// OBJD (object definitions), BHAV (SimAntics behaviours) and SPR2 (sprites).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ts {

struct IffChunk {
    char type[5] = {};    // four-character code, NUL terminated
    uint16_t id = 0;
    uint16_t flags = 0;
    std::string label;
    uint32_t offset = 0;  // of the chunk body within the file
    uint32_t size = 0;    // of the chunk body
};

struct IffFile {
    std::vector<IffChunk> chunks;
    const IffChunk *find(const char *type, uint16_t id) const;
};

// Indexes the chunks of an IFF held in memory (bodies are not decoded).
bool parse_iff(const uint8_t *data, size_t size, IffFile &out, std::string &error);

} // namespace ts
