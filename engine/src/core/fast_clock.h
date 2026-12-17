#pragma once
// A clock for timing the game's own work (the slow-tick log, the profile, the route and choice
// timers). On the Vita std::chrono::steady_clock::now() costs 6.5 us (newlib's clock_gettime) and the
// tick read it twice for every running object, every tick, to name a slow tick's slowest; the
// kernel's process time is 0.7 us (the remote "bench", 2026-11-05). Elsewhere: steady_clock.
#include <chrono>
#include <cstdint>

#if defined(__vita__)
#include <psp2/kernel/processmgr.h>
#endif

namespace ts {

#if defined(__vita__)
struct FastClock {
    using rep = int64_t;
    using period = std::micro;
    using duration = std::chrono::duration<rep, period>;
    using time_point = std::chrono::time_point<FastClock>;
    static constexpr bool is_steady = true;
    static time_point now() noexcept { return time_point(duration(rep(sceKernelGetProcessTimeWide()))); }
};
#else
using FastClock = std::chrono::steady_clock;
#endif

} // namespace ts
