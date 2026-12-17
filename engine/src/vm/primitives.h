// Shared by the primitive implementations: operand decoding (little-endian
// fields of the instruction's 8 operand bytes) and the second registration
// step for primitives kept in other files.
#pragma once

#include <algorithm>
#include <cstdint>

#include "vm/vm.h"

namespace ts::vm {

inline int16_t s16(const uint8_t *op, int at)
{
    return int16_t(op[at] | op[at + 1] << 8);
}

inline uint16_t u16(const uint8_t *op, int at)
{
    return uint16_t(op[at] | op[at + 1] << 8);
}

inline uint32_t u32(const uint8_t *op, int at)
{
    return uint32_t(op[at]) | uint32_t(op[at + 1]) << 8 | uint32_t(op[at + 2]) << 16 | uint32_t(op[at + 3]) << 24;
}

// Registers the primitives that live outside primitives_core.cpp.
void register_more_primitives(Vm &vm);

// An object variable as the game's code reads it (memory.cpp): the room where it is now, not the
// kept one (refreshed every 30 ticks).
int16_t object_value_now(const Vm &vm, const Entity &e, int16_t var);

// The animations `root`'s tree (the object's own and semi-global routines) can play, asked of the
// background reader now, for `caller` to play (primitives_world.cpp). How many were asked.
int read_ahead_animations(Vm &vm, const Entity &caller, const CodeOwner &code, const Routine *root);

} // namespace ts::vm
