// Index of every object definition in an install, keyed by GUID.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "files/chunks.h"
#include "files/install.h"

namespace ts {

struct ObjectInfo {
    uint32_t guid = 0;
    std::string where;        // IFF path, as reported by walk_install
    FileRef ref;              // where to re-read that IFF
    uint16_t objd_id = 0;
    std::string label;        // OBJD chunk label
    std::string name;         // catalogue name (CTSS string 0), may be empty
    std::string semi_global;  // GLOB name, may be empty
    Objd objd;
    // A Sim made while playing: its bodystring (else STR# 200 of its file).
    std::vector<std::string> body_strings;
};

struct ObjectIndex {
    std::map<uint32_t, ObjectInfo> by_guid;
    std::vector<std::pair<uint32_t, std::string>> duplicates;   // guid, the later file that also defines it
};

// Adds the objects defined in one IFF. Files must be added in load order;
// a GUID already in the index keeps its first definition.
void index_objects(const IffSource &src, ObjectIndex &index);

} // namespace ts
