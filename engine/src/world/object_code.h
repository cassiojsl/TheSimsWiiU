// Facts about an object's SimAntics code found by reading it, without
// running it: until the VM exists, this is how the renderer learns things
// objects only set up when they initialise.
#pragma once

#include <cstdint>
#include <map>
#include <utility>

#include "files/content.h"

namespace ts {

class ObjectCode {
public:
    explicit ObjectCode(Content &content) : content_(content) {}

    // True if code reachable from the object's entry points (its OBJD
    // routines and OBJf function table) sets flag `flag` (1-based, as
    // SimAntics numbers them) of its own object-data field `field` with a
    // literal, e.g. Flags (8) bit 11 = hide for cutaway.
    bool sets_own_flag(const ObjectInfo &info, int field, int flag);
    const Content &content() const { return content_; }

private:
    Content &content_;
    std::map<std::pair<uint32_t, int>, bool> cache_;   // (guid, field << 8 | flag)
};

} // namespace ts
