#include "core/env.h"
#include "core/memory_kind.h"
#include "files/install.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include <filesystem>
#include <fstream>
#include <functional>
#if defined(__vita__)
#include <psp2/io/dirent.h>
#include <psp2/io/stat.h>
#endif
#if defined(__WIIU__)
#include <coreinit/filesystem.h>
#endif

#include "core/strings.h"
#include "files/far.h"

#include <atomic>
#include <chrono>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <tuple>
#include <cstdio>
#include <cstdlib>

namespace fs = std::filesystem;

namespace ts {

namespace {
std::atomic<uint64_t> g_reads{ 0 }, g_bytes{ 0 }, g_ahead{ 0 };
std::mutex g_ahead_mutex;
std::map<std::tuple<std::string, uint64_t, uint32_t>, std::vector<uint8_t>> g_ahead_store;
std::deque<std::tuple<std::string, uint64_t, uint32_t>> g_ahead_order;   // oldest first
size_t g_ahead_from = 0;     // where the search for one to let go last stood (offer_read_ahead): all before it kept or blank
size_t g_ahead_blanks = 0;   // entries of the queue blanked where they were (an empty path), not at its front
size_t g_ahead_bytes = 0;
std::set<std::tuple<std::string, uint64_t, uint32_t>> g_ahead_kept;   // spared by drop_read_ahead (the game's own requests)
bool g_noting = false;
std::vector<FileRef> g_noted;
std::set<std::tuple<std::string, uint64_t, uint32_t>> g_noted_seen;
// The archives read last, kept open: opening a file on the Vita's card takes several
// milliseconds, and a tick reading two or three small animations from the archives (each
// opened afresh) was a 20-40 ms hitch. Most recent first; the read is done under the lock.
std::mutex g_open_mutex;
std::deque<std::pair<std::string, std::unique_ptr<std::ifstream>>> g_open;
constexpr size_t kKeptOpen = 8;
}

IoStats io_stats()
{
    return IoStats{ g_reads.load(), g_bytes.load(), g_ahead.load() };
}

bool offer_read_ahead(const FileRef &ref, std::vector<uint8_t> bytes, size_t limit, bool keep_at_drop)
{
    std::lock_guard<std::mutex> lock(g_ahead_mutex);
    if (bytes.size() != ref.size || bytes.size() > limit)
        return false;
    const auto key = std::make_tuple(ref.path, ref.offset, ref.size);
    if (keep_at_drop)
        g_ahead_kept.insert(key);
    if (g_ahead_store.count(key))
        return true;
    // The oldest make room, the lot's read-ahead before the game's own requests (kept): those are a
    // few small files the code will play soon, and the lot's 3.7 MB arriving after them in a 4 MB store
    // pushed them out, so John's TV laugh, read ahead 15 s before, waited the whole 12 ticks anyway
    // (2026-11-07). TS_AHEAD_EVICT_OLD=1: the oldest whatever it is, as before.
    static const bool evict_old = std::getenv("TS_AHEAD_EVICT_OLD") != nullptr;
    // Which one goes is found without walking the queue. Every pass used to start at the front and step over
    // every entry the game's own code had asked for, a lookup in the kept set each (keys whose paths share forty
    // characters), and then take its victim out of the middle of the queue; the kept ones never leave before the
    // drop a minute in, so a crowded scene opening paid (reads arriving) x (files its Sims had asked for), about
    // 154 ms a second on the handheld (the 30 fps notes, 2026-11-30). Now the place the walk last reached is kept
    // (g_ahead_from): everything before it is kept or already gone, and stays so until the next drop, since the
    // kept set only grows between drops; a victim in the middle is blanked where it is, not closed up, the blanks
    // let go at the front as they reach it and all together once they outnumber the rest. The same victims in
    // the same order as the walk's, each entry looked up once and not once a pass.
    // TS_AHEAD_WALK_OLD=1: the walk from the front and the queue closed up, as before.
    static const bool walk_old = std::getenv("TS_AHEAD_WALK_OLD") != nullptr;
    auto blank = [](const std::tuple<std::string, uint64_t, uint32_t> &k) { return std::get<0>(k).empty(); };
    auto drop_front = [&] {
        g_ahead_order.pop_front();
        if (g_ahead_from > 0)
            g_ahead_from--;
    };
    while (g_ahead_bytes + bytes.size() > limit) {
        while (!g_ahead_order.empty() && blank(g_ahead_order.front())) {   // (blanks reaching the front)
            drop_front();
            g_ahead_blanks--;
        }
        if (g_ahead_order.empty())
            break;
        std::tuple<std::string, uint64_t, uint32_t> gone;
        if (walk_old) {
            auto victim = g_ahead_order.begin();
            if (!evict_old)
                while (victim != g_ahead_order.end() && g_ahead_kept.count(*victim))
                    ++victim;
            if (victim == g_ahead_order.end())   // (only kept ones left: the oldest of them)
                victim = g_ahead_order.begin();
            gone = std::move(*victim);
            g_ahead_order.erase(victim);
        } else {
            if (!evict_old)
                while (g_ahead_from < g_ahead_order.size() &&
                       (blank(g_ahead_order[g_ahead_from]) || g_ahead_kept.count(g_ahead_order[g_ahead_from])))
                    g_ahead_from++;
            // (only kept ones left, or the oldest whatever it is: the front, which is no blank)
            const size_t at = !evict_old && g_ahead_from < g_ahead_order.size() ? g_ahead_from : 0;
            gone = std::move(g_ahead_order[at]);
            if (at == 0) {
                drop_front();
            } else {
                std::get<0>(g_ahead_order[at]).clear();   // (a blank, in case the move left something)
                g_ahead_blanks++;
            }
            if (g_ahead_blanks > 64 && g_ahead_blanks * 2 > g_ahead_order.size()) {   // more blanks than entries: closed up once
                std::deque<std::tuple<std::string, uint64_t, uint32_t>> closed;
                size_t from = 0;
                for (size_t i = 0; i < g_ahead_order.size(); i++) {
                    if (blank(g_ahead_order[i]))
                        continue;
                    if (i < g_ahead_from)
                        from++;
                    closed.push_back(std::move(g_ahead_order[i]));
                }
                g_ahead_order = std::move(closed);
                g_ahead_from = from;
                g_ahead_blanks = 0;
            }
        }
        auto it = g_ahead_store.find(gone);
        if (it != g_ahead_store.end()) {
            g_ahead_bytes -= it->second.size();
            g_ahead_store.erase(it);
        }
    }
    g_ahead_bytes += bytes.size();
    g_ahead_store[key] = std::move(bytes);
    g_ahead_order.push_back(key);
    return true;
}

void drop_read_ahead(bool spare_kept)
{
    // `spare_kept`: all but what the game's code asked for itself (offered keep_at_drop): the
    // animations a new object or interaction will play went with the lot's unused read-ahead a
    // minute in, and the genie waited the whole 12 ticks for his cast after all (2026-11-07).
    std::lock_guard<std::mutex> lock(g_ahead_mutex);
    std::deque<std::tuple<std::string, uint64_t, uint32_t>> order;
    for (const auto &key : g_ahead_order) {
        auto it = g_ahead_store.find(key);
        if (it == g_ahead_store.end())
            continue;
        if (spare_kept && g_ahead_kept.count(key)) {
            order.push_back(key);
            continue;
        }
        g_ahead_bytes -= it->second.size();
        g_ahead_store.erase(it);
    }
    g_ahead_order = std::move(order);   // (its blanks, which are in no store, went with the stale ones above)
    g_ahead_from = 0;                   // (what was kept is kept no longer: the search starts over)
    g_ahead_blanks = 0;
    g_ahead_kept.clear();   // (spared once: a drop after this one takes them too, if still unused)
}

size_t read_ahead_bytes()
{
    std::lock_guard<std::mutex> lock(g_ahead_mutex);
    return g_ahead_bytes;
}

bool read_ahead_has(const FileRef &ref)
{
    std::lock_guard<std::mutex> lock(g_ahead_mutex);
    return g_ahead_store.count(std::make_tuple(ref.path, ref.offset, ref.size)) != 0;
}

size_t noted_reads_count()
{
    std::lock_guard<std::mutex> lock(g_ahead_mutex);
    return g_noted.size();
}

std::vector<FileRef> noted_reads_from(size_t index)
{
    std::lock_guard<std::mutex> lock(g_ahead_mutex);
    return index < g_noted.size() ? std::vector<FileRef>(g_noted.begin() + std::ptrdiff_t(index), g_noted.end())
                                  : std::vector<FileRef>();
}

void start_noting_reads()
{
    std::lock_guard<std::mutex> lock(g_ahead_mutex);
    g_noting = true;
    g_noted.clear();
    g_noted_seen.clear();
}

std::vector<FileRef> noted_reads()
{
    std::lock_guard<std::mutex> lock(g_ahead_mutex);
    return g_noted;
}

std::mutex &card_mutex()
{
    return g_open_mutex;
}

bool read_file(const std::string &path, std::vector<uint8_t> &out)
{
    std::lock_guard<std::mutex> card(card_mutex());   // (one thread on the card at a time: the Vita's fd layer, 2026-11-05)
    std::ifstream f(fs::u8path(path), std::ios::binary | std::ios::ate);
    if (!f)
        return false;
    out.resize(size_t(f.tellg()));
    g_reads++;
    g_bytes += out.size();
    if (out.size() >= (size_t(1) << 20) && std::getenv("TS_BIG_READ_LOG"))   // debug: a whole file of 1 MB or more read
        std::printf("big read: %s, %zu KB\n", path.c_str(), out.size() / 1024);
    f.seekg(0);
    return bool(f.read(reinterpret_cast<char *>(out.data()), std::streamsize(out.size())));
}

bool read_iff_chunks(const std::string &path, const std::vector<std::string> &types, std::vector<uint8_t> &out)
{
    std::lock_guard<std::mutex> card(card_mutex());   // (one thread on the card at a time: the Vita's fd layer, 2026-11-05)
    std::ifstream f(fs::u8path(path), std::ios::binary | std::ios::ate);
    if (!f)
        return false;
    const uint64_t size = uint64_t(f.tellg());
    constexpr size_t kHeader = 64, kChunkHeader = 76;
    if (size < kHeader)
        return false;
    out.assign(kHeader, 0);
    f.seekg(0);
    if (!f.read(reinterpret_cast<char *>(out.data()), kHeader))
        return false;
    g_reads++;
    uint64_t at = kHeader;
    uint8_t head[kChunkHeader];
    const size_t named = size_t(std::count_if(types.begin(), types.end(), [](const std::string &t) { return t.size() > 4; }));
    size_t named_found = 0;
    while (at + kChunkHeader <= size) {
        f.seekg(std::streamoff(at));
        if (!f.read(reinterpret_cast<char *>(head), kChunkHeader))
            break;
        const uint32_t total = uint32_t(head[4]) << 24 | uint32_t(head[5]) << 16 | uint32_t(head[6]) << 8 | head[7];
        if (total < kChunkHeader || at + total > size)
            break;   // (parse_iff says what's wrong, from what's kept)
        // "TYPE" any of that type, "TYPE id" that one only; once every one named by id is in, done.
        const std::string type(reinterpret_cast<const char *>(head), 4);
        const unsigned id = unsigned(head[8]) << 8 | head[9];
        const std::string with_id = type + " " + std::to_string(id);
        if (std::find(types.begin(), types.end(), type) != types.end() ||
            std::find(types.begin(), types.end(), with_id) != types.end()) {
            const size_t from = out.size();
            out.resize(from + total);
            std::memcpy(out.data() + from, head, kChunkHeader);
            if (!f.read(reinterpret_cast<char *>(out.data() + from + kChunkHeader), std::streamsize(total - kChunkHeader)))
                return false;
            if (std::find(types.begin(), types.end(), with_id) != types.end() && ++named_found == named)
                break;
        }
        at += total;
    }
    g_bytes += out.size();
    return true;
}

bool read_ref(const FileRef &ref, std::vector<uint8_t> &out)
{
    {
        std::lock_guard<std::mutex> lock(g_ahead_mutex);
        const auto key = std::make_tuple(ref.path, ref.offset, ref.size);
        auto it = g_ahead_store.find(key);
        if (it != g_ahead_store.end()) {   // read ahead: no disk
            // A kept kind (a file's bytes) takes a copy: the reader's block was placed among the
            // churn, and moved into a file it would pin the churn's end for the lot's life.
            const size_t taken = it->second.size();
            if (mem_kind_kept(current_mem_kind()))
                out.assign(it->second.begin(), it->second.end());
            else
                out = std::move(it->second);
            g_ahead_bytes -= taken;
            g_ahead_store.erase(it);   // (its place in the order is skipped when reached)
            g_ahead++;
            return true;
        }
        if (g_noting && g_noted_seen.insert(key).second)
            g_noted.push_back(ref);
    }
    return read_ref_direct(ref, out);
}

bool read_ref_direct(const FileRef &ref, std::vector<uint8_t> &out)
{
    if (g_install_tick)
        g_install_tick();
    std::lock_guard<std::mutex> lock(g_open_mutex);
    auto it = std::find_if(g_open.begin(), g_open.end(), [&](const auto &o) { return o.first == ref.path; });
    if (it == g_open.end()) {
        auto f = std::make_unique<std::ifstream>(fs::u8path(ref.path), std::ios::binary);
        if (!*f)
            return false;
        g_open.emplace_front(ref.path, std::move(f));
        if (g_open.size() > kKeptOpen)
            g_open.pop_back();
    } else if (it != g_open.begin()) {
        auto kept = std::move(*it);
        g_open.erase(it);
        g_open.push_front(std::move(kept));
    }
    std::ifstream &f = *g_open.front().second;
    f.clear();
    out.resize(ref.size);
    g_reads++;
    g_bytes += ref.size;
#if !defined(__vita__)
    // TS_CARD_MS="1,160": debug, the PC's disc as slow as a memory card: each read takes that many
    // milliseconds, and as many more for each megabyte (the second number), with the card held as the read
    // holds it. For measuring on the PC who waits behind whom (tools/suit_test.cpp, its "pose" mode).
    static const char *const slow = std::getenv("TS_CARD_MS");
    if (slow) {
        static const double each = std::atof(slow), a_mb = std::strchr(slow, ',') ? std::atof(std::strchr(slow, ',') + 1) : 0;
        const auto until = std::chrono::steady_clock::now() +
                           std::chrono::duration<double, std::milli>(each + a_mb * double(ref.size) / 1048576.0);
        while (std::chrono::steady_clock::now() < until) {
        }
    }
#endif
    static const bool log = TS_ENV("TS_IO_LOG") != nullptr;   // debug: every read
    if (log)
        std::printf("    read %s @%llu (%u bytes)\n", ref.path.c_str(), (unsigned long long)ref.offset, unsigned(ref.size));
    f.seekg(std::streamoff(ref.offset));
    return bool(f.read(reinterpret_cast<char *>(out.data()), ref.size));
}

bool is_iff_name(const std::string &name)
{
    std::string n = fold_path(name);
    for (const char *ext : { ".iff", ".spf", ".wll", ".flr" })
        if (n.size() > 4 && n.compare(n.size() - 4, 4, ext) == 0)
            return true;
    return false;
}

bool is_character_name(const std::string &name)
{
    std::string n = fold_path(name);
    // Character files, and the sounds: samples and the HIT tables that name them.
    for (const char *ext : { ".cmx", ".bcf", ".skn", ".bmf", ".cfp", ".bmp", ".wav", ".hot", ".hsm", ".hit", ".xa" }) {
        const size_t len = std::strlen(ext);
        if (n.size() > len && n.compare(n.size() - len, len, ext) == 0)
            return true;
    }
    return false;
}

void (*g_install_tick)() = nullptr;
float g_install_fraction = 0;

namespace {

// Reads a file through a window of kWindow bytes: a read beyond the window moves it there, and a short
// skip is read through rather than seeked (a seek on a memory card costs more than reading past a few
// kilobytes).
class WindowReader {
public:
    static constexpr size_t kWindow = 256 * 1024;
    explicit WindowReader(const std::string &path) : f_(std::fopen(path.c_str(), "rb")), buf_(kWindow) {}
    ~WindowReader() { if (f_) std::fclose(f_); }
    bool ok() const { return f_ != nullptr; }
    uint64_t bytes() const { return bytes_; }
    bool read(uint64_t pos, uint8_t *out, size_t n)
    {
        while (n) {
            if (pos < start_ || pos >= start_ + have_) {
                if (std::fseek(f_, long(pos), SEEK_SET) != 0)
                    return false;
                start_ = pos;
                have_ = std::fread(buf_.data(), 1, buf_.size(), f_);
                bytes_ += have_;
                if (!have_)
                    return false;
            }
            const size_t at = size_t(pos - start_), take = std::min(n, have_ - at);
            std::memcpy(out, buf_.data() + at, take);
            out += take, pos += take, n -= take;
        }
        return true;
    }
private:
    std::FILE *f_;
    std::vector<uint8_t> buf_;
    uint64_t start_ = 0;
    size_t have_ = 0;
    uint64_t bytes_ = 0;
};

// The IFF at [base, base+size) of `r`, made of its wanted chunks alone (their headers as they were).
bool read_wanted_chunks(WindowReader &r, uint64_t base, uint32_t size, const InstallVisitor &v, std::vector<uint8_t> &out)
{
    constexpr size_t kHead = 64, kChunkHead = 76;
    if (size < kHead)
        return false;
    out.resize(kHead);
    if (!r.read(base, out.data(), kHead))
        return false;
    std::memset(out.data() + 60, 0, 4);   // (no resource map: it would point into the whole file)
    uint64_t at = kHead;
    uint8_t head[kChunkHead];
    while (at + kChunkHead <= size) {
        if (!r.read(base + at, head, kChunkHead))
            return false;
        const uint32_t total = uint32_t(head[4]) << 24 | uint32_t(head[5]) << 16 | uint32_t(head[6]) << 8 | head[7];
        if (total < kChunkHead || total > size - at)
            break;   // (parse_iff says what is wrong, if it is wrong)
        char type[5] = { char(head[0]), char(head[1]), char(head[2]), char(head[3]), 0 };
        if (v.wanted(type)) {
            const size_t o = out.size();
            out.resize(o + total);
            std::memcpy(out.data() + o, head, kChunkHead);
            if (!r.read(base + at + kChunkHead, out.data() + o + kChunkHead, total - kChunkHead))
                return false;
        }
        at += total;
    }
    return true;
}

} // namespace

// Every regular file under `root`, depth first in the directory's own order (as
// recursive_directory_iterator gives them), with its size.
struct ListedFile {
    std::string path, rel;
    uint64_t size;
};

#if defined(__WIIU__)
// The Wii U: the system's FSReadDir gives each entry's size and kind with its name, where the C
// library's readdir drops them and costs a stat for each file on the card (a slow call there).
// The list is kept, so the signature and the walk that follows read the card's folders once.
std::vector<ListedFile> list_install(const std::string &root)
{
    static std::string listed_root;
    static std::vector<ListedFile> listed;
    if (listed_root == root && !listed.empty())
        return listed;
    static FSClient client;
    static FSCmdBlock block;
    static bool ready = false;
    if (!ready) {
        FSInit();
        FSAddClient(&client, FS_ERROR_FLAG_ALL);
        FSInitCmdBlock(&block);
        ready = true;
    }
    std::vector<ListedFile> out;
    const std::string sys = root.compare(0, 3, "fs:") == 0 ? root.substr(3) : root;
    std::function<void(const std::string &, const std::string &)> walk = [&](const std::string &dir, const std::string &rel) {
        FSDirectoryHandle h;
        if (FSOpenDir(&client, &block, (sys + (rel.empty() ? "" : "/" + rel)).c_str(), &h, FS_ERROR_FLAG_ALL) != FS_STATUS_OK)
            return;
        FSDirectoryEntry e;
        while (FSReadDir(&client, &block, h, &e, FS_ERROR_FLAG_ALL) == FS_STATUS_OK) {
            if (g_install_tick)
                g_install_tick();
            const std::string name = e.name;
            if (name == "." || name == "..")
                continue;
            const std::string sub = rel.empty() ? name : rel + "/" + name;
            if (e.info.flags & FS_STAT_DIRECTORY)
                walk(dir + "/" + name, sub);
            else
                out.push_back({ dir + "/" + name, sub, e.info.size });
        }
        FSCloseDir(&client, &block, h, FS_ERROR_FLAG_ALL);
    };
    std::string top = root;
    while (top.size() > 1 && top.back() == '/')
        top.pop_back();
    walk(top, "");
    listed_root = root;
    listed = out;
    return out;
}
#else
std::vector<ListedFile> list_install(const std::string &root)
{
    std::vector<ListedFile> out;
    fs::path base = fs::u8path(root);
    std::error_code ec;
    for (fs::recursive_directory_iterator it(base, fs::directory_options::follow_directory_symlink, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::directory_entry &de = *it;
        if (g_install_tick)
            g_install_tick();
        std::error_code e;
        if (!de.is_regular_file(e))
            continue;
        out.push_back({ de.path().u8string(), de.path().lexically_relative(base).generic_u8string(), uint64_t(de.file_size(e)) });
    }
    return out;
}
#endif

int walk_install(const std::string &root, const InstallVisitor &v)
{
    int archives = 0;
    std::vector<uint8_t> buf;
    // (list_install: lexical paths and error codes only: the Vita's C library may lack realpath, and an
    // exception there would end the program.)
    const std::vector<ListedFile> listed = list_install(root);
    size_t done = 0;
    for (const ListedFile &lf : listed) {
        g_install_fraction = 0.75f * float(done++) / float(listed.size());
        const std::string &rel = lf.rel;
        std::string ext = fold_path(fs::u8path(lf.rel).extension().u8string());
        if (ext == ".far") {
            // Only the manifest and the IFF entries are read: most of the
            // bytes in the big archives are sounds.
            FarArchive far;
            std::string err;
            if (!read_far_manifest(lf.path, far, err)) {
                v.error(rel, err);
                continue;
            }
            archives++;
            std::ifstream f(fs::u8path(lf.path), std::ios::binary);
            std::unique_ptr<WindowReader> wr;
            if (v.wanted)
                wr = std::make_unique<WindowReader>(lf.path);
            for (const FarEntry &e : far.entries) {
                if (g_install_tick)
                    g_install_tick();
                FileRef ref{ lf.path, e.offset, e.size };
                if (v.other && is_character_name(e.name)) {
                    v.other(rel + ":" + e.name, ref);
                    continue;
                }
                if (!is_iff_name(e.name))
                    continue;
                if (wr) {
                    if (!wr->ok() || !read_wanted_chunks(*wr, e.offset, e.size, v, buf)) {
                        v.error(rel + ":" + e.name, "can't read entry");
                        continue;
                    }
                    v.iff({ rel + ":" + e.name, ref, buf.data(), buf.size() });
                    continue;
                }
                buf.resize(e.size);
                f.seekg(std::streamoff(e.offset));
                if (!f.read(reinterpret_cast<char *>(buf.data()), e.size)) {
                    f.clear();
                    v.error(rel + ":" + e.name, "can't read entry");
                    continue;
                }
                v.iff({ rel + ":" + e.name, ref, buf.data(), buf.size() });
            }
        } else if (is_iff_name(rel) && v.wanted) {
            const uint32_t size = uint32_t(lf.size);
            WindowReader wr(lf.path);
            if (!wr.ok() || !read_wanted_chunks(wr, 0, size, v, buf)) {
                v.error(rel, "can't read file");
                continue;
            }
            v.iff({ rel, { lf.path, 0, size }, buf.data(), buf.size() });
        } else if (is_iff_name(rel)) {
            if (!read_file(lf.path, buf)) {
                v.error(rel, "can't read file");
                continue;
            }
            v.iff({ rel, { lf.path, 0, uint32_t(buf.size()) }, buf.data(), buf.size() });
        } else if (v.other && is_character_name(rel)) {
            v.other(rel, { lf.path, 0, uint32_t(lf.size) });
        }
    }
    return archives;
}

std::vector<std::string> list_folder(const std::string &dir)
{
    std::vector<std::string> out;
#if defined(__vita__)
    const SceUID d = sceIoDopen(dir.c_str());
    if (d < 0)
        return out;
    SceIoDirent entry;
    while (sceIoDread(d, &entry) > 0)
        if (SCE_S_ISREG(entry.d_stat.st_mode))
            out.push_back(entry.d_name);
    sceIoDclose(d);
#else
    std::error_code ec;
    for (fs::directory_iterator it(fs::u8path(dir), ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e;
        if (it->is_regular_file(e))
            out.push_back(it->path().filename().u8string());
    }
#endif
    return out;
}

uint64_t install_signature(const std::string &root)
{
    uint64_t h = 1469598103934665603ull;   // FNV-1a
    auto mix = [&](const void *data, size_t size) {
        for (size_t i = 0; i < size; i++) {
            h ^= static_cast<const uint8_t *>(data)[i];
            h *= 1099511628211ull;
        }
    };
    // Names and sizes only, in sorted order: the same copy of the game gives the same
    // signature wherever it sits, so the PC can index the Vita's copy on its memory card
    // (file times and listing order differ between Windows and the Vita).
    std::vector<std::pair<std::string, uint64_t>> files;
    auto keep = [&](std::string rel, uint64_t size) {
        rel = fold_path(rel);
        if (!is_iff_name(rel) && !is_character_name(rel) && rel.size() > 4 && rel.compare(rel.size() - 4, 4, ".far") != 0)
            return;
        files.emplace_back(std::move(rel), size);
    };
#if defined(__vita__)
    // The folder listing carries each file's size: one call per entry. The portable
    // walk below asks for every file's details again, which took over two minutes
    // for the game's 10,000 files on a memory card.
    std::function<void(const std::string &, const std::string &)> walk = [&](const std::string &dir,
                                                                             const std::string &rel) {
        const SceUID d = sceIoDopen(dir.c_str());
        if (d < 0)
            return;
        SceIoDirent entry;
        while (sceIoDread(d, &entry) > 0) {
            const std::string name = entry.d_name;
            if (name == "." || name == "..")
                continue;
            const std::string sub = rel.empty() ? name : rel + "/" + name;
            if (SCE_S_ISDIR(entry.d_stat.st_mode))
                walk(dir + "/" + name, sub);
            else if (SCE_S_ISREG(entry.d_stat.st_mode))
                keep(sub, uint64_t(entry.d_stat.st_size));
        }
        sceIoDclose(d);
    };
    walk(root, "");
#else
    for (const ListedFile &lf : list_install(root))
        keep(lf.rel, lf.size);
#endif
    std::sort(files.begin(), files.end());
    for (const auto &[rel, size] : files) {
        mix(rel.data(), rel.size());
        mix(&size, sizeof size);
    }
    return h;
}

} // namespace ts
