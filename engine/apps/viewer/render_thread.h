// The drawing on a thread of its own (the perf branch, 2026-11-19; TS_RENDER_THREAD): one job at a time, handed
// over by the main thread with post() and waited for with sync(). While a job runs the GL is the thread's: the
// main thread calls no GL between post() and sync() (on the PC the context itself is handed over and taken
// back, so a call from the wrong side fails at once; vitaGL has no such notion, there it is the caller's care).
// A job's exception comes back from sync().
#pragma once

#include <atomic>
#include <exception>
#include <functional>

#include <SDL.h>

#if defined(__vita__) || defined(__WIIU__)
#include <pthread.h>
#else
#include <thread>
#endif

#include "core/thread_clock.h"

namespace ts {

class RenderThread {
public:
    using Job = std::function<void()>;

    RenderThread() = default;
    RenderThread(const RenderThread &) = delete;
    RenderThread &operator=(const RenderThread &) = delete;
    ~RenderThread() { stop(); }

    // `take` and `give`: the GL context made the calling thread's, and let go of (the PC; empty on the Vita).
    // `first`: run once on the thread, before its first job (the Vita: SDL keeps "the window made current" for
    // each thread, and its swap on a thread that never made it so does nothing, without a word).
    // False: no thread could be made (the caller draws itself, as before).
    bool start(Job first, Job take, Job give)
    {
        if (made_)
            return true;
        first_ = std::move(first);
        take_ = std::move(take);
        give_ = std::move(give);
        wake_ = SDL_CreateSemaphore(0);
        done_ = SDL_CreateSemaphore(0);
        release_ = SDL_CreateSemaphore(0);
        if (!wake_ || !done_ || !release_)
            return false;
#if defined(__vita__) || defined(__WIIU__)
        // (pthread_create, as the game's thread and the pool's: a thread SDL makes there has no pthread state.)
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setstacksize(&attr, 1 << 20);
        made_ = pthread_create(&thread_, &attr, [](void *self) -> void * {
                    static_cast<RenderThread *>(self)->work();
                    return nullptr;
                }, this) == 0;
        pthread_attr_destroy(&attr);
#else
        thread_ = std::thread([this] { work(); });
        made_ = true;
#endif
        return made_;
    }
    bool made() const { return made_; }
    // A job in hand (handed over and not yet waited for).
    bool pending() const { return pending_; }
    // Still running (the main thread's question; false once the job's last line has run).
    bool busy() const { return busy_.load(); }
    // The calling thread is this one.
    bool on_thread() const { return made_ && SDL_ThreadID() == id_.load(); }

    // Hands `job` over and returns at once. The one before must have been waited for (sync()).
    void post(Job job)
    {
        sync();
        if (give_)
            give_();
        job_ = std::move(job);
        busy_ = true;
        pending_ = true;
        SDL_SemPost(wake_);
    }
    // A frame's job: handed over as by post(); the caller then waits (wait_release()) only until the job calls
    // release(), or ends without having, and goes on while the rest of the job runs.
    void post_frame(Job job)
    {
        sync();
        released_ = false;
        frame_job_ = true;
        post(std::move(job));
    }
    void release()
    {
        if (frame_job_.load() && !released_.exchange(true))
            SDL_SemPost(release_);
    }
    void wait_release() { SDL_SemWait(release_); }
    // Waits for the job in hand, if any; the GL is the caller's again. Rethrows what the job threw.
    void sync()
    {
        if (!pending_)
            return;
        SDL_SemWait(done_);
        pending_ = false;
        if (take_)
            take_();
        if (failed_) {
            std::exception_ptr e = failed_;
            failed_ = nullptr;
            std::rethrow_exception(e);
        }
    }
    void run(Job job)
    {
        post(std::move(job));
        sync();
    }
    void stop()
    {
        if (!made_)
            return;
        try {
            sync();
        } catch (...) {
        }
        quit_ = true;
        SDL_SemPost(wake_);
#if defined(__vita__) || defined(__WIIU__)
        pthread_join(thread_, nullptr);
#else
        thread_.join();
#endif
        made_ = false;
    }

private:
    void work()
    {
        thread_clock_register("render");
        id_ = SDL_ThreadID();
        for (;;) {
            SDL_SemWait(wake_);
            if (quit_.load())
                return;
            if (first_) {
                first_();
                first_ = nullptr;
            }
            if (take_)
                take_();
            try {
                job_();
            } catch (...) {
                failed_ = std::current_exception();
            }
            job_ = nullptr;
            release();   // (a frame's job that never let its poster go: now)
            frame_job_ = false;
            if (give_)
                give_();
            busy_ = false;
            SDL_SemPost(done_);
        }
    }

    Job first_, take_, give_, job_;
    SDL_sem *wake_ = nullptr, *done_ = nullptr, *release_ = nullptr;
    std::atomic<bool> busy_{ false }, quit_{ false }, frame_job_{ false }, released_{ false };
    std::atomic<SDL_threadID> id_{ 0 };
    bool pending_ = false, made_ = false;
    std::exception_ptr failed_;
#if defined(__vita__) || defined(__WIIU__)
    pthread_t thread_{};
#else
    std::thread thread_;
#endif
};

} // namespace ts
