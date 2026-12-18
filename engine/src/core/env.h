#pragma once
// The debug switches (TS_...), read from the environment once each and kept. std::getenv walks the
// whole environment every call (on Windows, a long one; on the Vita, under newlib's lock): the VM
// asked it on every routine return, and free will on the PC spent two thirds of its time in it (the
// sampler, 2026-11-05). The environment isn't changed once the game runs (the Vita's env.txt is
// set before anything asks).
//
// TS_ENV("NAME"): a static of its own at each call site, read the first time (a guard's test after
// that). ts::env: the same through a per-thread table (0.5 us a lookup on the Vita: its thread-local
// storage is slow), for a name that isn't a literal.
#include "core/tls.h"
#include <cstdlib>
#include <unordered_map>

#define TS_ENV(name) ([]() -> const char * { static const char *const ts_env_value = std::getenv(name); return ts_env_value; }())

namespace ts {

inline const char *env(const char *name)
{
    using Seen = std::unordered_map<const char *, const char *>;
    TS_THREAD_LOCAL(Seen, seen);
    if (auto it = seen.find(name); it != seen.end())
        return it->second;
    const char *v = std::getenv(name);
    seen.emplace(name, v);
    return v;
}

} // namespace ts
