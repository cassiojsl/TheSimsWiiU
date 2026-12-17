// The log's writer under load, counted (core/log_sink.h, 2026-12-01).
//
//   log_test busy <file>     six threads printing in bursts through the sink, a slow place to write to that takes
//                            short and fails now and then: every line must be in the file once, whole, in order
//   log_test flood <file>    the same threads flat out, more than can wait, and the sink told not to make them
//                            wait: what is missing must be exactly what the sink's own lines say was not kept
//   log_test wait <file>     flat out again, the prints waiting for the writer as they do in the program:
//                            nothing may be missing
//   log_test refuse <file>   the place refuses three times on end, once: the bytes missing must be the bytes said
//   log_test old <file>      the busy threads through a MODEL of the C library's stream as the console's SDK builds
//                            it (no locks; the place moved as its fflush and its write move it): what that loses
//   log_test read <file>     any log of the program: NUL bytes, the tally lines against the file (TS_LOG_TALLY=1),
//                            the sink's notes of what was not kept, and blocks of lines repeated on end.
//                            Exit 0: whole, or nothing wrong found; 1: not whole; 3: repeats to look at, no tally
//
// Every line a thread prints is its number, the line's number and a text made from the two, so the reader of
// the file knows each line it should find and what it should say.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/log_keep.h"
#include "core/log_sink.h"

namespace {

uint32_t mix(uint32_t a, uint32_t b)
{
    uint32_t h = a * 0x9e3779b1u ^ (b + 0x7f4a7c15u) * 0x85ebca6bu;
    h ^= h >> 15;
    h *= 0xc2b2ae35u;
    h ^= h >> 13;
    return h;
}

// Thread t's line i, as it must be in the file. Most are short; one in 500 is over a kilobyte (the library hands
// a long printf over a kilobyte at a time), and `longer` lets a few be over the sink's own piece.
std::string line_of(int t, uint32_t i, bool longer = false)
{
    const uint32_t h = mix(uint32_t(t), i);
    uint32_t len = h % 120;
    if (h % 500 == 0)
        len = 1100 + (h >> 9) % 800;
    if (longer && h % 4000 == 1)
        len = 3000 + (h >> 9) % 6000;
    char head[32];
    std::snprintf(head, sizeof head, "t%02d %08u %04u ", t, i, len);
    std::string s = head;
    for (uint32_t k = 0; k < len; ++k)
        s += char('a' + mix(h, k) % 26);
    s += '\n';
    return s;
}

struct Rng {
    uint32_t s;
    uint32_t next() { return s = mix(s, 0x1234567u); }
};

// ---- the place written to: a file, slow, that takes short and fails now and then (never three times on end)
struct Place {
    FILE *file = nullptr;
    int slow_ms = 12;
    bool rough = true;        // short writes and single failures
    int refuse_at = -1;       // (the refuse test: three failures on end at this call)
    Rng rng{ 99 };
    int failed_on_end = 0;
    uint64_t calls = 0;
};

long place_write(void *where, const char *data, size_t n)
{
    Place &p = *static_cast<Place *>(where);
    ++p.calls;
    if (p.slow_ms)
        std::this_thread::sleep_for(std::chrono::milliseconds(p.slow_ms));
    if (p.refuse_at >= 0 && p.calls >= uint64_t(p.refuse_at) && p.calls < uint64_t(p.refuse_at) + 3)
        return -5;
    size_t take = n;
    if (p.rough) {
        const uint32_t r = p.rng.next();
        if (r % 50 == 0 && p.failed_on_end < 2) {
            ++p.failed_on_end;
            return r % 100 == 0 ? 0 : -1;
        }
        p.failed_on_end = 0;
        if (r % 5 == 1)
            take = 1 + (r >> 8) % n;
    }
    return long(std::fwrite(data, 1, take, p.file));
}

// ---- how a thread hands a line over: as the library does, to an unbuffered stream and to a buffered one
template <typename Put>
void hand_over(const std::string &s, uint32_t i, const Put &put)
{
    const size_t n = s.size();
    switch (i % 4) {
    case 1:   // puts(): the text, then the line end
        put(s.data(), n - 1);
        put("\n", 1);
        break;
    case 2: {   // a line printed in three parts
        const size_t a = n / 3, b = 2 * n / 3;
        if (a)
            put(s.data(), a);
        if (b > a)
            put(s.data() + a, b - a);
        put(s.data() + b, n - b);
        break;
    }
    default:   // printf: a kilobyte at a time
        for (size_t at = 0; at < n; at += 1024)
            put(s.data() + at, std::min<size_t>(1024, n - at));
    }
}

// ---- the model of the library's stream (newlib 4.6.0, __sfvwrite_r's buffered branch and __sflush_r's write
// branch, as read in the SDK's libc.a): one place in one buffer, moved by whoever is in the call, no lock. The
// place and the room are atomics here only so that the model is defined C++: each load and store is where the
// library's own are.
struct OldStream {
    static constexpr int kSize = 1 << 16;
    std::vector<char> buffer = std::vector<char>(kSize + (1 << 20));   // (and room past its end: the place can run past it)
    std::atomic<char *> p{ nullptr };
    std::atomic<int> w{ kSize };
    Place *place = nullptr;
    std::atomic<uint64_t> past_end{ 0 };

    OldStream() { p = buffer.data(); }
    long device(const char *data, int n)
    {
        if (n > kSize + (1 << 19))
            n = kSize + (1 << 19);
        std::vector<char> seen(data, data + n);   // (read when the call is made: the kindest reading for the old way)
        std::this_thread::sleep_for(std::chrono::milliseconds(place->slow_ms));
        return long(std::fwrite(seen.data(), 1, seen.size(), place->file));
    }
    void flush()
    {
        char *b = buffer.data();
        int n = int(p.load() - b);
        p.store(b);   // the place put back and the room given BEFORE the write, as the library does
        w.store(kSize);
        if (n > kSize)
            ++past_end;
        while (n > 0) {
            const long t = device(b, n);
            b += t;
            n -= int(t);
        }
    }
    void write(const char *data, size_t len)
    {
        char *const base = buffer.data();
        while (len) {
            const int room = w.load();
            char *at = p.load();
            if (at - base > kSize + (1 << 19))
                at = base + kSize;   // (the model's own guard)
            if (at > base && int(len) > room && room >= 0) {   // fill and flush
                std::memmove(at, data, size_t(room));
                p.store(p.load() + room);
                data += room;
                len -= size_t(room);
                flush();
            } else if (int(len) >= kSize) {
                device(data, kSize);
                data += kSize;
                len -= kSize;
            } else {   // fill and done: the copy, then the room and the place read again and moved
                std::memmove(at, data, len);
                w.store(w.load() - int(len));
                p.store(p.load() + len);
                len = 0;
            }
        }
    }
};

// ---- the file read back
struct Read {
    uint64_t bytes = 0, lines = 0, nuls = 0;
    uint64_t good = 0, missing = 0, repeated = 0, garbled = 0, out_of_order = 0;
    uint64_t tallies = 0, tallies_wrong = 0;
    uint64_t said_dropped_lines = 0, said_dropped_bytes = 0, said_refused_bytes = 0, said_waits = 0;
    uint64_t own_bytes = 0;      // the sink's own lines
    uint64_t repeated_blocks = 0, repeated_block_lines = 0;   // (any log: the same lines again right after)
    std::vector<uint64_t> repeated_at;                        // the first few: the line each starts at, from 1
    bool ends_whole = true;
};

std::vector<char> slurp(const char *path)
{
    std::vector<char> data;
    if (FILE *f = std::fopen(path, "rb")) {
        char buf[1 << 16];
        for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;)
            data.insert(data.end(), buf, buf + n);
        std::fclose(f);
    }
    return data;
}

// `threads` x `count` lines expected (0 threads: any log, only what can be said without knowing its lines).
Read read_back(const char *path, int threads, uint32_t count, bool longer)
{
    Read r;
    const std::vector<char> data = slurp(path);
    r.bytes = data.size();
    for (char c : data)
        r.nuls += c == 0;
    r.ends_whole = data.empty() || data.back() == '\n';
    std::vector<std::vector<uint8_t>> seen(size_t(threads), std::vector<uint8_t>(count, 0));
    std::vector<int64_t> last(size_t(threads), -1);
    std::vector<std::pair<size_t, size_t>> spans;   // each line's start and length (without its end)
    for (size_t at = 0; at < data.size();) {
        const char *nl = static_cast<const char *>(std::memchr(data.data() + at, '\n', data.size() - at));
        const size_t end = nl ? size_t(nl - data.data()) : data.size();
        spans.push_back({ at, end - at });
        const std::string line(data.data() + at, end - at);
        if (line.rfind("log: ", 0) == 0) {
            unsigned long long a = 0, b = 0;
            r.own_bytes += line.size() + 1;
            if (std::sscanf(line.c_str(), "log: %llu lines, %llu bytes above this line", &a, &b) == 2 && line.find("above this line") != std::string::npos) {
                ++r.tallies;
                if (a != r.lines || b != at)
                    ++r.tallies_wrong;
            } else if (std::sscanf(line.c_str(), "log: %llu lines (%llu bytes) not kept here", &a, &b) == 2) {
                r.said_dropped_lines += a;
                r.said_dropped_bytes += b;
            } else if (line.find("bytes not written here") != std::string::npos && std::sscanf(line.c_str(), "log: %llu", &a) == 1) {
                r.said_refused_bytes += a;
            } else if (line.find("prints above this line waited") != std::string::npos && std::sscanf(line.c_str(), "log: %llu", &a) == 1) {
                r.said_waits += a;
            }
        } else if (threads) {
            int t = -1;
            unsigned i = 0, len = 0;
            if (std::sscanf(line.c_str(), "t%2d %8u %4u ", &t, &i, &len) == 3 && t >= 0 && t < threads && i < count && line + "\n" == line_of(t, i, longer)) {
                if (seen[size_t(t)][i]++)
                    ++r.repeated;
                else
                    ++r.good;
                if (int64_t(i) <= last[size_t(t)])
                    ++r.out_of_order;
                last[size_t(t)] = std::max<int64_t>(last[size_t(t)], i);
            } else {
                ++r.garbled;
            }
        }
        ++r.lines;
        at = end + 1;
    }
    for (int t = 0; t < threads; ++t)
        for (uint32_t i = 0; i < count; ++i)
            r.missing += seen[size_t(t)][i] == 0;
    // Blocks repeated on end: lines k..k+m-1 the same as the m lines before them (m from 2 to 12), the lines
    // not empty. (A measuring log's lines carry their own numbers, so honest repeats of two lines are rare.)
    auto same = [&](size_t a, size_t b) {
        return spans[a].second == spans[b].second && spans[a].second > 0 && std::memcmp(data.data() + spans[a].first, data.data() + spans[b].first, spans[a].second) == 0;
    };
    for (size_t k = 2; k < spans.size();) {
        size_t found = 0;
        for (size_t m = 2; m <= 12 && !found; ++m) {
            if (k < m || k + m > spans.size())
                continue;
            bool all = true;
            for (size_t j = 0; j < m && all; ++j)
                all = same(k + j, k - m + j);
            if (all)
                found = m;
        }
        if (found) {
            ++r.repeated_blocks;
            if (r.repeated_at.size() < 8)
                r.repeated_at.push_back(k + 1);
            r.repeated_block_lines += found;
            k += found;
        } else {
            ++k;
        }
    }
    return r;
}

void say(const Read &r, bool known)
{
    std::printf("  the file: %llu bytes, %llu lines, %llu NUL bytes, %s\n", (unsigned long long)r.bytes, (unsigned long long)r.lines, (unsigned long long)r.nuls,
                r.ends_whole ? "ends at a line's end" : "ENDS MID-LINE");
    if (known)
        std::printf("  the lines printed: %llu there once, %llu missing, %llu repeated, %llu garbled, %llu out of their thread's order\n", (unsigned long long)r.good,
                    (unsigned long long)r.missing, (unsigned long long)r.repeated, (unsigned long long)r.garbled, (unsigned long long)r.out_of_order);
    std::printf("  the sink's own lines: %llu tallies (%llu disagree with the file); said not kept: %llu lines, %llu bytes; said not written: %llu bytes; said to have waited: %llu prints\n",
                (unsigned long long)r.tallies, (unsigned long long)r.tallies_wrong, (unsigned long long)r.said_dropped_lines, (unsigned long long)r.said_dropped_bytes,
                (unsigned long long)r.said_refused_bytes, (unsigned long long)r.said_waits);
    std::printf("  blocks of 2 to 12 lines repeated on end: %llu (%llu lines)\n", (unsigned long long)r.repeated_blocks, (unsigned long long)r.repeated_block_lines);
}

// The threads: `count` lines each, in bursts with rests between (or flat out), a flush asked for now and then
// as the program's own notes do.
template <typename Put, typename Flush>
double run_threads(int threads, uint32_t count, bool rests, bool longer, const Put &put, const Flush &flush)
{
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<std::thread> pool;
    for (int t = 0; t < threads; ++t)
        pool.emplace_back([=, &put, &flush] {
            Rng rng{ uint32_t(1000 + t) };
            uint32_t burst = 0;
            for (uint32_t i = 0; i < count; ++i) {
                hand_over(line_of(t, i, longer), i, put);
                if (rng.next() % 300 == 0)
                    flush();
                if (rests && burst-- == 0) {
                    burst = 10 + rng.next() % 50;
                    std::this_thread::sleep_for(std::chrono::milliseconds(2 + rng.next() % 10));
                }
            }
        });
    for (std::thread &th : pool)
        th.join();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

} // namespace

int main(int argc, char **argv)
{
    // log_test keep <log file> <logs folder> <cap> [old]: the start's keeping of the last session's log
    // (core/log_keep.h), run once on real files; prints what it would say in the new log.
    if (argc >= 5 && std::string(argv[1]) == "keep") {
        for (const std::string &line : ts::keep_last_log(argv[2], argv[3], std::atoi(argv[4]), argc > 5 && std::string(argv[5]) == "old"))
            std::printf("%s\n", line.c_str());
        return 0;
    }
    if (argc < 3) {
        std::printf("log_test busy|wait|flood|refuse|old|read <file> [threads] [lines a thread]\n");
        return 2;
    }
    const std::string mode = argv[1];
    const char *path = argv[2];
    const int threads = argc > 3 ? std::atoi(argv[3]) : 6;
    const uint32_t count = argc > 4 ? uint32_t(std::atoi(argv[4])) : 40000;

    if (mode == "read") {
        const Read r = read_back(path, 0, 0, false);
        say(r, false);
        // What is certain: NUL bytes, and a tally that the file does not bear out. Lines repeated on end are
        // only a place to look (a command sent twice prints the same two lines twice): with tallies that all
        // agree they are the program's own, without tallies nothing settles it.
        if (!r.repeated_at.empty()) {
            std::printf("  the repeats start at lines:");
            for (uint64_t at : r.repeated_at)
                std::printf(" %llu", (unsigned long long)at);
            std::printf("%s", r.repeated_blocks > r.repeated_at.size() ? " ..." : "");
            std::printf("\n");
        }
        const bool broken = r.nuls || r.tallies_wrong;
        const bool unsure = !broken && r.repeated_blocks && !r.tallies;
        std::printf("%s", broken   ? "NOT WHOLE: the file is not what was written"
                          : unsure ? "TO LOOK AT: lines repeated on end, and no tally lines to say whether the program printed them twice"
                          : r.tallies ? "whole: every tally agrees with the file"
                                      : "nothing wrong found (no tally lines: TS_LOG_TALLY=1 gives the count to check against)");
        std::printf("\n");
        return broken ? 1 : unsure ? 3 : 0;
    }

    Place place;
    place.file = std::fopen(path, "wb");
    if (!place.file) {
        std::printf("cannot write %s\n", path);
        return 2;
    }
    std::setvbuf(place.file, nullptr, _IONBF, 0);

    if (mode == "old") {
        place.rough = false;
        OldStream old;
        old.place = &place;
        std::atomic<bool> done{ false };
        std::thread flusher([&] {
            while (!done) {
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                old.flush();
            }
        });
        const double s = run_threads(threads, count, true, false, [&](const char *d, size_t n) { old.write(d, n); }, [&] { old.flush(); });
        done = true;
        flusher.join();
        old.flush();
        std::fclose(place.file);
        std::printf("the old way (a model of the library's unlocked stream): %d threads x %u lines in %.1f s (%.0f lines/s)\n", threads, count, s, threads * count / s);
        const Read r = read_back(path, threads, count, false);
        say(r, true);
        std::printf("  flushes that found the place past the buffer's end: %llu\n", (unsigned long long)old.past_end.load());
        return 0;
    }

    ts::LogSink sink;
    sink.open(place_write, &place);
    sink.set_tally(true);
    const auto put = [&](const char *d, size_t n) { sink.put(d, n); };
    const auto flush = [&] { sink.flush(); };
    bool ok = false;
    if (mode == "busy" || mode == "wait") {
        sink.start();
        const double s = run_threads(threads, count, mode == "busy", true, put, flush);
        sink.stop();
        std::fclose(place.file);
        const ts::LogSink::Counts c = sink.counts();
        std::printf("%s: %d threads x %u lines in %.1f s (%.0f lines/s); %llu writes to the place, %llu short, %llu failed\n", mode.c_str(), threads, count, s, threads * count / s,
                    (unsigned long long)place.calls, (unsigned long long)c.short_writes, (unsigned long long)c.failed_writes);
        const Read r = read_back(path, threads, count, true);
        say(r, true);
        // A line over the sink's piece is cut into lines of the piece's length: those are the only lines that may
        // be missing as printed, and the only garbled ones are their parts, counted here; the bytes must add up.
        uint64_t over = 0, parts = 0, printed = 0;
        for (int t = 0; t < threads; ++t)
            for (uint32_t i = 0; i < count; ++i) {
                const size_t size = line_of(t, i, true).size();
                printed += size;
                if (size > ts::LogSink::kPiece) {
                    ++over;
                    parts += (size + ts::LogSink::kPiece - 1) / ts::LogSink::kPiece;
                }
            }
        const uint64_t expected = printed + (parts - over) + r.own_bytes;   // (a line end put in at each cut)
        std::printf("  lines over the sink's piece (%zu bytes): %llu printed, to be cut into %llu; the file should be %llu bytes: %s\n", ts::LogSink::kPiece,
                    (unsigned long long)over, (unsigned long long)parts, (unsigned long long)expected, expected == r.bytes ? "it is" : "IT IS NOT");
        ok = r.nuls == 0 && r.repeated == 0 && r.out_of_order == 0 && r.missing == over && r.garbled == parts && r.tallies > 0 && r.tallies_wrong == 0 &&
             r.said_dropped_lines == 0 && r.said_refused_bytes == 0 && r.repeated_blocks == 0 && r.ends_whole && c.bytes_out == r.bytes && expected == r.bytes &&
             uint64_t(threads) * count - over == r.good;
    } else if (mode == "flood") {
        sink.set_wait_ms(0);
        sink.start();
        const double s = run_threads(threads, count, false, false, put, flush);
        sink.stop();
        std::fclose(place.file);
        const ts::LogSink::Counts c = sink.counts();
        std::printf("flood: %d threads x %u lines in %.1f s (%.0f lines/s); %llu writes to the place\n", threads, count, s, threads * count / s, (unsigned long long)place.calls);
        const Read r = read_back(path, threads, count, false);
        say(r, true);
        ok = r.nuls == 0 && r.repeated == 0 && r.out_of_order == 0 && r.garbled == 0 && r.tallies_wrong == 0 && r.missing == r.said_dropped_lines &&
             r.missing == c.lines_dropped && r.repeated_blocks == 0 && r.ends_whole && c.bytes_out == r.bytes;
        std::printf("  missing %llu, said not kept %llu: %s\n", (unsigned long long)r.missing, (unsigned long long)r.said_dropped_lines,
                    r.missing == r.said_dropped_lines ? "the same" : "NOT THE SAME");
    } else if (mode == "refuse") {
        place.rough = false;
        place.slow_ms = 0;
        place.refuse_at = 5;
        uint64_t printed = 0;
        for (uint32_t i = 0; i < 2000; ++i) {
            const std::string s = line_of(0, i);
            printed += s.size();
            sink.put(s.data(), s.size());
            if (i % 100 == 99)
                sink.flush();
        }
        sink.flush();
        std::fclose(place.file);
        const Read r = read_back(path, 1, 2000, false);
        say(r, true);
        const uint64_t there = r.bytes - r.own_bytes;
        std::printf("  printed %llu bytes; in the file %llu of them; said not written %llu: %s\n", (unsigned long long)printed, (unsigned long long)there,
                    (unsigned long long)r.said_refused_bytes, printed == there + r.said_refused_bytes ? "adds up" : "DOES NOT ADD UP");
        ok = r.nuls == 0 && r.repeated == 0 && r.said_refused_bytes > 0 && printed == there + r.said_refused_bytes && r.tallies_wrong == 0;
    } else {
        std::printf("unknown: %s\n", mode.c_str());
        return 2;
    }
    std::printf("%s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
