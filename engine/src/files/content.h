// The game's content: where every object and IFF lives in an install, with
// IFFs loaded on demand and kept in a cache.
#pragma once

#include <algorithm>
#include <atomic>
#include <tuple>

#include <cstdint>
#include <map>
#include <unordered_set>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "files/chunks.h"
#include "files/iff.h"
#include "files/install.h"
#include "files/objects.h"

namespace ts {

struct LoadedIff {
    std::vector<uint8_t> bytes;
    IffFile iff;
    std::map<uint16_t, Palette> palettes;
    // Kept to save memory (Content::trim_sprite_bytes): its sprite chunks (SPR2, SPR#) taken
    // out of `bytes`, the rest packed together; a chunk taken out has offset kOut, and
    // `file_offsets` keeps where every chunk is in the file, for reading it back. One read
    // back (Content::chunk_bytes) has offset kLoose and its bytes in `loose`, a block of its
    // own: `bytes` never grows again. (Read back into `bytes`, a file's megabytes were
    // allocated anew at twice the size at each read: the 2026-10-27 Vita crash, out of memory
    // with 50 MB of the heap free, in pieces too small.)
    static constexpr uint32_t kOut = 0xffffffffu, kLoose = 0xfffffffeu;
    FileRef ref;
    mutable uint64_t last_use = 0;
    bool sprites_out = false;
    mutable std::mutex refill;   // held while sprites are read back (Content::chunk_bytes): three threads draw objects
    std::vector<uint32_t> file_offsets;
    std::unordered_map<uint32_t, std::vector<uint8_t>> loose;   // by the chunk's index
    size_t loose_bytes = 0;

    // The memory the file holds.
    size_t held_bytes() const { return bytes.size() + loose_bytes; }
    // A chunk's body; null for one taken out (Content::chunk_bytes reads it back).
    const uint8_t *body(const IffChunk &c) const
    {
        if (c.offset == kOut)
            return nullptr;
        if (c.offset == kLoose) {
            const auto it = loose.find(uint32_t(&c - iff.chunks.data()));
            return it == loose.end() ? nullptr : it->second.data();
        }
        return bytes.data() + c.offset;
    }
};

class Content {
public:
    // Indexes the install (reads every archive once).
    bool open(const std::string &root, std::string &error);
    // The same, keeping the index in `cache_file`: reused while no archive
    // or IFF in the install has changed (names, sizes and dates), rebuilt
    // and saved otherwise. Saves reading the whole install at every start.
    bool open(const std::string &root, const std::string &cache_file, std::string &error);
    bool loaded_from_cache() const { return from_cache_; }
    // Memory held by the IFF files read so far (their bytes), and how many.
    size_t cached_bytes() const
    {
        std::lock_guard<std::recursive_mutex> hold(lock_);
        size_t n = 0;
        for (const auto &entry : cache_)
            if (entry.second)
                n += entry.second->held_bytes();
        return n;
    }
    size_t cached_files() const
    {
        std::lock_guard<std::recursive_mutex> hold(lock_);
        return cache_.size();
    }
    // The cached files, biggest first (path, member offset, bytes): for memory reports.
    std::vector<std::tuple<std::string, uint64_t, size_t>> cached_list() const
    {
        std::vector<std::tuple<std::string, uint64_t, size_t>> out;
        std::lock_guard<std::recursive_mutex> hold(lock_);
        for (const auto &entry : cache_)
            if (entry.second)
                out.emplace_back(entry.first.first, entry.first.second, entry.second->held_bytes());
        std::sort(out.begin(), out.end(), [](const auto &a, const auto &b) { return std::get<2>(a) > std::get<2>(b); });
        return out;
    }

    const ObjectInfo *object(uint32_t guid) const;
    // Adds an object made while playing (a new Sim: a ghost, a visitor); the pointer stays valid.
    // Kept apart from the install's objects, under a lock of their own: the game's thread makes
    // Sims while the drawing looks objects up (a std::map changed under a lookup loops for
    // ever: the 2026-10-27 Vita freezes in compose_frame), and the install's table never
    // changes after open(), so looking it up needs no lock.
    const ObjectInfo *add_object(ObjectInfo info)
    {
        const uint32_t guid = info.guid;
        std::lock_guard<std::mutex> hold(made_lock_);
        made_objects_[guid] = std::move(info);
        return &made_objects_[guid];
    }
    // A Sim's bodystring as changed while playing (clothes bought at Hot Date's racks go in its
    // entries 30-34, or 1): read_sim_look reads it before the character's own. Under the same
    // lock: the game's thread sets it while the drawing reads looks. Empty `strings` takes it away.
    void set_body_strings(uint32_t guid, std::vector<std::string> strings)
    {
        std::lock_guard<std::mutex> hold(made_lock_);
        if (strings.empty())
            body_changes_.erase(guid);
        else
            body_changes_[guid] = std::move(strings);
    }
    bool body_strings(uint32_t guid, std::vector<std::string> &out) const
    {
        std::lock_guard<std::mutex> hold(made_lock_);
        auto it = body_changes_.find(guid);
        if (it == body_changes_.end())
            return false;
        out = it->second;
        return true;
    }
    // Added content (custom objects: the player's own, or what came with a shared lot): a folder
    // outside the install, walked as the install is (archives, loose IFFs, their sounds and skins)
    // and added to the index in memory. A file or an object the install already has stays the
    // install's. Right after open(), before anything reads the index; never in the index's cache
    // (the install's stays valid). Returns the objects it added; `added_folder()` is the folder.
    int add_folder(const std::string &dir);
    const std::string &added_folder() const { return added_folder_; }
    // add_folder again while the game runs (content that arrived with a shared lot), and files
    // of it taken away (that share undone): the index no longer has them or their objects. Both
    // change the index everything reads without a lock: only with nothing else reading it (no
    // lot in play or parked, the game's thread idle, no catalogue being made), and with the
    // loaded files let go first for forget_files (release_except).
    int forget_files(const std::vector<std::string> &paths);
    // Goes up each time the index changes after open() (add_folder, forget_files): lists made
    // from the index's names are made again when it has (Create-A-Sim's).
    uint32_t generation() const { return generation_; }
    // Whether an object is added content (its file is under the added folder).
    bool is_added(const ObjectInfo &info) const { return is_added_path(info.ref.path); }
    bool is_added_path(const std::string &path) const
    {
        return !added_folder_.empty() && path.size() > added_folder_.size() && path.compare(0, added_folder_.size(), added_folder_) == 0;
    }
    // The file names beginning so (folded, with extension), in order: found from the first of them, not by going
    // through every name.
    std::vector<std::string> file_names_beginning(const std::string &prefix) const
    {
        std::vector<std::string> out;
        for (auto it = files_.lower_bound(prefix); it != files_.end() && it->first.compare(0, prefix.size(), prefix) == 0; ++it)
            out.push_back(it->first);
        return out;
    }
    // Every file name the index knows (folded, with extension).
    std::vector<std::string> file_names() const
    {
        std::vector<std::string> out;
        out.reserve(files_.size());
        for (const auto &entry : files_)
            out.push_back(entry.first);
        return out;
    }
    // An IFF or character file by file name (loose file or archive entry), case-insensitive.
    const FileRef *file(const std::string &name) const;
    // Loads and caches an IFF; null if it can't be read or parsed.
    const LoadedIff *load(const FileRef &ref);
    // A thread's own files (the catalogue's pictures, made on a thread of their own since 2026-11-26): while a
    // set is given for the calling thread, load() on that thread reads into it and looks nowhere else, neither
    // the cache nor the scratch set, so what it holds is no other thread's to trim, let go or refill, and goes
    // when the set does. Null: the shared ones again.
    using PrivateFiles = std::map<std::pair<std::string, uint64_t>, std::unique_ptr<LoadedIff>>;
    static void use_private_files(PrivateFiles *files);
    // Lets go of the loaded files not in `keep` and with a file behind them (a lot left: its VM is
    // gone, nothing runs their code; they stayed for good before, 123 -> 308 files, 32 -> 42 MB, over a
    // home and a downtown lot, 2026-11-05). Returns how many went.
    size_t release_except(const std::unordered_set<const LoadedIff *> &keep);
    // Debug (the memory line): the kept files' bytes by chunk type, the biggest first.
    std::string kept_bytes_by_type() const;
    // A chunk's bytes, from the kept file or, taken out of it, from the card.
    bool chunk_bytes(const LoadedIff &file, const IffChunk &chunk, std::vector<uint8_t> &out) const;
    // The piece of the file chunk_bytes would read for a chunk taken out (to read it ahead on
    // another thread into the read-ahead store); false for one that isn't out.
    bool chunk_window(const LoadedIff &file, const IffChunk &chunk, FileRef &window) const;
    // The kept files' sprite chunks taken out, the least lately used first, until the files
    // keep no more than `budget` bytes (the sprite cache has what it drew; it reads any
    // again from the card). Code, strings and tables stay where they are.
    void trim_sprite_bytes(size_t budget);
    size_t kept_file_bytes() const;
    // Whether load() has this one already (read, or known missing): no reading.
    bool loaded(const FileRef &ref) const
    {
        std::lock_guard<std::recursive_mutex> hold(lock_);
        return cache_.count({ ref.path, ref.offset }) != 0;
    }
    // Between these, files load() reads (and hasn't already) are kept only until
    // end_scratch(): the catalogue's pictures, made once and the object's file let go, so
    // browsing doesn't keep every object's file (some are megabytes) in memory.
    void begin_scratch()
    {
        std::lock_guard<std::recursive_mutex> hold(lock_);
        scratching_ = true;
    }
    void end_scratch()
    {
        std::lock_guard<std::recursive_mutex> hold(lock_);
        scratching_ = false;
        scratch_.clear();
    }
    // Its bytes, read elsewhere (a background reader), kept as load() keeps what it reads.
    const LoadedIff *adopt(const FileRef &ref, std::vector<uint8_t> bytes);

    // The character file (base name, no extension) holding an animation, by
    // the animation's name: files bundle variations under one name.
    const std::string *animation_file(const std::string &animation) const;
    // The character files (base names, in the index's order of names) holding a suit of this name, for the
    // suits that are not in the file named after them ("suit-spatula-left" is in accessory-spatula.cmx): the
    // people's library looked for those by reading the accessory files one by one, some 870 of them, until
    // one had it or none did (0.8 s on the console the first time in a launch, 9 s with the card busy:
    // 2026-12-01). Null: no other file has it. Left out of the table, since no search looks there: the file
    // of the suit's own name, and a "suit-x"'s "accessory-x".
    // Made with the animations' names, from the same read of every character file, and kept beside the
    // index in a file of its own ("suits.cache", with the install's signature): the index's file is as it
    // was, so nobody's is made again (minutes on a console). With an index kept from before and no such
    // file yet, the character files are read once more for it at that start alone (suits_indexed_ms()).
    // Nothing changes it after open() and add_folder(): read from any thread without a lock.
    const std::vector<std::string> *suit_files(const std::string &suit) const;
    // False if the table could not be made (TS_SUIT_TABLE_OFF=1, debug: never made): the searches then go
    // through the files as before.
    bool suits_indexed() const { return suits_indexed_; }
    // Which files the table is made over. Only those named "accessory...", 871 of the 5,402 character files:
    // the one search that was slow looks nowhere else (CharacterLibrary::accessory_suit: every accessory file),
    // and made over every character file the table cost a console 17.6 s at the first start after the update
    // (measured 2026-12-02: 5,402 files). The other search (suit_elsewhere: a townie's body or head in a file
    // of another name, the 12 to 40 files with the suit's last word in their names, rare) goes through its
    // files as it always did and does not use the table.
    // TS_SUIT_TABLE_WIDE=1: over every character file and used by both searches, as it was for a day.
    bool suits_wide() const;
    // Debug (the start's line): how the table came (0 from its file, 1 made with the index, 2 made alone by
    // reading the character files), how long that took, its names and the size of its file.
    struct SuitTableMade {
        int how = 0;
        double ms = 0;
        size_t names = 0, files_read = 0, bytes = 0;
    };
    const SuitTableMade &suit_table_made() const { return suit_table_made_; }
    // Debug: every animation's (folded) name.
    std::vector<std::string> animation_names() const
    {
        std::vector<std::string> out;
        for (const auto &kv : animation_files_)
            out.push_back(kv.first);
        return out;
    }
    // The names of the indexed files ending in `suffix` (".hot", ...).
    std::vector<std::string> names_ending(const std::string &suffix) const;

    const ObjectIndex &objects() const { return objects_; }
    const std::string &root() const { return root_; }

private:
    bool load_index(const std::string &file, uint64_t signature);
    bool save_index(const std::string &file, uint64_t signature) const;

    bool from_cache_ = false;
    std::string added_folder_;   // add_folder's
    uint32_t generation_ = 0;
    std::string root_;
    ObjectIndex objects_;
    std::map<std::string, FileRef> files_;   // folded base name -> first file with that name
    std::map<std::string, std::string> animation_files_;   // folded animation name -> character file
    void index_animations(const std::vector<std::string> *only = nullptr);   // (`only`: those files, by their names in files_)
    // The same walk of the character files for what each holds: the animations' names, the suits' (see
    // suit_files), or both from one read of each file.
    void index_characters(const std::vector<std::string> *only, bool animations, bool suits);
    std::map<std::string, std::vector<std::string>> suit_files_;   // folded suit name -> character files, in files_' order
    bool suits_indexed_ = false;
    SuitTableMade suit_table_made_;
    bool load_suits(const std::string &file, uint64_t signature);
    bool save_suits(const std::string &file, uint64_t signature);
    std::map<std::pair<std::string, uint64_t>, std::unique_ptr<LoadedIff>> cache_;
    mutable std::atomic<uint64_t> use_clock_{ 0 };   // (a read back counts as a use too; the drawing threads' too)
    std::map<std::pair<std::string, uint64_t>, std::unique_ptr<LoadedIff>> scratch_;
    bool scratching_ = false;
    // The simulation's thread loads objects' files while this one loads sprites: the caches are
    // one thread's at a time. Not held while a file is read (that's the long part: the card).
    mutable std::recursive_mutex lock_;
    mutable std::mutex made_lock_;
    std::map<uint32_t, std::vector<std::string>> body_changes_;   // bodystrings changed in play, by GUID
    std::map<uint32_t, ObjectInfo> made_objects_;   // (add_object)
    // The install's objects by GUID in a hash table, made at the end of open() (the table never
    // changes after loading): its std::map's lookups were cache misses node by node on the Vita,
    // ~5 us each, and compose and the game look objects up thousands of times a frame (2026-11-05).
    // Empty (before open() ends): the map is asked.
    std::unordered_map<uint32_t, const ObjectInfo *> fast_by_guid_;
    void index_objects_fast();
};

} // namespace ts
