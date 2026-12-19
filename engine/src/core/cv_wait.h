#pragma once

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace ts {

// condition_variable::wait_for, but on the Wii U a poll: the lock let go, a short sleep, the
// predicate looked at again, until it holds or the time is up. wut's timed wait sets an OSAlarm
// whose callback can still run after the wait is over and jump through what is gone (the game
// went to address 0 in __wut_cond_alarmcb a minute or two into a lot, in Cemu and on a console),
// and the engine waits with a timeout hundreds of times a second. A notify is not needed by the
// poll (it is still sent, for the other systems).
template <class Rep, class Period, class Pred>
bool cv_wait_for(std::condition_variable &cv, std::unique_lock<std::mutex> &lock,
                 const std::chrono::duration<Rep, Period> &timeout, Pred pred)
{
#if defined(__WIIU__)
    (void)cv;
    const auto until = std::chrono::steady_clock::now() + timeout;
    while (!pred()) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= until)
            return false;
        lock.unlock();
        std::this_thread::sleep_for(std::min<std::chrono::steady_clock::duration>(until - now, std::chrono::microseconds(500)));
        lock.lock();
    }
    return true;
#else
    return cv.wait_for(lock, timeout, pred);
#endif
}

} // namespace ts
