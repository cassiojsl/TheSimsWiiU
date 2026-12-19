// A few threads that share out a job of independent parts (posing each Sim): run() hands
// the parts to them and the calling thread, and returns once all are done. The parts must
// not depend on one another; what they write must be their own.
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <vector>

#include "core/fast_clock.h"   // (the pool's own timing: steady_clock's read is 6.5 us on the Vita)

#if defined(__vita__) || defined(__WIIU__)
#include <pthread.h>
#else
#include <thread>
#endif

namespace ts {

class WorkPool {
public:
    // `workers` threads besides the caller's (0: run() does everything itself).
    explicit WorkPool(int workers);
    ~WorkPool();
    WorkPool(const WorkPool &) = delete;
    WorkPool &operator=(const WorkPool &) = delete;

    // fn(i) for every i in [0, n), on the workers and here; returns when all have run.
    void run(int n, const std::function<void(int)> &fn);
    // The same in two halves: start() hands the parts to the workers and returns at once (fn must
    // live until finish()); the caller does other work meanwhile, then finish() takes parts itself
    // until `stop` says there's no more time (the parts not begun are left undone: returned), and
    // waits for the ones in hand. run() can't be called in between (busy()). The Sims' poses run
    // under the objects' compose this way: 7 poses of 2.7 ms on three threads after it were 8-10 ms
    // of a frame at lot 26's restaurant on the Vita (2026-11-07).
    void start(int n, const std::function<void(int)> &fn);
    int finish(const std::function<bool()> &stop = {});
    bool busy() const { return busy_.load(); }
    // The waits time out and look again: on the Vita a wake-up can be lost (the 2026-10-27
    // freeze: the caller waiting for the workers, both idle, the count at zero), and a wait
    // with no end is then a freeze. A lost one costs this long instead.
    static constexpr std::chrono::milliseconds kLook{ 2 };
    int workers() const { return int(threads_.size()); }
    // Debug: how long after start() a worker first claimed a part, summed over the starts since the
    // last take (the Vita's wake-up latency: the timed waits look every kLook).
    void take_latency(double &ms, int &starts) { ms = latency_ms_.exchange(0.0); starts = latency_starts_.exchange(0); }
    // Debug: start()'s own time in its two halves, summed since the last take: the state set under the lock,
    // and the workers woken (4-12 ms a frame of the main thread at the diner, the Vita, 2026-11-16).
    void take_start_times(double &lock_ms, double &wake_ms)
    {
        lock_ms = start_lock_ms_.exchange(0.0);
        wake_ms = start_wake_ms_.exchange(0.0);
    }
    // The workers woken by a kernel semaphore instead of the condition variable (the Vita; elsewhere
    // nothing changes), and run `below` steps under the priority of the thread that made the pool
    // (0: the same). For trying each on the console: the remote's `pool`.
    void set_wake_by_sema(bool on) { wake_by_sema_ = on; }
    void set_priority_below(int below) { priority_below_ = below; }
    bool wake_by_sema() const { return wake_by_sema_.load(); }
    int priority_below() const { return priority_below_.load(); }

private:
    void work();
    void take_parts();

    std::mutex mutex_;
    std::condition_variable wake_, done_;
    const std::function<void(int)> *job_ = nullptr;
    // Read without the lock by the spins (below): a part is claimed with next_, counted with
    // done_parts_ when finished; the caller returns once every part is done, whether a worker
    // woke in time for it or not.
    std::atomic<int> parts_{ 0 };
    std::atomic<int> next_{ 0 };
    std::atomic<int> done_parts_{ 0 };
    std::atomic<unsigned> generation_{ 0 };
    std::atomic<bool> quit_{ false };
    FastClock::time_point started_at_;
    std::atomic<bool> first_claimed_{ true };
    std::atomic<double> latency_ms_{ 0.0 };
    std::atomic<int> latency_starts_{ 0 };
    std::atomic<bool> busy_{ false };   // between start() and finish()
    std::atomic<double> start_lock_ms_{ 0.0 }, start_wake_ms_{ 0.0 };
    std::atomic<bool> wake_by_sema_{ false };
    std::atomic<int> priority_below_{ 0 };
    int wake_sema_ = -1;       // the Vita's kernel semaphore (set_wake_by_sema)
    int base_priority_ = 0;    // the making thread's priority (the Vita)
    void wake_workers();
#if defined(__vita__) || defined(__WIIU__)
    std::vector<pthread_t> threads_;
#else
    std::vector<std::thread> threads_;
#endif
};

} // namespace ts
