#include "core/tls.h"
#include "core/log_sink.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#if defined(__vita__)
#include <psp2/kernel/threadmgr.h>
#endif

namespace ts {

namespace {
// Which thread this is, without anything being allocated to find out (on the console std::this_thread::get_id()
// makes a handle, with malloc, for a thread the C++ library did not start itself, and thread_local is emulated:
// a malloc at each thread's first use. The log must work when memory has run out).
#if defined(__vita__)
uintptr_t this_thread()
{
    return uintptr_t(sceKernelGetThreadId());
}
#else
uintptr_t this_thread()
{
    TS_THREAD_LOCAL(char, mark, 0);
    return reinterpret_cast<uintptr_t>(&mark);
}
#endif

// A short rest. No condition variable anywhere in the sink: on the console its wait faults in a thread the
// C++ library did not start (the 2026-10-27 crash, main.cpp's SimThread), and any thread may print. A mutex
// and a rest are safe in all of them.
void rest(int ms)
{
#if defined(__vita__)
    sceKernelDelayThread(SceUInt(ms) * 1000);
#else
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
#endif
}

size_t count_lines(const char *data, size_t n)
{
    size_t lines = 0;
    for (const char *p = data, *end = data + n; (p = static_cast<const char *>(std::memchr(p, '\n', size_t(end - p)))) != nullptr; ++p)
        ++lines;
    return lines;
}
} // namespace

void LogSink::open(Write write, void *where)
{
    write_ = write;
    where_ = where;
    tallied_ = std::chrono::steady_clock::now();
}

void LogSink::start(int every_ms)
{
    if (thread_.joinable())
        return;
    thread_ = std::thread([this, every_ms] {
        for (;;) {
            // Every so often; sooner, looked for every hundredth of a second, when half of the room is taken.
            bool last = false;
            for (int rested = 0; rested < every_ms; rested += 10) {
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    last = stopping_;
                    if (last || full_ || fill_ > kRoom / 2)
                        break;
                }
                rest(10);
            }
            write_out(false);
            if (last)
                return;
        }
    });
}

void LogSink::stop()
{
    if (!thread_.joinable())
        return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    thread_.join();
    write_out(true);
}

// Whole lines into what waits to be written (under the lock, which a wait for room gives up while it lasts).
void LogSink::keep(std::unique_lock<std::mutex> &lock, const char *data, size_t n, bool may_wait)
{
    if (!full_ && n > kRoom - fill_ && may_wait && wait_ms_ > 0) {
        // No room: the writer is waited for (it takes all that waits at once, and looks every hundredth of a
        // second), a millisecond at a time with the lock given up, and the wait noted.
        const auto from = std::chrono::steady_clock::now();
        double waited = 0;
        while (!full_ && n > kRoom - fill_ && waited < wait_ms_) {
            lock.unlock();
            rest(1);
            lock.lock();
            waited = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
        }
        ++waits_;
        waited_ms_ = std::max(waited_ms_, waited);
    }
    if (full_ || n > kRoom - fill_) {
        // Still none (the writer did not come back in time): counted, and nothing more kept or waited for
        // until it has been (a shorter line let in after this one would put the note in the wrong place).
        full_ = true;
        dropped_lines_ += count_lines(data, n);
        dropped_bytes_ += n;
        return;
    }
    std::memcpy(front_ + fill_, data, n);
    fill_ += n;
}

// This thread's unfinished line; or, with `take`, one to start: a free one, or when all are taken (by threads
// that ended mid-line) the one longest untouched, whose text is handed on first with a line end put to it.
LogSink::Piece *LogSink::piece_of(std::unique_lock<std::mutex> &lock, uintptr_t who, bool take)
{
    Piece *free = nullptr, *oldest = nullptr;
    for (Piece &piece : pieces_) {
        if (piece.owner == who)
            return &piece;
        if (!piece.owner)
            free = free ? free : &piece;
        else if (!piece.busy && (!oldest || piece.touched < oldest->touched))
            oldest = &piece;
    }
    if (!take)
        return nullptr;
    if (!free && oldest) {
        oldest->text[oldest->len++] = '\n';
        keep(lock, oldest->text, oldest->len, false);
        free = oldest;
    }
    if (free) {
        free->owner = who;
        free->len = 0;
    }
    return free;
}

void LogSink::put(const char *data, size_t n)
{
    if (!write_ || !n)
        return;
    const uintptr_t me = this_thread();
    std::unique_lock<std::mutex> lock(mutex_);
    Piece *piece = piece_of(lock, me, false);
    // The usual case: a whole line, or several, and nothing of this thread's waiting for its end.
    if (!piece && data[n - 1] == '\n' && n <= kRoom / 4) {
        keep(lock, data, n, true);
        return;
    }
    // Otherwise through a piece of the thread's own: a line printed in parts (the library hands puts() over as
    // the text and then the line end, and a long printf a kilobyte at a time) is handed on when its end comes.
    if (!piece)
        piece = piece_of(lock, me, true);
    if (!piece) {   // (none to be had: every one in use this moment. As it comes)
        for (; n; data += std::min(n, kPiece), n -= std::min(n, kPiece))
            keep(lock, data, std::min(n, kPiece), true);
        return;
    }
    piece->busy = true;   // (not to be taken from under a wait for room)
    piece->touched = ++touch_;
    while (n) {
        const size_t take = std::min(n, kPiece - piece->len);
        std::memcpy(piece->text + piece->len, data, take);
        piece->len += take;
        data += take;
        n -= take;
        size_t whole = piece->len;
        while (whole && piece->text[whole - 1] != '\n')
            --whole;
        if (!whole && piece->len == kPiece) {
            // Longer than the piece: cut here, with a line end put in, so that what is handed over always ends
            // a line and another thread's line can never be joined onto it. The rest follows as a line of its own.
            piece->text[piece->len++] = '\n';
            whole = piece->len;
        }
        if (whole) {
            keep(lock, piece->text, whole, true);
            std::memmove(piece->text, piece->text + whole, piece->len - whole);
            piece->len -= whole;
        }
    }
    piece->busy = false;
    if (!piece->len)
        piece->owner = 0;   // given back
}

void LogSink::flush()
{
    if (!write_)
        return;
    {
        std::unique_lock<std::mutex> lock(mutex_);
        if (Piece *piece = piece_of(lock, this_thread(), false)) {   // the caller's unfinished line: as far as it goes
            piece->busy = true;   // (not to be taken from under a wait for room)
            if (piece->len)
                keep(lock, piece->text, piece->len, true);
            piece->busy = false;
            piece->len = 0;
            piece->owner = 0;
        }
    }
    write_out(true);
}

// All of it, however the place takes it: on from where it stopped after a short write, the same bytes again
// only after a failure (which took none), and given up after three failures on end.
bool LogSink::write_all(const char *data, size_t n)
{
    int failures = 0;
    while (n) {
        const long took = write_(where_, data, n);
        if (took <= 0) {
            ++counts_.failed_writes;
            if (++failures == 3) {
                refused_ += n;
                refused_why_ = took;
                counts_.bytes_refused += n;
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }
        failures = 0;
        const size_t done = std::min(size_t(took), n);
        if (done < n)
            ++counts_.short_writes;
        counts_.lines_out += count_lines(data, done);
        counts_.bytes_out += done;
        at_line_start_ = data[done - 1] == '\n';
        data += done;
        n -= done;
    }
    return true;
}

void LogSink::write_out(bool asked)
{
    std::lock_guard<std::mutex> io(io_mutex_);
    char *text = nullptr;
    size_t n = 0;
    uint64_t lines = 0, bytes = 0, waits = 0;
    double waited_ms = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        waits = waits_;
        waited_ms = waited_ms_;
        waits_ = 0;
        waited_ms_ = 0;
        text = front_;
        n = fill_;
        front_ = back_;   // (the back is free: its last write ended under io_mutex_)
        back_ = text;
        fill_ = 0;
        full_ = false;
        lines = dropped_lines_;
        bytes = dropped_bytes_;
        dropped_lines_ = dropped_bytes_ = 0;
    }
    char note[160];
    if (refused_) {   // what the last write could not put down: said first, where it is missing
        const uint64_t was = refused_;
        refused_ = 0;
        const int len = std::snprintf(note, sizeof note, "%slog: %llu bytes not written here: refused three times on end (%ld)\n",
                                      at_line_start_ ? "" : "\n", static_cast<unsigned long long>(was), refused_why_);
        if (!write_all(note, size_t(len)))
            refused_ += was;   // (still refused: said the next time, with what is refused now)
    }
    if (n)
        write_all(text, n);
    if (lines || bytes) {
        counts_.lines_dropped += lines;
        counts_.bytes_dropped += bytes;
        const int len = std::snprintf(note, sizeof note, "%slog: %llu lines (%llu bytes) not kept here: more was printed than could wait to be written\n",
                                      at_line_start_ ? "" : "\n", static_cast<unsigned long long>(lines), static_cast<unsigned long long>(bytes));
        write_all(note, size_t(len));
    }
    if (waits && at_line_start_) {
        counts_.waits += waits;
        const int len = std::snprintf(note, sizeof note, "log: %llu prints above this line waited for the writer, the longest %.0f ms\n",
                                      static_cast<unsigned long long>(waits), waited_ms);
        write_all(note, size_t(len));
    }
    // The tally: every ten seconds, and when a flush was asked for (not more than once a second), at a line's start.
    if (tally_ && at_line_start_ && !refused_) {
        const auto now = std::chrono::steady_clock::now();
        if (now - tallied_ >= std::chrono::seconds(asked ? 1 : 10)) {
            tallied_ = now;
            const int len = std::snprintf(note, sizeof note, "log: %llu lines, %llu bytes above this line\n",
                                          static_cast<unsigned long long>(counts_.lines_out), static_cast<unsigned long long>(counts_.bytes_out));
            write_all(note, size_t(len));
        }
    }
}

LogSink::Counts LogSink::counts()
{
    std::lock_guard<std::mutex> io(io_mutex_);
    return counts_;
}

LogSink &log_sink()
{
    static LogSink sink;
    return sink;
}

void log_flush()
{
    std::fflush(stdout);
    std::fflush(stderr);
    log_sink().flush();
}

} // namespace ts
