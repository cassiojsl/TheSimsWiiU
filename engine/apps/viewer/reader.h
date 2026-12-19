// Files read on a thread of their own, so the game doesn't wait on the memory card: a
// song as a mode starts, the catalogue items about to be pointed at. Ask with request();
// take() hands the bytes over once they're in.
#pragma once

#include "core/cv_wait.h"
#include "core/thread_clock.h"

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <fstream>
#include <filesystem>
#include <map>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <vector>

#include "files/install.h"
#include "core/memory_kind.h"

namespace ts {

class BackgroundReader {
public:
    BackgroundReader() : thread_([this] { run(); }) {}
    ~BackgroundReader()
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            quit_ = true;
        }
        wake_.notify_all();
        thread_.join();
    }
    BackgroundReader(const BackgroundReader &) = delete;
    BackgroundReader &operator=(const BackgroundReader &) = delete;

    // A whole file, or `size` bytes of it from `offset` (size 0: to the end). Returns a ticket.
    uint64_t request(const std::string &path, uint64_t offset = 0, uint64_t size = 0)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const uint64_t ticket = next_++;
        jobs_.push_back({ ticket, path, offset, size });
        wake_.notify_one();
        return ticket;
    }
    // The same, ahead of everything queued (but after other urgent ones): what the game's code
    // waits on now (an animation, an object being made), not stuck behind a lot's whole read-ahead
    // list (up to 16 MB): Sims waited 12 ticks, then read on the spot, 25 reads in one tick
    // as a downtown lot began (the Vita, 2026-11-05).
    uint64_t request_urgent(const std::string &path, uint64_t offset = 0, uint64_t size = 0)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const uint64_t ticket = next_++;
        auto at = jobs_.begin();
        while (at != jobs_.end() && at->urgent)
            ++at;
        jobs_.insert(at, { ticket, path, offset, size, true });
        wake_.notify_one();
        return ticket;
    }
    // The bytes, once read (empty if the file couldn't be); false while still waiting.
    bool take(uint64_t ticket, std::vector<uint8_t> &out)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = done_.find(ticket);
        if (it == done_.end())
            return false;
        done_bytes_ -= it->second.size();
        out = std::move(it->second);
        done_.erase(it);
        return true;
    }
    // Not wanted any more: dropped unread, or its bytes let go.
    void forget(uint64_t ticket)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (auto d = done_.find(ticket); d != done_.end()) {
            done_bytes_ -= d->second.size();
            done_.erase(d);
        }
        for (auto it = jobs_.begin(); it != jobs_.end(); ++it)
            if (it->ticket == ticket) {
                jobs_.erase(it);
                break;
            }
        forgotten_.push_back(ticket);
    }
    // Where a request is (the wait log): "queued n of m", "read, not taken", or "gone"; and the untaken bytes.
    std::string where(uint64_t ticket)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (done_.count(ticket))
            return "read, not taken (" + std::to_string(done_bytes_ / 1024) + " KB untaken)";
        size_t at = 0;
        for (const Job &j : jobs_) {
            at++;
            if (j.ticket == ticket)
                return "queued " + std::to_string(at) + " of " + std::to_string(jobs_.size()) + " (" +
                       std::to_string(done_bytes_ / 1024) + " KB untaken)";
        }
        return "being read or gone (" + std::to_string(jobs_.size()) + " queued, " + std::to_string(done_bytes_ / 1024) +
               " KB untaken)";
    }
    // Each read not yet taken: its ticket and size (the wait log: whose they are).
    std::vector<std::pair<uint64_t, size_t>> untaken()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::pair<uint64_t, size_t>> out;
        for (const auto &[ticket, bytes] : done_)
            out.push_back({ ticket, bytes.size() });
        return out;
    }
    // The bytes read and not yet taken (the memory log).
    size_t held_bytes()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        size_t n = 0;
        for (const auto &[ticket, bytes] : done_)
            n += bytes.size();
        return n;
    }

private:
    struct Job {
        uint64_t ticket;
        std::string path;
        uint64_t offset, size;
        bool urgent = false;
    };
    void run()
    {
        ts::thread_clock_register("reader");
        for (;;) {
            Job job;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                // (Timed: a wake-up can be lost on the Vita, see WorkPool::kLook.)
                // (And not while what was read and not yet taken is over its limit: 12.7 MB of it lay
                // among the sprites at downtown, 2026-11-05.)
                while (!ts::cv_wait_for(wake_, lock, std::chrono::milliseconds(20),
                                       [this] { return quit_ || (!jobs_.empty() && (done_bytes_ < kDoneLimit || jobs_.front().urgent)); })) {
                }
                if (quit_)
                    return;
                job = jobs_.front();
                jobs_.pop_front();
            }
            ts::MemScope scope(ts::MemKind::ReadAhead);   // (placed among the churn on the Vita: core/memory_kind.h)
            std::vector<uint8_t> bytes;
            try {
                if (job.size == 0 && job.offset == 0) {
                    read_file(job.path, bytes);
                } else {
                    FileRef ref;
                    ref.path = job.path;
                    ref.offset = job.offset;
                    ref.size = uint32_t(job.size);
                    read_ref_direct(ref, bytes);
                }
            } catch (const std::bad_alloc &) {   // no room: as a file that couldn't be read (on this
                std::vector<uint8_t>().swap(bytes);   // thread, uncaught, it would end the program)
            }
            std::lock_guard<std::mutex> lock(mutex_);
            if (auto f = std::find(forgotten_.begin(), forgotten_.end(), job.ticket); f != forgotten_.end()) {
                forgotten_.erase(f);
                continue;
            }
            done_bytes_ += bytes.size();
            done_[job.ticket] = std::move(bytes);
        }
    }
    static constexpr size_t kDoneLimit = size_t(4) << 20;   // read and not yet taken: the reader waits past it

    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Job> jobs_;
    std::map<uint64_t, std::vector<uint8_t>> done_;
    size_t done_bytes_ = 0;
    std::vector<uint64_t> forgotten_;
    uint64_t next_ = 1;
    bool quit_ = false;
    std::thread thread_;   // last: started once the rest is ready
};

} // namespace ts
