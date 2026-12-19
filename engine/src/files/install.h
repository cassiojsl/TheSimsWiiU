// Walks a Sims 1 install and hands every IFF to a callback, whether it is a
// loose file or packed inside a FAR archive.
#pragma once

#include <cstdint>
#include <mutex>
#include <functional>
#include <string>
#include <vector>

namespace ts {

bool read_file(const std::string &path, std::vector<uint8_t> &out);
// An IFF file with only the chunks asked for read (the others' headers walked past with seeks):
// its header and those chunks, as parse_iff reads a whole one. Each is a type ("BMP_": all of
// them) or a type and id ("BMP_ 512"); once all those named by id are read it stops. A
// neighbourhood's house pictures without reading each lot whole.
bool read_iff_chunks(const std::string &path, const std::vector<std::string> &types, std::vector<uint8_t> &out);
// Every read_file / read_ref so far: how many, and their bytes (the frame timing's "io"),
// and how many read_ref found already read ahead.
struct IoStats {
    uint64_t reads = 0, bytes = 0, ahead = 0;
};
IoStats io_stats();
// True for the extensions that hold IFF data (.iff, .spf, .wll, .flr).
bool is_iff_name(const std::string &name);
// True for the people's files: skeletons, outfits and animations (.cmx and
// .bcf), meshes (.skn, .bmf), animation data (.cfp) and textures (.bmp).
bool is_character_name(const std::string &name);

// Where an IFF lives on disk: a whole loose file, or a range of an archive.
struct FileRef {
    std::string path;     // absolute path of the file on disk
    uint64_t offset = 0;
    uint32_t size = 0;
};

// Reads just the bytes a FileRef names.
bool read_ref(const FileRef &ref, std::vector<uint8_t> &out);

// Bytes read ahead (by a background reader): the first read_ref of just that part takes
// them instead of reading the disk. drop_read_ahead() lets the rest go; the store holds at
// most `limit` bytes (offers past it are refused: false).
// `keep_at_drop`: the game's own request (an animation about to be played), spared by a
// drop_read_ahead(true) (the lot's unused read-ahead let go a minute in).
bool offer_read_ahead(const FileRef &ref, std::vector<uint8_t> bytes, size_t limit = size_t(32) << 20, bool keep_at_drop = false);
void drop_read_ahead(bool spare_kept = false);
// The one lock every open, close and whole read of the card takes: the Vita's file-descriptor
// layer (__vita_fd_grab) crashed in the reader's seek while another thread opened or closed a file
// (the save writer, the map's pictures: 2026-11-04 and -05, three dumps).
std::mutex &card_mutex();
size_t read_ahead_bytes();   // held in the store now (the memory log)
bool read_ahead_has(const FileRef &ref);   // in the store now (an object waits for its sprites to be)
// The reads noted so far, by count, and those from one on (what a slow tick read).
size_t noted_reads_count();
std::vector<FileRef> noted_reads_from(size_t index);
// The reads read_ref had to make itself, noted from start_noting_reads() (in order, once each).
void start_noting_reads();
std::vector<FileRef> noted_reads();
// read_ref without the store or the noting (the background reader's own).
bool read_ref_direct(const FileRef &ref, std::vector<uint8_t> &out);

struct IffSource {
    std::string where;    // path relative to the install, plus ":entry" for archive members
    FileRef ref;
    const uint8_t *data;  // valid only during the callback
    size_t size;
};

struct InstallVisitor {
    std::function<void(const IffSource &src)> iff;
    // Optional: every character file (is_character_name), located but not read.
    std::function<void(const std::string &where, const FileRef &ref)> other;
    std::function<void(const std::string &where, const std::string &error)> error;
    // Optional: the chunk types `iff` needs. When set, only those chunks are read (the others are
    // skipped on the card), and `iff` gets a smaller IFF made of them alone, its offsets its own.
    std::function<bool(const char *type)> wanted;
};

// The names of the files in folder `dir` (not its subfolders), in no particular order.
std::vector<std::string> list_folder(const std::string &dir);

// Called (when set) for each file the indexing touches: the first start's scan, the install's
// signature and the files read meanwhile, so a slow card shows that it is moving.
extern void (*g_install_tick)();
// How far the first start's indexing has gone, 0 to 1 (the walk of the install up to 0.75, the
// character files' read after it): for the percentage on the screen.
extern float g_install_fraction;

// Returns the number of archives visited.
int walk_install(const std::string &root, const InstallVisitor &v);

// A hash of the names, sizes and modification times of every archive, IFF
// and character file under `root` (none is read), to tell whether an index
// is stale.
uint64_t install_signature(const std::string &root);

} // namespace ts
