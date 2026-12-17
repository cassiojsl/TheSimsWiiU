#pragma once

#include <cstddef>
#include <string>

namespace ts {

// Bytes the program holds now (see memory_probe.cpp for what that counts on each machine).
size_t memory_in_use();
// The GPU library's memory pools, used / total MB each (the Vita: video memory, RAM, physically
// contiguous RAM, the budget RAM, and what it took from the C heap); empty elsewhere.
std::string gpu_pools();

} // namespace ts
