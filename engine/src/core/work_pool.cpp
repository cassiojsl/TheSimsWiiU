#include "core/cv_wait.h"
#include "core/work_pool.h"
#include "core/thread_clock.h"

#include <algorithm>
#include <atomic>

#include <chrono>

#if defined(__vita__)
#include <psp2/kernel/threadmgr.h>
#endif

namespace ts {

WorkPool::WorkPool(int workers)
{
#if defined(__vita__)
    wake_sema_ = sceKernelCreateSema("ts_pool_wake", 0, 0, 64, nullptr);
    base_priority_ = sceKernelGetThreadCurrentPriority();
#endif
    for (int i = 0; i < workers; i++) {
#if defined(__vita__) || defined(__WIIU__)
        // A stack of its own size: the system's default for a new thread is small.
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 512 * 1024);
        pthread_t t;
        if (pthread_create(&t, &attr, [](void *self) -> void * {
                static_cast<WorkPool *>(self)->work();
                return nullptr;
            }, this) == 0)
            threads_.push_back(t);
        pthread_attr_destroy(&attr);
#else
        threads_.emplace_back([this] { work(); });
#endif
    }
}

WorkPool::~WorkPool()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        quit_ = true;
    }
    wake_.notify_all();
#if defined(__vita__) || defined(__WIIU__)
    for (pthread_t t : threads_)
        pthread_join(t, nullptr);
#else
    for (std::thread &t : threads_)
        t.join();
#endif
}

void WorkPool::take_parts()
{
    // (A part is claimed under the mutex: finish() may cut the parts short, and a part claimed
    // must then be one it waits for.)
    for (;;) {
        int i;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (next_.load() >= parts_.load())
                return;
            i = next_++;
        }
        (*job_)(i);
        done_parts_++;
    }
}

namespace {
using SpinClock = FastClock;
}

void WorkPool::wake_workers()
{
#if defined(__vita__)
    if (wake_by_sema_.load() && wake_sema_ >= 0) {
        sceKernelSignalSema(wake_sema_, int(threads_.size()));   // (over its 64: an error, and they are awake enough)
        return;
    }
#endif
    wake_.notify_all();
}

void WorkPool::work()
{
    {
        static std::atomic<int> made{ 0 };
        static const char *const kNames[4] = { "pool 1", "pool 2", "pool 3", "pool 4" };
        thread_clock_register(kNames[std::min(made++, 3)]);
    }
    unsigned seen = 0;
#if defined(__vita__)
    int below = 0;   // the steps under the maker's priority this thread runs at now
#endif
    for (;;) {
#if defined(__vita__)
        if (const int want = priority_below_.load(); want != below) {
            below = want;
            sceKernelChangeThreadPriority(sceKernelGetThreadId(), base_priority_ + below);   // (a larger number: lower)
        }
#endif
        // (No spin here: two workers spinning beside the game's thread left the main thread short of
        // a core, and the frame slower than without them, 2026-10-29. The caller spins instead, for
        // the parts in hand, and waits for no worker that woke too late to take one.)
        if (generation_.load() == seen && !quit_.load()) {
#if defined(__vita__)
            if (wake_by_sema_.load() && wake_sema_ >= 0) {
                // (Timed as the condition's wait is: a start() while the other way was on signalled nothing.)
                SceUInt us = SceUInt(std::chrono::duration_cast<std::chrono::microseconds>(kLook).count());
                sceKernelWaitSema(wake_sema_, 1, &us);
                if (generation_.load() == seen && !quit_.load())
                    continue;   // (timed out, or a signal left over from a start this thread was awake for)
            } else
#endif
            {
                std::unique_lock<std::mutex> lock(mutex_);
                while (!ts::cv_wait_for(wake_, lock, kLook, [&] { return quit_.load() || generation_.load() != seen; })) {
                }
            }
        }
        if (quit_.load())
            return;
        seen = generation_.load();
        if (!first_claimed_.exchange(true)) {   // (the first worker in on this start: its wake-up's delay)
            const double ms = std::chrono::duration<double, std::milli>(FastClock::now() - started_at_).count();
            double sum = latency_ms_.load();
            while (!latency_ms_.compare_exchange_weak(sum, sum + ms)) {
            }
            latency_starts_++;
        }
        take_parts();
        if (done_parts_.load() >= parts_.load()) {   // the last part may have been this one: the caller told
            std::lock_guard<std::mutex> lock(mutex_);
            done_.notify_all();
        }
    }
}

void WorkPool::start(int n, const std::function<void(int)> &fn)
{
    if (n <= 0)
        return;
    const auto t0 = FastClock::now();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        job_ = &fn;
        done_parts_ = 0;
        next_ = 0;
        parts_ = n;
        generation_++;
        busy_ = true;
        started_at_ = FastClock::now();
        first_claimed_ = false;
    }
    const auto t1 = FastClock::now();
    wake_workers();
    const auto t2 = FastClock::now();
    auto add = [](std::atomic<double> &to, double ms) {
        double sum = to.load();
        while (!to.compare_exchange_weak(sum, sum + ms)) {
        }
    };
    add(start_lock_ms_, std::chrono::duration<double, std::milli>(t1 - t0).count());
    add(start_wake_ms_, std::chrono::duration<double, std::milli>(t2 - t1).count());
}

int WorkPool::finish(const std::function<bool()> &stop)
{
    if (!busy_.load())
        return 0;
    int undone = 0;
    for (;;) {
        if (stop && stop()) {   // no more time: what's not begun stays undone
            std::lock_guard<std::mutex> lock(mutex_);
            const int claimed = std::min(parts_.load(), next_.load());
            undone = parts_.load() - claimed;
            parts_ = claimed;
            break;
        }
        int i;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (next_.load() >= parts_.load())
                break;
            i = next_++;
        }
        (*job_)(i);
        done_parts_++;
    }
    // The parts in workers' hands: a spin (they're at it), then the condition.
    const auto spin_until = SpinClock::now() + std::chrono::milliseconds(2);
    while (done_parts_.load() < parts_.load() && SpinClock::now() < spin_until) {
    }
    if (done_parts_.load() < parts_.load()) {
        std::unique_lock<std::mutex> lock(mutex_);
        while (!ts::cv_wait_for(done_, lock, kLook, [&] { return done_parts_.load() >= parts_.load(); })) {
        }
    }
    std::lock_guard<std::mutex> lock(mutex_);
    parts_ = 0;
    job_ = nullptr;
    busy_ = false;
    return undone;
}

void WorkPool::run(int n, const std::function<void(int)> &fn)
{
    if (n <= 0)
        return;
    // Not worth waking anyone: one or two parts. Woken for two, a worker took the second part
    // ~1-2 ms after the call (the Vita's wake-up latency) and the caller waited for it: the two
    // objects that animate at Solana each frame cost 2 ms a frame to draw afresh for 0.03 ms of
    // drawing (the compose timers, 2026-10-30).
    if (threads_.empty() || n <= 2) {
        for (int i = 0; i < n; i++)
            fn(i);
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        job_ = &fn;
        done_parts_ = 0;
        next_ = 0;
        parts_ = n;
        generation_++;
    }
    wake_workers();
    take_parts();
    // The parts still in workers' hands: a spin (they're at it), then the condition.
    const auto spin_until = SpinClock::now() + std::chrono::milliseconds(2);
    while (done_parts_.load() < n && SpinClock::now() < spin_until) {
    }
    if (done_parts_.load() < n) {
        std::unique_lock<std::mutex> lock(mutex_);
        while (!ts::cv_wait_for(done_, lock, kLook, [&] { return done_parts_.load() >= n; })) {
        }
    }
    std::lock_guard<std::mutex> lock(mutex_);
    parts_ = 0;
    job_ = nullptr;
}

} // namespace ts
