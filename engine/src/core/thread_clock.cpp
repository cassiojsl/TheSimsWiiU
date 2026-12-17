#include "core/thread_clock.h"

#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

#if defined(__vita__)
#include <psp2/kernel/threadmgr.h>
#include <psp2/kernel/processmgr.h>
#endif

namespace ts {

namespace {
struct Registered {
    const char *name;
    int uid;
    unsigned long long last_us;
};
std::mutex g_lock;
std::vector<Registered> g_threads;
unsigned long long g_last_wall_us = 0;
int g_pin = 0;
#if defined(__vita__)
void pin(const Registered &t)
{
    const std::string name = t.name;
    int mask = SCE_KERNEL_CPU_MASK_USER_ALL;
    if (name == "main")
        mask = SCE_KERNEL_CPU_MASK_USER_0;
    else if (name == "game")
        mask = SCE_KERNEL_CPU_MASK_USER_1;
    else if (g_pin == 1)
        mask = SCE_KERNEL_CPU_MASK_USER_2;
    const int rc = sceKernelChangeThreadCpuAffinityMask(t.uid, mask);
    std::printf("threads: %s kept to cores 0x%x (scheme %d): %s 0x%x\n", t.name, unsigned(mask), g_pin, rc < 0 ? "refused" : "ok, was", unsigned(rc));
}
#endif
} // namespace

void thread_clock_pin(int scheme)
{
#if defined(__vita__)
    std::lock_guard<std::mutex> hold(g_lock);
    g_pin = scheme;
    if (g_pin > 0)
        for (const Registered &t : g_threads)
            pin(t);
#else
    (void)scheme;
#endif
}

void thread_clock_register(const char *name)
{
#if defined(__vita__)
    std::lock_guard<std::mutex> hold(g_lock);
    g_threads.push_back({ name, sceKernelGetThreadId(), 0 });
    if (g_pin > 0)
        pin(g_threads.back());
#else
    (void)name;
#endif
}

std::string thread_clock_report(int frames)
{
#if defined(__vita__)
    std::lock_guard<std::mutex> hold(g_lock);
    if (g_threads.empty() || frames <= 0)
        return {};
    const unsigned long long wall = sceKernelGetProcessTimeWide();
    const double wall_ms = g_last_wall_us ? double(wall - g_last_wall_us) / 1000.0 : 0.0;
    g_last_wall_us = wall;
    std::string out = "threads' own run time, ms a frame:";
    double total = 0;
    for (Registered &t : g_threads) {
        SceKernelThreadInfo info;
        info.size = sizeof info;
        if (sceKernelGetThreadInfo(t.uid, &info) < 0)
            continue;
        const unsigned long long now = info.runClocks;   // (microseconds)
        const double ms = t.last_us ? double(now - t.last_us) / 1000.0 / frames : 0.0;
        t.last_us = now;
        total += ms;
        char part[64];
        std::snprintf(part, sizeof part, " %s %.2f;", t.name, ms);
        out += part;
    }
    char tail[96];
    std::snprintf(tail, sizeof tail, " all %.2f of %.2f a frame's three cores (%.1f ms a frame)", total,
                  wall_ms > 0 ? 3.0 * wall_ms / frames : 0.0, wall_ms > 0 ? wall_ms / frames : 0.0);
    return out + tail;
#else
    (void)frames;
    return {};
#endif
}

} // namespace ts
