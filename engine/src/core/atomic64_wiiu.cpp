// 64-bit atomics for the Wii U's 32-bit PowerPC, which has no instructions for them: GCC calls
// these (libatomic's names), and devkitPPC ships no libatomic. One spin lock for all, as
// libatomic's own fallback does; the engine's 64-bit atomics are counters and clocks, touched a
// few times a frame.
#if defined(__WIIU__)

#include <coreinit/spinlock.h>

#include <cstdint>
#include <cstring>

namespace {
OSSpinLock lock_ = [] {
    OSSpinLock l;
    OSInitSpinLock(&l);
    return l;
}();

struct Hold {
    Hold() { OSUninterruptibleSpinLock_Acquire(&lock_); }
    ~Hold() { OSUninterruptibleSpinLock_Release(&lock_); }
};
} // namespace

extern "C" {

uint64_t __atomic_load_8(const volatile void *p, int)
{
    Hold h;
    return *static_cast<const volatile uint64_t *>(p);
}

void __atomic_store_8(volatile void *p, uint64_t v, int)
{
    Hold h;
    *static_cast<volatile uint64_t *>(p) = v;
}

uint64_t __atomic_exchange_8(volatile void *p, uint64_t v, int)
{
    Hold h;
    volatile uint64_t *q = static_cast<volatile uint64_t *>(p);
    const uint64_t old = *q;
    *q = v;
    return old;
}

uint64_t __atomic_fetch_add_8(volatile void *p, uint64_t v, int)
{
    Hold h;
    volatile uint64_t *q = static_cast<volatile uint64_t *>(p);
    const uint64_t old = *q;
    *q = old + v;
    return old;
}

uint64_t __atomic_fetch_sub_8(volatile void *p, uint64_t v, int)
{
    Hold h;
    volatile uint64_t *q = static_cast<volatile uint64_t *>(p);
    const uint64_t old = *q;
    *q = old - v;
    return old;
}

bool __atomic_compare_exchange_8(volatile void *p, void *expected, uint64_t desired, bool, int, int)
{
    Hold h;
    volatile uint64_t *q = static_cast<volatile uint64_t *>(p);
    uint64_t want;
    std::memcpy(&want, expected, 8);
    if (*q == want) {
        *q = desired;
        return true;
    }
    const uint64_t now = *q;
    std::memcpy(expected, &now, 8);
    return false;
}

} // extern "C"

#endif
