// How much memory the program holds, for the memory lines in the log: the C heap in use on the
// Vita (where it runs out); on PC, the bytes the engine's own C++ allocations hold (every new,
// so every container), counted here: the process's private memory there is mostly the GL
// driver's, which says nothing about the Vita.
#include "memory_probe.h"

#include <atomic>
#include <cstdlib>
#include <new>

#include <cstdio>

#if defined(__vita__)
#include <malloc.h>
#include <vitaGL.h>
#endif

#if !defined(__vita__)
namespace {
std::atomic<size_t> g_bytes{ 0 };
constexpr size_t kHeader = 16;   // the size, before the block (kept 16-byte aligned)
} // namespace

void *operator new(size_t size)
{
    void *p = std::malloc(size + kHeader);
    if (!p)
        throw std::bad_alloc();
    *static_cast<size_t *>(p) = size;
    g_bytes += size;
    return static_cast<char *>(p) + kHeader;
}
void *operator new[](size_t size) { return operator new(size); }
void *operator new(size_t size, const std::nothrow_t &) noexcept
{
    try {
        return operator new(size);
    } catch (...) {
        return nullptr;
    }
}
void *operator new[](size_t size, const std::nothrow_t &t) noexcept { return operator new(size, t); }
void operator delete(void *p) noexcept
{
    if (!p)
        return;
    char *block = static_cast<char *>(p) - kHeader;
    g_bytes -= *reinterpret_cast<size_t *>(block);
    std::free(block);
}
void operator delete[](void *p) noexcept { operator delete(p); }
void operator delete(void *p, size_t) noexcept { operator delete(p); }
void operator delete[](void *p, size_t) noexcept { operator delete(p); }
void operator delete(void *p, const std::nothrow_t &) noexcept { operator delete(p); }
void operator delete[](void *p, const std::nothrow_t &) noexcept { operator delete(p); }
#endif

namespace ts {

std::string gpu_pools()
{
#if defined(__vita__)
    static const struct {
        vglMemType type;
        const char *name;
    } kPools[] = { { VGL_MEM_VRAM, "vram" }, { VGL_MEM_RAM, "ram" }, { VGL_MEM_PHYCONT, "phycont" },
                   { VGL_MEM_BUDGET, "budget" }, { VGL_MEM_EXTERNAL, "heap" } };
    std::string out;
    for (const auto &p : kPools) {
        const size_t total = vglMemTotal(p.type), free = vglMemFree(p.type);
        char part[64];
        std::snprintf(part, sizeof part, "%s%s %.1f/%.1f MB", out.empty() ? "" : ", ", p.name,
                      (total > free ? total - free : 0) / 1048576.0, total / 1048576.0);
        out += part;
    }
    return out;
#else
    return {};
#endif
}

size_t memory_in_use()
{
#if defined(__vita__)
    return size_t(mallinfo().uordblks);
#else
    return g_bytes.load();
#endif
}

} // namespace ts
