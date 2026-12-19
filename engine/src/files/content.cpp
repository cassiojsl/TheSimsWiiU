#include "core/replace_file.h"
#include "core/tls.h"
#include "core/env.h"
#include "core/endian.h"
#include "core/memory_kind.h"
#include "files/content.h"

#include <cstdlib>
#include <cstdio>
#include <algorithm>
#include <chrono>
#include <new>
#include <set>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "core/strings.h"
#include "files/character.h"

namespace ts {

namespace {

std::string base_name(const std::string &path)
{
    std::string p = fold_path(path);
    size_t cut = p.find_last_of("/:");
    return cut == std::string::npos ? p : p.substr(cut + 1);
}

// The chunks index_objects reads: the rest of each IFF (sprites, mostly) is skipped on the card.
bool index_chunk(const char *type)
{
    return !std::strcmp(type, "OBJD") || !std::strcmp(type, "CTSS") || !std::strcmp(type, "GLOB");
}

} // namespace

bool Content::open(const std::string &root, std::string &error)
{
    root_ = root;
    int errors = 0;
    InstallVisitor v;
    v.iff = [&](const IffSource &s) {
        files_.emplace(base_name(s.where), s.ref);
        index_objects(s, objects_);
    };
    v.other = [&](const std::string &where, const FileRef &ref) { files_.emplace(base_name(where), ref); };
    v.error = [&](const std::string &, const std::string &) { errors++; };
    v.wanted = index_chunk;
    if (walk_install(root, v) == 0) {
        error = "no FAR archives found under " + root;
        return false;
    }
    // (TS_SUIT_TABLE_OFF=1: debug, no table of the suits' files: the library searches the files as before.)
    static const bool suits_off = TS_ENV("TS_SUIT_TABLE_OFF") != nullptr;
    const auto from = std::chrono::steady_clock::now();
    index_characters(nullptr, true, !suits_off);
    suits_indexed_ = !suits_off;
    suit_table_made_.how = 1;
    suit_table_made_.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
    suit_table_made_.names = suit_files_.size();
    index_objects_fast();
    return true;
}

int Content::add_folder(const std::string &dir)
{
    added_folder_ = dir;
    std::error_code ec;
    if (dir.empty() || !std::filesystem::is_directory(std::filesystem::u8path(dir), ec))
        return 0;
    const size_t before = objects_.by_guid.size();
    ObjectIndex found;
    std::vector<std::string> added;   // the names new to the index (their animations are read; not the install's again)
    InstallVisitor v;
    v.iff = [&](const IffSource &s) {
        if (files_.emplace(base_name(s.where), s.ref).second)   // (emplace: a name the install has stays the install's)
            added.push_back(base_name(s.where));
        index_objects(s, found);
    };
    v.other = [&](const std::string &where, const FileRef &ref) {
        if (files_.emplace(base_name(where), ref).second)
            added.push_back(base_name(where));
    };
    v.wanted = index_chunk;
    v.error = [&](const std::string &where, const std::string &why) {
        std::printf("added content: %s: %s\n", where.c_str(), why.c_str());
    };
    walk_install(dir, v);
    for (auto &[guid, info] : found.by_guid)
        objects_.by_guid.emplace(guid, std::move(info));   // (the same: an object the install has stays its own)
    index_characters(&added, true, suits_indexed_);
    index_objects_fast();
    if (!added.empty())
        generation_++;
    return int(objects_.by_guid.size() - before);
}

int Content::forget_files(const std::vector<std::string> &paths)
{
    auto plain = [](std::string p) {   // the same file whatever its slashes and case
        std::replace(p.begin(), p.end(), '\\', '/');
        return fold_path(p);
    };
    std::vector<std::string> gone;
    for (const std::string &p : paths)
        gone.push_back(plain(p));
    auto removed = [&](const FileRef &ref) { return std::find(gone.begin(), gone.end(), plain(ref.path)) != gone.end(); };
    int objects = 0;
    for (auto it = objects_.by_guid.begin(); it != objects_.by_guid.end();) {
        if (removed(it->second.ref)) {
            it = objects_.by_guid.erase(it);
            objects++;
        } else {
            ++it;
        }
    }
    for (auto it = files_.begin(); it != files_.end();)
        it = removed(it->second) ? files_.erase(it) : std::next(it);
    index_objects_fast();
    generation_++;
    return objects;
}

namespace {

bool ends_with(const std::string &s, const char *tail)
{
    const size_t n = std::strlen(tail);
    return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
}

// (Content::suits_wide, content.h.)
bool suit_table_wide()
{
    static const bool wide = TS_ENV("TS_SUIT_TABLE_WIDE") != nullptr;
    return wide;
}

// A file the suits' table is made from: one named "accessory..." (with or without the hyphen, as the search
// it serves takes them), or any character file when the table is the wide one.
bool suit_table_file(const std::string &name)
{
    return suit_table_wide() || name.compare(0, 9, "accessory") == 0;
}

} // namespace

bool Content::suits_wide() const
{
    return suit_table_wide();
}

void Content::index_animations(const std::vector<std::string> *only)
{
    index_characters(only, true, false);
}

void Content::index_characters(const std::vector<std::string> *only, bool animations, bool suits)
{
    // Every character file's animation names (reads them all: a few seconds,
    // once, as the index is cached). `only`: just those files (added content).
    // And its suits' names (suit_files). A base name can have two files, the binary one and the text one: the
    // people's library takes the binary one when it reads, else the text one (CharacterLibrary::
    // character_file), and so does this: a text file's suits wait until its binary twin is known to be unreadable.
    std::map<std::string, std::vector<std::string>> text_suits;   // by base name: of a text file with a binary twin
    std::set<std::string> binary_read, binary_tried, touched;
    auto add_suits = [&](const std::string &base, const std::vector<std::string> &names) {
        for (const std::string &suit : names) {
            const std::string key = fold_path(suit);
            // (Not the file of its own name nor a "suit-x"'s "accessory-x": the library reads those two itself
            // before any search, and both searches pass them over.)
            if (key == base || (key.size() > 5 && key.compare(0, 5, "suit-") == 0 && base == "accessory-" + key.substr(5)))
                continue;
            std::vector<std::string> &holders = suit_files_[key];
            if (std::find(holders.begin(), holders.end(), base) == holders.end()) {
                holders.push_back(base);
                if (holders.size() > 1)
                    touched.insert(key);
            }
        }
    };
    size_t to_read = 0, read_so_far = 0;   // (for the percentage on the first start's screen)
    for (const auto &entry : files_)
        to_read += ends_with(entry.first, ".cmx.bcf") || ends_with(entry.first, ".cmx");
    for (const auto &[name, ref] : files_) {
        const bool binary = ends_with(name, ".cmx.bcf");
        if (binary || ends_with(name, ".cmx"))
            g_install_fraction = 0.75f + 0.25f * float(read_so_far++) / float(to_read ? to_read : 1);
        if (!binary && !ends_with(name, ".cmx"))
            continue;
        if (only && std::find(only->begin(), only->end(), name) == only->end())
            continue;
        const bool for_table = suits && suit_table_file(name);
        if (!animations && !for_table)
            continue;   // (the suits alone wanted, and this is not one of the table's files: not read)
        const std::string base = name.substr(0, name.size() - (binary ? 8 : 4));
        if (binary)
            binary_tried.insert(base);
        std::vector<uint8_t> bytes;
        CharacterFile file;
        std::string err;
        if (!read_ref(ref, bytes))
            continue;
        suit_table_made_.files_read++;
        if (!(binary ? parse_bcf(bytes.data(), bytes.size(), file, err) : parse_cmx(bytes.data(), bytes.size(), file, err)))
            continue;
        if (animations)
            for (const CharAnimation &a : file.animations)
                animation_files_.emplace(fold_path(a.name), base);
        if (!for_table)
            continue;
        std::vector<std::string> names;
        for (const Suit &s : file.suits)
            names.push_back(s.name);
        if (binary) {
            binary_read.insert(base);
            add_suits(base, names);
        } else if (files_.count(base + ".cmx.bcf")) {
            text_suits.emplace(base, std::move(names));
        } else {
            add_suits(base, names);
        }
    }
    for (const auto &[base, names] : text_suits) {
        if (binary_read.count(base))
            continue;   // (the binary twin is the one the library reads)
        if (!binary_tried.count(base)) {
            // (Its twin was not of this walk, an added text file beside the install's binary one: read now to know.)
            std::vector<uint8_t> bytes;
            CharacterFile file;
            std::string err;
            const auto twin = files_.find(base + ".cmx.bcf");
            if (twin != files_.end() && read_ref(twin->second, bytes) && parse_bcf(bytes.data(), bytes.size(), file, err))
                continue;
        }
        add_suits(base, names);
    }
    // A suit in several files: in the order the searches met them, the index's order of names, a base name
    // standing where the first of its files does (the text one's name sorts before the binary one's).
    auto first_name = [&](const std::string &base) { return files_.count(base + ".cmx") ? base + ".cmx" : base + ".cmx.bcf"; };
    for (const std::string &key : touched) {
        std::vector<std::string> &holders = suit_files_[key];
        std::sort(holders.begin(), holders.end(),
                  [&](const std::string &a, const std::string &b) { return first_name(a) < first_name(b); });
    }
}

const std::vector<std::string> *Content::suit_files(const std::string &suit) const
{
    auto it = suit_files_.find(fold_path(suit));
    return it == suit_files_.end() ? nullptr : &it->second;
}

std::vector<std::string> Content::names_ending(const std::string &suffix) const
{
    std::vector<std::string> out;
    const std::string s = fold_path(suffix);
    for (const auto &entry : files_)
        if (entry.first.size() > s.size() && entry.first.compare(entry.first.size() - s.size(), s.size(), s) == 0)
            out.push_back(entry.first);
    return out;
}

const std::string *Content::animation_file(const std::string &animation) const
{
    auto it = animation_files_.find(fold_path(animation));
    return it == animation_files_.end() ? nullptr : &it->second;
}

bool Content::open(const std::string &root, const std::string &cache_file, std::string &error)
{
    const uint64_t signature = install_signature(root);
    root_ = root;   // the index's paths are relative to it
    // The suits' table is kept beside the index, whatever the index's language: "suits.cache".
    std::string suits_file = cache_file;
    if (const size_t cut = suits_file.find_last_of("/\\:"); cut != std::string::npos)
        suits_file.resize(cut + 1);
    else
        suits_file.clear();
    suits_file += "suits.cache";
    static const bool suits_off = TS_ENV("TS_SUIT_TABLE_OFF") != nullptr;   // (debug: see open() above)
    if (load_index(cache_file, signature)) {
        from_cache_ = true;
        index_objects_fast();
        if (!suits_off) {
            const auto from = std::chrono::steady_clock::now();
            suit_table_made_.how = 0;
            if (!load_suits(suits_file, signature)) {
                // An index kept from before the table: the character files read once for it (the index itself
                // is not made again).
                suit_files_.clear();
                suit_table_made_.files_read = 0;
                index_characters(nullptr, false, true);
                suit_table_made_.how = 2;
                save_suits(suits_file, signature);   // (a failure only costs the next start this read again)
            }
            suits_indexed_ = true;
            suit_table_made_.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
            suit_table_made_.names = suit_files_.size();
        }
        return true;
    }
    files_.clear();
    objects_ = ObjectIndex();
    fast_by_guid_.clear();
    suit_files_.clear();
    if (!open(root, error))
        return false;
    save_index(cache_file, signature);   // a failure only costs the next start its speed
    if (suits_indexed_)
        save_suits(suits_file, signature);
    index_objects_fast();
    return true;
}

void Content::index_objects_fast()
{
    fast_by_guid_.clear();
    fast_by_guid_.reserve(objects_.by_guid.size() * 2);
    for (const auto &[g, info] : objects_.by_guid)
        fast_by_guid_.emplace(g, &info);
}

// The index file: "TSIX", format version, install signature, then the file
// map and the object index, little-endian, strings with a 32-bit length.
namespace {

constexpr uint32_t kIndexMagic = 0x58495354, kIndexVersion = 6;   // 2: character files, 3: animation names, 4: sounds, 5: HIT programs, 6: paths relative to the game folder
// The cache's version as written: the other languages' made again once (0x100 added, 2026-11-26: the objects'
// names where the language has an empty one are English (US)'s now, StringTable::get; English (US)'s own cache
// is as it was, so its players index nothing again).
static uint32_t index_version()
{
    return kIndexVersion + (text_language() != 1 ? 0x100u : 0u);
}

// Paths in the index are relative to the game folder ('/' between folders), so an
// index made on the PC for the Vita's copy works there.
bool is_absolute(const std::string &p)
{
    return !p.empty() && (p[0] == '/' || p[0] == '\\' || p.find(':') != std::string::npos);
}

struct Writer {
    std::string root;
    std::vector<uint8_t> out;
    void bytes(const void *p, size_t n) { out.insert(out.end(), (const uint8_t *)p, (const uint8_t *)p + n); }
    void u16(uint16_t v) { uint8_t t[2]; ts::store_le16(t, v); bytes(t, 2); }
    void u32(uint32_t v) { uint8_t t[4]; ts::store_le32(t, v); bytes(t, 4); }
    void u64(uint64_t v) { uint8_t t[8]; ts::store_le64(t, v); bytes(t, 8); }
    void str(const std::string &s)
    {
        u32(uint32_t(s.size()));
        bytes(s.data(), s.size());
    }
    void ref(const FileRef &r)
    {
        std::string path = r.path;
        if (!root.empty() && path.size() > root.size() && path.compare(0, root.size(), root) == 0) {
            path.erase(0, root.size());
            while (!path.empty() && (path[0] == '/' || path[0] == '\\'))
                path.erase(0, 1);
            std::replace(path.begin(), path.end(), '\\', '/');
        }
        str(path);
        u64(r.offset);
        u32(r.size);
    }
};

struct Reader {
    std::string root;
    const std::vector<uint8_t> &in;
    size_t pos = 0;
    bool ok = true;
    void bytes(void *p, size_t n)
    {
        if (!ok || pos + n > in.size()) {
            ok = false;
            return;
        }
        std::memcpy(p, in.data() + pos, n);
        pos += n;
    }
    uint16_t u16() { uint8_t t[2] = {}; bytes(t, 2); return ts::load_le16(t); }
    uint32_t u32() { uint8_t t[4] = {}; bytes(t, 4); return ts::load_le32(t); }
    uint64_t u64() { uint8_t t[8] = {}; bytes(t, 8); return ts::load_le64(t); }
    std::string str()
    {
        const uint32_t n = u32();
        if (!ok || pos + n > in.size()) {
            ok = false;
            return {};
        }
        std::string s(reinterpret_cast<const char *>(in.data() + pos), n);
        pos += n;
        return s;
    }
    FileRef ref()
    {
        FileRef r;
        r.path = str();
        if (!is_absolute(r.path))
            r.path = root + "/" + r.path;
        r.offset = u64();
        r.size = u32();
        return r;
    }
};

} // namespace

bool Content::load_index(const std::string &file, uint64_t signature)
{
    MemScope scope(MemKind::Index);   // (placed and counted as such on the Vita: core/memory_kind.h)
    std::vector<uint8_t> bytes;
    if (file.empty() || !read_file(file, bytes))
        return false;
    Reader r{ root_, bytes };
    if (r.u32() != kIndexMagic || r.u32() != index_version() || r.u64() != signature)
        return false;
    std::map<std::string, FileRef> files;
    for (uint32_t n = r.u32(); r.ok && n--;) {
        std::string name = r.str();
        files.emplace(std::move(name), r.ref());
    }
    ObjectIndex objects;
    for (uint32_t n = r.u32(); r.ok && n--;) {
        ObjectInfo o;
        o.guid = r.u32();
        o.where = r.str();
        o.ref = r.ref();
        o.objd_id = r.u16();
        o.label = r.str();
        o.name = r.str();
        o.semi_global = r.str();
        o.objd.version = r.u32();
        o.objd.fields.resize(r.u32());
        for (uint16_t &f : o.objd.fields)
            f = r.u16();
        objects.by_guid.emplace(o.guid, std::move(o));
    }
    for (uint32_t n = r.u32(); r.ok && n--;) {
        const uint32_t guid = r.u32();
        objects.duplicates.emplace_back(guid, r.str());
    }
    std::map<std::string, std::string> animations;
    for (uint32_t n = r.u32(); r.ok && n--;) {
        std::string name = r.str();
        animations.emplace(std::move(name), r.str());
    }
    if (!r.ok || r.pos != bytes.size())
        return false;
    files_ = std::move(files);
    objects_ = std::move(objects);
    animation_files_ = std::move(animations);
    return true;
}

bool Content::save_index(const std::string &file, uint64_t signature) const
{
    if (file.empty())
        return false;
    Writer w;
    w.root = root_;
    w.u32(kIndexMagic);
    w.u32(index_version());
    w.u64(signature);
    w.u32(uint32_t(files_.size()));
    for (const auto &f : files_) {
        w.str(f.first);
        w.ref(f.second);
    }
    w.u32(uint32_t(objects_.by_guid.size()));
    for (const auto &entry : objects_.by_guid) {
        const ObjectInfo &o = entry.second;
        w.u32(o.guid);
        w.str(o.where);
        w.ref(o.ref);
        w.u16(o.objd_id);
        w.str(o.label);
        w.str(o.name);
        w.str(o.semi_global);
        w.u32(o.objd.version);
        w.u32(uint32_t(o.objd.fields.size()));
        for (uint16_t f : o.objd.fields)
            w.u16(f);
    }
    w.u32(uint32_t(objects_.duplicates.size()));
    for (const auto &d : objects_.duplicates) {
        w.u32(d.first);
        w.str(d.second);
    }
    w.u32(uint32_t(animation_files_.size()));
    for (const auto &[animation, holder] : animation_files_) {
        w.str(animation);
        w.str(holder);
    }
    // Written to a temporary name first, so a crash can't leave half an index.
    const std::string temp = file + ".tmp";
    {
        std::ofstream f(std::filesystem::u8path(temp), std::ios::binary | std::ios::trunc);
        if (!f || !f.write(reinterpret_cast<const char *>(w.out.data()), std::streamsize(w.out.size())))
            return false;
    }
    std::error_code ec;
    replace_file(std::filesystem::u8path(temp), std::filesystem::u8path(file), ec);
    return !ec;
}

// The suits' file: "TSSU", format version, install signature, then each name with its files' base names.
namespace {
constexpr uint32_t kSuitsMagic = 0x55535354;
// 1: the table over every character file (be0f826, and TS_SUIT_TABLE_WIDE=1); 2: over the accessory files alone.
// A file of the other kind is not taken: the table is made again, as this build makes it, and written over it.
uint32_t suits_version()
{
    return suit_table_wide() ? 1u : 2u;
}
}

bool Content::load_suits(const std::string &file, uint64_t signature)
{
    MemScope scope(MemKind::Index);   // (placed and counted as such on the Vita: core/memory_kind.h)
    std::vector<uint8_t> bytes;
    if (file.empty() || !read_file(file, bytes))
        return false;
    Reader r{ root_, bytes };
    if (r.u32() != kSuitsMagic || r.u32() != suits_version() || r.u64() != signature)
        return false;
    std::map<std::string, std::vector<std::string>> suits;
    for (uint32_t n = r.u32(); r.ok && n--;) {
        std::string name = r.str();
        std::vector<std::string> &holders = suits[std::move(name)];
        for (uint32_t k = r.u32(); r.ok && k--;)
            holders.push_back(r.str());
    }
    if (!r.ok || r.pos != bytes.size())
        return false;
    suit_files_ = std::move(suits);
    suit_table_made_.bytes = bytes.size();
    return true;
}

bool Content::save_suits(const std::string &file, uint64_t signature)
{
    if (file.empty())
        return false;
    Writer w;
    w.u32(kSuitsMagic);
    w.u32(suits_version());
    w.u64(signature);
    w.u32(uint32_t(suit_files_.size()));
    for (const auto &[name, holders] : suit_files_) {
        w.str(name);
        w.u32(uint32_t(holders.size()));
        for (const std::string &base : holders)
            w.str(base);
    }
    suit_table_made_.bytes = w.out.size();
    // Written to a temporary name first, so a crash can't leave half a table.
    const std::string temp = file + ".tmp";
    {
        std::ofstream f(std::filesystem::u8path(temp), std::ios::binary | std::ios::trunc);
        if (!f || !f.write(reinterpret_cast<const char *>(w.out.data()), std::streamsize(w.out.size())))
            return false;
    }
    std::error_code ec;
    replace_file(std::filesystem::u8path(temp), std::filesystem::u8path(file), ec);
    return !ec;
}

const ObjectInfo *Content::object(uint32_t guid) const
{
    if (!fast_by_guid_.empty()) {
        if (auto it = fast_by_guid_.find(guid); it != fast_by_guid_.end())
            return it->second;
    } else if (auto it = objects_.by_guid.find(guid); it != objects_.by_guid.end()) {
        return &it->second;
    }
    std::lock_guard<std::mutex> hold(made_lock_);
    auto made = made_objects_.find(guid);
    return made == made_objects_.end() ? nullptr : &made->second;
}

const FileRef *Content::file(const std::string &name) const
{
    auto it = files_.find(fold_path(name));
    return it == files_.end() ? nullptr : &it->second;
}

namespace {
// A file this big isn't read whole: its chunk headers are walked through a window and only the
// chunks that aren't sprites are kept (packed, as after a sprite trim); the sprites are read back
// from the file as they are drawn (Content::chunk_bytes). The Makin' Magic wagon's file is 25.7 MB
// of sprites, and reading it whole at a Magic Town arrival was refused every frame on the Vita
// with 66 MB free in pieces (2026-10-31): nobody arrived there. 23 object files are over 4 MB.
constexpr uint32_t kPackedLoadSize = 3 * 1024 * 1024;
constexpr size_t kWalkWindow = 64 * 1024;
constexpr size_t kIffHeaderSize = 64, kIffChunkHeaderSize = 76;

// The chunks left out of memory (read back from the card when wanted: Content::chunk_bytes): the
// sprites, and the catalogue pictures (BMP_), which nothing reads (the catalogue draws the sprites):
// 10 MB of the Goths' 28 MB of files, 2026-11-05.
bool is_sprite_chunk(const char *type)
{
    return std::strcmp(type, "SPR2") == 0 || std::strcmp(type, "SPR#") == 0 || std::strcmp(type, "BMP_") == 0;
}

// The kept chunks that lie together are read in pieces of this much at most (a chunk bigger than it alone).
constexpr size_t kPackedPiece = 256 * 1024;

// `mapped`: the chunk table taken from the file's resource map; else walked header by header.
bool load_packed_as(const FileRef &ref, LoadedIff &out, bool mapped)
{
    std::vector<uint8_t> window;
    size_t window_at = 0;
    // n bytes at `at`, through the window; a read is of `least` bytes at least (0: what is asked, no more).
    auto fetch = [&](size_t at, size_t n, size_t least = kWalkWindow) -> const uint8_t * {
        if (at + n > ref.size)
            return nullptr;
        if (window.empty() || at < window_at || at + n > window_at + window.size()) {
            FileRef part = ref;
            part.offset = ref.offset + uint32_t(at);
            part.size = uint32_t(std::min<size_t>(ref.size - at, std::max(n, least)));
            if (!read_ref(part, window) || window.size() < n)
                return nullptr;
            window_at = at;
        }
        return window.data() + (at - window_at);
    };
    auto be32 = [](const uint8_t *p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; };
    auto be16 = [](const uint8_t *p) { return uint16_t(p[0] << 8 | p[1]); };
    auto le32 = [](const uint8_t *p) { return uint32_t(p[3]) << 24 | uint32_t(p[2]) << 16 | uint32_t(p[1]) << 8 | p[0]; };
    auto le16 = [](const uint8_t *p) { return uint16_t(p[1] << 8 | p[0]); };
    const uint8_t *head = fetch(0, kIffHeaderSize);
    if (!head || (std::memcmp(head, "IFF FILE 2.5", 12) != 0 && std::memcmp(head, "IFF FILE 2.0", 12) != 0))
        return false;
    const size_t map_at = be32(head + 60);
    // The chunk table (`at`: the header's place until the sizes are known, then the body's).
    struct Head { char type[5]; uint32_t at, size; uint16_t id, flags; std::string label; };
    std::vector<Head> heads;
    if (mapped) {
        // From the resource map (rsmp, where the file's header says): every other chunk's type, number,
        // flags, label and place, in one read (it is the first chunk of every file the game has of this
        // size, inside the first window); a chunk's size is the gap to the next. The walk below read 64 KB
        // at every header behind a sprite: 55 reads and 3.5 MB of the card for a door's file.
        if (map_at < kIffHeaderSize || map_at + kIffChunkHeaderSize > ref.size)
            return false;
        const uint8_t *m = fetch(map_at, kIffChunkHeaderSize);
        if (!m || std::memcmp(m, "rsmp", 4) != 0)
            return false;
        const size_t total = be32(m + 4);
        if (total < kIffChunkHeaderSize + 20 || total > ref.size - map_at || !(m = fetch(map_at, total)))
            return false;
        if (le32(m + kIffChunkHeaderSize + 4) != 0)   // (version 0, the game's; another kind is walked)
            return false;
        Head self{};
        std::memcpy(self.type, m, 4);
        self.at = uint32_t(map_at);
        self.id = be16(m + 8);
        self.flags = be16(m + 10);
        self.label.assign(reinterpret_cast<const char *>(m + 12), strnlen(reinterpret_cast<const char *>(m + 12), 64));
        heads.push_back(std::move(self));
        size_t p = kIffChunkHeaderSize + 20;
        for (uint32_t types = le32(m + kIffChunkHeaderSize + 16); types; types--) {
            if (p + 8 > total)
                return false;
            const char type[5] = { char(m[p + 3]), char(m[p + 2]), char(m[p + 1]), char(m[p]), 0 };
            uint32_t count = le32(m + p + 4);
            for (p += 8; count; count--) {
                if (p + 9 > total)
                    return false;
                Head c{};
                std::memcpy(c.type, type, 5);
                c.at = le32(m + p);
                c.id = le16(m + p + 4);
                c.flags = le16(m + p + 6);
                const size_t len = strnlen(reinterpret_cast<const char *>(m + p + 8), total - (p + 8));
                if (len == total - (p + 8))
                    return false;   // a label with no end
                c.label.assign(reinterpret_cast<const char *>(m + p + 8), std::min<size_t>(len, 64));
                p += 8 + ((len + 2) & ~size_t(1));   // (the label and its NUL, to an even length)
                heads.push_back(std::move(c));
            }
        }
        std::sort(heads.begin(), heads.end(), [](const Head &a, const Head &b) { return a.at < b.at; });
        if (heads.front().at != kIffHeaderSize)
            return false;
        for (size_t i = 0; i < heads.size(); i++) {
            const size_t end = i + 1 < heads.size() ? heads[i + 1].at : ref.size;
            if (end < heads[i].at + kIffChunkHeaderSize)
                return false;
            heads[i].size = uint32_t(end - heads[i].at - kIffChunkHeaderSize);
            heads[i].at += uint32_t(kIffChunkHeaderSize);
        }
        // (Every chunk kept is checked against its own header below; the last one here when it is a
        // sprite, for the file's end.)
        if (const Head &last = heads.back(); is_sprite_chunk(last.type)) {
            const uint8_t *h = fetch(last.at - kIffChunkHeaderSize, kIffChunkHeaderSize, 0);
            if (!h || std::memcmp(h, last.type, 4) != 0 || be32(h + 4) != last.size + kIffChunkHeaderSize)
                return false;
        }
    } else {
        // Walked: a header behind a sprite is read alone (the window read there was 64 KB of that
        // sprite's neighbour, for 76 bytes wanted).
        bool after_sprite = false;
        for (size_t pos = kIffHeaderSize; pos + kIffChunkHeaderSize <= ref.size;) {
            const uint8_t *h = fetch(pos, kIffChunkHeaderSize, after_sprite ? 0 : kWalkWindow);
            if (!h)
                return false;
            Head c{};
            std::memcpy(c.type, h, 4);
            const uint32_t total = be32(h + 4);
            c.id = be16(h + 8);
            c.flags = be16(h + 10);
            c.label.assign(reinterpret_cast<const char *>(h + 12), strnlen(reinterpret_cast<const char *>(h + 12), 64));
            if (total < kIffChunkHeaderSize || total > ref.size - pos)
                return false;   // (as parse_iff: a chunk overrunning the file)
            c.at = uint32_t(pos + kIffChunkHeaderSize);
            c.size = total - uint32_t(kIffChunkHeaderSize);
            after_sprite = is_sprite_chunk(c.type);
            heads.push_back(std::move(c));
            pos += total;
        }
    }
    if (heads.empty())
        return false;
    // The sizes are known: the packed bytes are one allocation of their exact size.
    size_t packed_size = 0;
    for (const Head &h : heads)
        if (!is_sprite_chunk(h.type))
            packed_size += h.size;
    out.bytes.reserve(packed_size);
    out.iff.chunks.reserve(heads.size());
    out.file_offsets.reserve(heads.size());
    for (size_t i = 0; i < heads.size();) {
        // The chunks kept that lie together come in one read of their exact size, headers and all (up to
        // kPackedPiece; a 64 KB window from each ran on into the sprites behind them).
        size_t to = i + 1;
        const size_t from = heads[i].at - kIffChunkHeaderSize;
        const uint8_t *piece = nullptr;
        if (!is_sprite_chunk(heads[i].type)) {
            while (to < heads.size() && !is_sprite_chunk(heads[to].type) && heads[to].at + heads[to].size - from <= kPackedPiece)
                to++;
            if (!(piece = fetch(from, heads[to - 1].at + heads[to - 1].size - from, 0)))
                return false;
        }
        for (; i < to; i++) {
            const Head &h = heads[i];
            IffChunk c;
            std::memcpy(c.type, h.type, 5);
            c.id = h.id;
            c.flags = h.flags;
            c.label = h.label;
            c.size = h.size;
            out.file_offsets.push_back(h.at);
            if (!piece) {
                c.offset = LoadedIff::kOut;
            } else {
                const uint8_t *body = piece + (h.at - from);
                if (std::memcmp(body - kIffChunkHeaderSize, h.type, 4) != 0 ||
                    be32(body - kIffChunkHeaderSize + 4) != h.size + kIffChunkHeaderSize)
                    return false;   // the map is not this file's: walked instead
                c.offset = uint32_t(out.bytes.size());
                if (std::vector<uint8_t> english; is_string_chunk(h.type) && shrink_str_chunk(body, h.size, english)) {
                    c.size = uint32_t(english.size());
                    out.bytes.insert(out.bytes.end(), english.begin(), english.end());
                } else {
                    out.bytes.insert(out.bytes.end(), body, body + h.size);
                }
            }
            out.iff.chunks.push_back(std::move(c));
        }
    }
    out.sprites_out = true;
    return true;
}

// Reads the file's chunk table and the non-sprite bodies into `out` (bytes packed, chunks'
// offsets into them, file_offsets, sprites out). False if it isn't an IFF or can't be read.
bool load_packed(const FileRef &ref, LoadedIff &out)
{
    // TS_PACKED_WALK=1: debug, the table always walked (as before the map was read).
    static const bool walk = TS_ENV("TS_PACKED_WALK") != nullptr;
    if (TS_ENV("TS_PACKED_CHECK")) {   // debug: both ways, and whether they give the same file
        LoadedIff a, b;
        const bool ok_a = load_packed_as(ref, a, true), ok_b = load_packed_as(ref, b, false);
        bool same = ok_a == ok_b && a.bytes == b.bytes && a.file_offsets == b.file_offsets && a.iff.chunks.size() == b.iff.chunks.size();
        for (size_t i = 0; same && i < a.iff.chunks.size(); i++) {
            const IffChunk &x = a.iff.chunks[i], &y = b.iff.chunks[i];
            same = std::strcmp(x.type, y.type) == 0 && x.id == y.id && x.flags == y.flags && x.label == y.label && x.size == y.size &&
                   x.offset == y.offset;
        }
        std::printf("packed check: %s +%u (%u KB): by the map %s, walked %s: %s (%lu chunks, %lu KB kept)\n", ref.path.c_str(),
                    unsigned(ref.offset), unsigned(ref.size / 1024), ok_a ? "read" : "REFUSED", ok_b ? "read" : "refused",
                    same ? "the same" : "DIFFERENT", (unsigned long)b.iff.chunks.size(), (unsigned long)(b.bytes.size() / 1024));
    }
    if (!walk && load_packed_as(ref, out, true))
        return true;
    out.bytes.clear();
    out.iff.chunks.clear();
    out.file_offsets.clear();
    return load_packed_as(ref, out, false);
}
} // namespace

#if defined(__WIIU__)
static ThreadLocal<Content::PrivateFiles *> t_private_files_tls{ nullptr };
#define t_private_files (t_private_files_tls.get())
#else
static thread_local Content::PrivateFiles *t_private_files = nullptr;
#endif

void Content::use_private_files(PrivateFiles *files)
{
    t_private_files = files;
}

const LoadedIff *Content::load(const FileRef &ref)
{
    MemScope scope(MemKind::Files);   // (placed and counted as such on the Vita: core/memory_kind.h)
    auto key = std::make_pair(ref.path, ref.offset);
    if (PrivateFiles *mine = t_private_files) {   // this thread's own files: no shared one looked at or made
        if (auto it = mine->find(key); it != mine->end())
            return it->second.get();
        auto loaded = std::make_unique<LoadedIff>();
        loaded->ref = ref;
        std::string err;
        bool ok = false;
        if (ref.size >= kPackedLoadSize) {
            ok = load_packed(ref, *loaded);
        } else {
            ok = read_ref(ref, loaded->bytes) && !loaded->bytes.empty() &&
                 parse_iff(loaded->bytes.data(), loaded->bytes.size(), loaded->iff, err);
        }
        if (!ok) {
            (*mine)[key] = nullptr;
            return nullptr;
        }
        loaded->last_use = ++use_clock_;
        for (const IffChunk &c : loaded->iff.chunks)
            if (std::string(c.type) == "PALT")
                parse_palt(loaded->body(c), c.size, loaded->palettes[c.id], err);
        return ((*mine)[key] = std::move(loaded)).get();
    }
    {
        std::lock_guard<std::recursive_mutex> hold(lock_);
        auto it = cache_.find(key);
        if (it != cache_.end()) {
            if (it->second)
                it->second->last_use = ++use_clock_;
            return it->second.get();
        }
        if (scratching_)
            if (auto s = scratch_.find(key); s != scratch_.end())
                return s->second.get();
    }
    if (ref.size >= kPackedLoadSize && !TS_ENV("TS_WHOLE_FILES")) {   // (TS_WHOLE_FILES=1: debug, the old way)
        auto loaded = std::make_unique<LoadedIff>();   // (read without the lock, as below)
        loaded->ref = ref;
        const bool ok = load_packed(ref, *loaded);
        std::lock_guard<std::recursive_mutex> hold(lock_);
        auto &into = scratching_ ? scratch_ : cache_;
        if (auto it = into.find(key); it != into.end())
            return it->second.get();
        if (!ok) {
            into[key] = nullptr;
            return nullptr;
        }
        loaded->last_use = ++use_clock_;
        std::string err;
        for (const IffChunk &c : loaded->iff.chunks)
            if (std::string(c.type) == "PALT")
                parse_palt(loaded->body(c), c.size, loaded->palettes[c.id], err);
        if (TS_ENV("TS_FILE_LOG"))   // debug
            std::printf("file: %s read by chunk: %zu chunks, %zu KB kept of %u KB\n", ref.path.c_str(), loaded->iff.chunks.size(),
                        loaded->bytes.size() / 1024, ref.size / 1024);
        return (into[key] = std::move(loaded)).get();
    }
    std::vector<uint8_t> bytes;   // read without the lock: the other thread's lookups go on meanwhile
    if (!read_ref(ref, bytes)) {
        std::lock_guard<std::recursive_mutex> hold(lock_);
        (scratching_ ? scratch_ : cache_).emplace(key, nullptr);   // (unless the other thread got it)
        return nullptr;
    }
    return adopt(ref, std::move(bytes));
}

// A file read whole: packed anew with its string chunks shrunk to English (shrink_str_chunk), the
// sprites kept as they are, and where every chunk lies in the file noted for the trims' read-backs
// (trim_sprite_bytes packs the sprites out later). Left as it is when it has few strings, or the
// heap can't give the packed bytes.
static void shrink_strings(LoadedIff &f)
{
    size_t strings = 0;
    for (const IffChunk &c : f.iff.chunks)
        if (is_string_chunk(c.type))
            strings += c.size;
    if (strings < size_t(8) << 10)
        return;
    std::vector<uint8_t> packed;
    try {
        packed.reserve(f.bytes.size());
    } catch (const std::bad_alloc &) {
        return;
    }
    std::vector<uint32_t> offsets(f.iff.chunks.size());
    std::vector<uint8_t> english;
    for (size_t i = 0; i < f.iff.chunks.size(); i++) {
        IffChunk &c = f.iff.chunks[i];
        offsets[i] = c.offset;
        const uint8_t *body = f.bytes.data() + c.offset;
        const size_t at = packed.size();
        if (is_string_chunk(c.type) && shrink_str_chunk(body, c.size, english)) {
            c.size = uint32_t(english.size());
            packed.insert(packed.end(), english.begin(), english.end());
        } else {
            packed.insert(packed.end(), body, body + c.size);
        }
        c.offset = uint32_t(at);
    }
    f.bytes = std::move(packed);
    f.file_offsets = std::move(offsets);
}

const LoadedIff *Content::adopt(const FileRef &ref, std::vector<uint8_t> bytes)
{
    MemScope scope(MemKind::Files);   // (placed and counted as such on the Vita: core/memory_kind.h)
    auto key = std::make_pair(ref.path, ref.offset);
    std::lock_guard<std::recursive_mutex> hold(lock_);
    if (auto it = cache_.find(key); it != cache_.end())
        return it->second.get();
    if (scratching_)
        if (auto s = scratch_.find(key); s != scratch_.end())
            return s->second.get();
    auto &into = scratching_ ? scratch_ : cache_;
    auto loaded = std::make_unique<LoadedIff>();
    loaded->bytes = std::move(bytes);
    loaded->ref = ref;
    loaded->last_use = ++use_clock_;
    std::string err;
    if (loaded->bytes.empty() || !parse_iff(loaded->bytes.data(), loaded->bytes.size(), loaded->iff, err)) {
        into[key] = nullptr;
        return nullptr;
    }
    shrink_strings(*loaded);
    for (const IffChunk &c : loaded->iff.chunks)
        if (std::string(c.type) == "PALT")
            parse_palt(loaded->body(c), c.size, loaded->palettes[c.id], err);
    return (into[key] = std::move(loaded)).get();
}

namespace {
// 64 KB: against one read a sprite, at the Vita's budgets with a camera turn every 8 s, the most
// in 5 s fell from 402 reads (11 MB) to 106 (6 MB); 128 KB and 256 KB read more.
constexpr size_t kSpriteWindow = 64 * 1024;
} // namespace

bool Content::chunk_window(const LoadedIff &file, const IffChunk &chunk, FileRef &window) const
{
    const size_t i = size_t(&chunk - file.iff.chunks.data());
    if (i >= file.file_offsets.size() || !file.ref.size || chunk.offset != LoadedIff::kOut)
        return false;
    const size_t start = file.file_offsets[i];
    const size_t end = std::min<size_t>(file.ref.size, std::max(start + chunk.size, start + kSpriteWindow));
    if (end > file.ref.size)
        return false;
    window.path = file.ref.path;
    window.offset = file.ref.offset + start;
    window.size = uint32_t(end - start);
    return true;
}

bool Content::chunk_bytes(const LoadedIff &file, const IffChunk &chunk, std::vector<uint8_t> &out) const
{
    MemScope scope(MemKind::FileReadBack);   // (placed and counted as such on the Vita: core/memory_kind.h)
    std::lock_guard<std::mutex> hold(file.refill);   // (another thread may be refilling this file now)
    if (const uint8_t *b = file.body(chunk)) {
        out.assign(b, b + chunk.size);
        return true;
    }
    const size_t i = size_t(&chunk - file.iff.chunks.data());
    if (i >= file.file_offsets.size())
        return false;
    // A window of the file from it read in one go (an object's sprites lie together: its
    // other angles and frames come with it), and the sprites inside kept again until the next
    // trim. One sprite a read, a camera turn after a trim was hundreds of small reads from the
    // memory card (each opening the archive); the whole file a read was tens of megabytes.
    // 64 KB: against one read a sprite, at the Vita's budgets with a camera turn every 8 s,
    // the most in 5 s fell from 402 reads (11 MB) to 106 (6 MB); 128 KB and 256 KB read more.
    const size_t start = file.file_offsets[i], end = std::min<size_t>(file.ref.size, std::max(start + chunk.size, start + kSpriteWindow));
    FileRef window;
    window.path = file.ref.path;
    window.offset = file.ref.offset + start;
    window.size = end - start;
    if (std::vector<uint8_t> got; file.ref.size && end <= file.ref.size && read_ref(window, got) && got.size() == window.size) {
        LoadedIff &f = const_cast<LoadedIff &>(file);   // (the cache owns it; this only refills it)
        // Each sprite read back in a block of its own (LoadedIff::loose); a window that is one
        // chunk is taken as read, not copied.
        for (size_t k = 0; k < f.iff.chunks.size() && k < f.file_offsets.size(); k++) {
            IffChunk &c = f.iff.chunks[k];
            const size_t at = f.file_offsets[k];
            if (c.offset != LoadedIff::kOut || at < start || at + c.size > end)
                continue;
            std::vector<uint8_t> &block = f.loose[uint32_t(k)];
            if (at == start && c.size == got.size())
                block = std::move(got);
            else
                block.assign(got.begin() + std::ptrdiff_t(at - start), got.begin() + std::ptrdiff_t(at - start + c.size));
            f.loose_bytes += c.size;
            c.offset = LoadedIff::kLoose;
            if (got.empty())
                break;
        }
        f.sprites_out = false;   // (the next trim takes them out again)
        f.last_use = ++use_clock_;
        if (const uint8_t *b = f.body(chunk)) {
            out.assign(b, b + chunk.size);
            return true;
        }
    }
    FileRef part;
    part.path = file.ref.path;
    part.offset = file.ref.offset + file.file_offsets[i];
    part.size = chunk.size;
    return read_ref(part, out) && out.size() == chunk.size;
}

size_t Content::release_except(const std::unordered_set<const LoadedIff *> &keep)
{
    std::lock_guard<std::recursive_mutex> hold(lock_);
    size_t gone = 0;
    for (auto it = cache_.begin(); it != cache_.end();) {
        const LoadedIff *f = it->second.get();
        if (f && f->ref.size && !keep.count(f)) {
            it = cache_.erase(it);
            gone++;
        } else {
            ++it;
        }
    }
    return gone;
}

std::string Content::kept_bytes_by_type() const
{
    std::lock_guard<std::recursive_mutex> hold(lock_);
    std::map<std::string, size_t> by_type;
    for (const auto &[key, f] : cache_)
        if (f)
            for (const IffChunk &c : f->iff.chunks)
                if (c.offset != LoadedIff::kOut)
                    by_type[c.type] += c.size;
    std::vector<std::pair<size_t, std::string>> order;
    for (const auto &[type, bytes] : by_type)
        order.emplace_back(bytes, type);
    std::sort(order.rbegin(), order.rend());
    std::string out;
    char item[64];
    for (size_t i = 0; i < order.size() && i < 10; i++) {
        std::snprintf(item, sizeof item, "%s%s %.1f", i ? ", " : "", order[i].second.c_str(), order[i].first / 1048576.0);
        out += item;
    }
    return out;
}

size_t Content::kept_file_bytes() const
{
    std::lock_guard<std::recursive_mutex> hold(lock_);
    size_t total = 0;
    for (const auto &[key, f] : cache_)
        if (f)
            total += f->held_bytes();
    return total;
}

void Content::trim_sprite_bytes(size_t budget)
{
    MemScope scope(MemKind::Files);   // (placed and counted as such on the Vita: core/memory_kind.h)
    std::lock_guard<std::recursive_mutex> hold(lock_);
    size_t total = kept_file_bytes();
    if (total <= budget)
        return;
    std::vector<LoadedIff *> files;
    for (auto &[key, f] : cache_)
        if (f && !f->sprites_out && f->ref.size)   // (one with no file behind it can't be read back)
            files.push_back(f.get());
    std::sort(files.begin(), files.end(), [](const LoadedIff *a, const LoadedIff *b) { return a->last_use < b->last_use; });
    for (LoadedIff *f : files) {
        if (total <= budget)
            break;
        std::vector<uint8_t> packed;
        // Sprites still in the bytes (never packed out, or the file packed at load with them kept:
        // shrink_strings)? Else only the sprites read back since are held, in their own blocks.
        bool any = false, sprites_in = false;
        for (const IffChunk &c : f->iff.chunks)
            if (is_sprite_chunk(c.type)) {
                any = true;
                if (c.offset != LoadedIff::kOut && c.offset != LoadedIff::kLoose)
                    sprites_in = true;
            }
        if (!sprites_in) {
            for (IffChunk &c : f->iff.chunks)
                if (c.offset == LoadedIff::kLoose)
                    c.offset = LoadedIff::kOut;
            total -= f->loose_bytes;
            f->loose.clear();
            f->loose_bytes = 0;
            f->sprites_out = true;
            continue;
        }
        // Where each chunk is in the file: noted now if the bytes are still the whole file; a file
        // packed at load noted it then.
        const bool record = f->file_offsets.size() != f->iff.chunks.size();
        if (record)
            f->file_offsets.resize(f->iff.chunks.size());
        if (!any) {
            f->sprites_out = true;   // nothing to take out
            continue;
        }
        // The packed bytes in one allocation of their exact size, made before anything changes:
        // if the heap can't give it (low on memory, which is when this runs: the 2026-10-27 Vita
        // crash, its growing insert doubling while the old bytes were still held), the file
        // stays as it is.
        size_t need = 0;
        for (const IffChunk &c : f->iff.chunks)
            if (!is_sprite_chunk(c.type))
                need += c.size;
        try {
            packed.reserve(need);
        } catch (const std::bad_alloc &) {
            f->file_offsets.clear();
            continue;
        }
        for (size_t i = 0; i < f->iff.chunks.size(); i++) {
            IffChunk &c = f->iff.chunks[i];
            if (record)
                f->file_offsets[i] = c.offset;
            if (is_sprite_chunk(c.type)) {
                if (c.offset == LoadedIff::kLoose)
                    if (auto l = f->loose.find(uint32_t(i)); l != f->loose.end()) {
                        f->loose_bytes -= l->second.size();
                        total -= l->second.size();
                        f->loose.erase(l);
                    }
                c.offset = LoadedIff::kOut;
                continue;
            }
            const size_t at = packed.size(), from = c.offset;   // (where it is in the bytes now)
            packed.insert(packed.end(), f->bytes.begin() + std::ptrdiff_t(from), f->bytes.begin() + std::ptrdiff_t(from + c.size));
            c.offset = uint32_t(at);
        }
        total -= f->bytes.size();
        f->bytes = std::move(packed);
        total += f->bytes.size();
        f->sprites_out = true;
    }
}

} // namespace ts
