// The log's writer: what the program's threads print, kept whole and in order, written out by one thread.
//
// Why it is here (2026-12-01). On the console the log was the C library's own stdout, given a 64 KB buffer and
// flushed four times a second by a thread of its own, with printf called from the main thread, the game's, the
// drawing's and the rest. That library (newlib 4.6.0 as the SDK builds it) has no locks on its streams: its
// sys/lock.h is the one "for single-threaded apps", and fflush, vfprintf and the write under them call no lock
// (libc.a, read by its symbols and its code). So the stream's place in its buffer was moved by several threads
// at once, and two things went wrong, both seen in the measuring logs:
//  - a flush against a print: the flush puts the place back to the buffer's start BEFORE it writes, and a print
//    that had copied its text at the old place then moves the new place on by its length: its own line is gone,
//    and the old text lying at the buffer's start is written a second time (a block repeated, joined mid-word);
//  - two prints at once: both copy at the same place (one line lost) and both move it on, so a stretch nobody
//    wrote goes out: older text again, or, where the buffer had never been filled that far, NUL bytes.
// Nothing can be locked from outside (every printf is its own call into the library), so the stream is no longer
// where the text is kept: stdout and stderr are made unbuffered and their writing is this sink's put(), which is
// the only thing shared, under a lock, and one thread writes to the card.
//
// What a reader of a log can count on:
//  - a line is in the file whole, once, and each thread's lines are in the order it printed them; two threads'
//    lines are in the order they were finished. A line longer than kPiece bytes is cut there into lines of that
//    length (a line end put in), each of them whole;
//  - nothing is dropped silently. If the text waiting ever outruns the card (kRoom bytes waiting), the thread
//    that prints waits for the writer, as it did when the library's buffer filled, and a line says that prints
//    waited and for how long (a frame late there is the log's doing). Only if the writer does not come back
//    in two seconds (a card that hangs) is text let go: counted, and a line says so at that place
//    ("log: N lines (M bytes) not kept here ...");
//  - with the tally on (TS_LOG_TALLY=1), a line every ten seconds gives the lines and bytes above it in the
//    file ("log: N lines, M bytes above this line"): a file whose counts agree lost and repeated nothing.
#pragma once

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <thread>

namespace ts {

class LogSink {
public:
    // Where it is written: the bytes taken (it may take fewer than given), or 0 or less for a failure.
    using Write = long (*)(void *where, const char *data, size_t n);

    static constexpr size_t kRoom = 1 << 16;   // the text waiting to be written, at most (and as much being written)
    static constexpr size_t kPiece = 2048;     // a thread's unfinished line, at most: a longer one is cut into lines of this

    LogSink() = default;
    ~LogSink() { stop(); }
    LogSink(const LogSink &) = delete;
    LogSink &operator=(const LogSink &) = delete;

    void open(Write write, void *where);   // (before anything is put)
    bool is_open() const { return write_ != nullptr; }
    void start(int every_ms = 250);        // the thread that writes: every so often, and sooner when half is full
    void stop();                           // (that thread ended and everything written: the tests, not the console)
    void set_tally(bool on) { tally_ = on; }
    void set_wait_ms(int ms) { wait_ms_ = ms; }   // how long a print waits for room (the tests: 0, to see what is let go)

    // Any thread. A thread's text is kept apart until its line ends, then handed over whole.
    void put(const char *data, size_t n);
    // Any thread: all that was put before this, and the caller's own unfinished line, is written when it returns.
    void flush();

    struct Counts {
        uint64_t lines_out = 0, bytes_out = 0;        // written, the sink's own lines among them
        uint64_t lines_dropped = 0, bytes_dropped = 0;   // not kept: no room
        uint64_t bytes_refused = 0;                   // not written: the place refused them after three tries
        uint64_t short_writes = 0, failed_writes = 0;
        uint64_t waits = 0;                           // prints that waited for room
    };
    Counts counts();

private:
    // A thread's unfinished line. A fixed few, in the sink itself: nothing here is ever allocated.
    struct Piece {
        uintptr_t owner = 0;   // (0: free)
        uint64_t touched = 0;
        size_t len = 0;
        bool busy = false;
        char text[kPiece + 1];   // (and the line end put in where a longer line is cut)
    };
    static constexpr int kPieces = 16;

    void keep(std::unique_lock<std::mutex> &lock, const char *data, size_t n, bool may_wait);
    Piece *piece_of(std::unique_lock<std::mutex> &lock, uintptr_t who, bool take);
    void write_out(bool asked);
    bool write_all(const char *data, size_t n);

    Write write_ = nullptr;
    void *where_ = nullptr;

    std::mutex mutex_;                 // the text waiting: held for a copy, never for a write
    int wait_ms_ = 2000;
    uint64_t waits_ = 0;               // since the last write, and the longest of them
    double waited_ms_ = 0;
    char a_[kRoom], b_[kRoom];
    char *front_ = a_, *back_ = b_;    // front: filled by put(); back: the writing thread's, while it writes
    size_t fill_ = 0;
    bool full_ = false;                // nothing more is kept until the next write (so the note is at the place)
    uint64_t dropped_lines_ = 0, dropped_bytes_ = 0;   // since that write
    bool stopping_ = false;
    Piece pieces_[kPieces];            // (under mutex_)
    uint64_t touch_ = 0;

    std::mutex io_mutex_;              // one writer at a time: the thread, or a flush()
    Counts counts_;                    // (under io_mutex_)
    uint64_t refused_ = 0;             // to say at the next write
    long refused_why_ = 0;
    bool at_line_start_ = true;
    std::atomic<bool> tally_{ false };
    std::chrono::steady_clock::time_point tallied_{};

    std::thread thread_;
};

// The program's own (the console's log; elsewhere nothing is put in it).
LogSink &log_sink();
// All that was printed is where it goes: the C streams flushed, and on the console the sink. In place of
// fflush(stdout), which on the console no longer holds anything.
void log_flush();

} // namespace ts
