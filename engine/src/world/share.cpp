#include "world/share.h"
#include "core/endian.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <map>

#include "files/chunks.h"
#include "files/content.h"
#include "files/install.h"
#include "world/lot.h"
#include "vm/vm.h"
#include "world/characters.h"
#include "world/create_sim.h"

namespace ts {

// A game character's name for the other console: the character file's own ("user00001 - Betty": Betty), the same
// whatever language either console shows. The name shown was sent and compared: Betty is Paulette in French and
// Bettina in German, and every Unleashed pet "Luna" outside US English, so between two consoles in different
// languages a shared family's relationships with the neighbourhood's own Sims, and the Sims its tombstones and
// tokens name, were dropped as "another Sim" (found 2026-11-26, with the Kats' mix-up). Both ends are the same
// build (a share needs that), so both send and compare this; the name shown is still taken too.
static std::string character_name(const ObjectInfo &info)
{
    const size_t dash = info.label.find(" - ");
    if (info.label.compare(0, 4, "user") == 0 && dash != std::string::npos && dash + 3 < info.label.size())
        return info.label.substr(dash + 3);
    return info.name;
}

namespace {

constexpr uint32_t kMagic = 0x48535354;   // "TSSH"
constexpr uint32_t kVersion = 5;   // 5: the Sims the lot's objects hold (tombstones' ghosts); 2: the lot's kinds of object; a lot with no save; 3: added content (packs); 4: custom floors and walls
constexpr uint32_t kTemplatePerson = 0x7FD96B54;   // (create_sim.cpp's: what a made Sim is a copy of)

struct Out {
    std::vector<uint8_t> &b;
    void raw(const void *p, size_t n) { b.insert(b.end(), static_cast<const uint8_t *>(p), static_cast<const uint8_t *>(p) + n); }
    void u8(uint8_t v) { raw(&v, 1); }
    // Numbers go out little-endian on every host (a share can go between different machines).
    void le(const void *p, size_t n, size_t size)
    {
        const size_t from = b.size();
        b.resize(from + n * size);
        ts::copy_le(b.data() + from, p, n, size);
    }
    void i16(int16_t v) { le(&v, 1, 2); }
    void i32(int32_t v) { le(&v, 1, 4); }
    void u32(uint32_t v) { le(&v, 1, 4); }
    void u64(uint64_t v) { le(&v, 1, 8); }
    void shorts(const std::vector<int16_t> &v)
    {
        u32(uint32_t(v.size()));
        le(v.data(), v.size(), 2);
    }
    void str(const std::string &v)
    {
        u32(uint32_t(v.size()));
        raw(v.data(), v.size());
    }
    void bytes(const std::vector<uint8_t> &v)
    {
        u32(uint32_t(v.size()));
        raw(v.data(), v.size());
    }
};

// The lot's picture is pixels, most of them see-through: sent as runs. The bytes as 32-bit words:
// records of a 16-bit head, its top bit a run (the next word, that many times), else that many
// words as they are; the odd bytes at the end as they are. 362 KB -> about a third.
void pack_words(const std::vector<uint8_t> &in, std::vector<uint8_t> &out)
{
    const size_t words = in.size() / 4;
    auto word = [&](size_t i) {
        uint32_t v;
        std::memcpy(&v, in.data() + i * 4, 4);
        return v;
    };
    auto put16 = [&](uint16_t v) { uint8_t t[2]; ts::store_le16(t, v); out.insert(out.end(), t, t + 2); };
    size_t i = 0;
    while (i < words) {
        size_t run = 1;
        while (i + run < words && run < 0x7fff && word(i + run) == word(i))
            run++;
        if (run >= 3) {
            put16(uint16_t(0x8000 | run));
            out.insert(out.end(), in.begin() + long(i * 4), in.begin() + long(i * 4 + 4));
            i += run;
            continue;
        }
        size_t lit = 0;   // as they are, up to the next run of three
        while (i + lit < words && lit < 0x7fff &&
               !(i + lit + 2 < words && word(i + lit) == word(i + lit + 1) && word(i + lit) == word(i + lit + 2)))
            lit++;
        put16(uint16_t(lit));
        out.insert(out.end(), in.begin() + long(i * 4), in.begin() + long((i + lit) * 4));
        i += lit;
    }
    out.insert(out.end(), in.begin() + long(words * 4), in.end());
}

bool unpack_words(const uint8_t *p, size_t n, size_t size, std::vector<uint8_t> &out)
{
    out.clear();
    out.reserve(size);
    const size_t words = size / 4;
    size_t at = 0, done = 0;
    while (done < words) {
        if (at + 2 > n)
            return false;
        const uint16_t head = ts::load_le16(p + at);
        at += 2;
        const size_t count = head & 0x7fff;
        if (count == 0 || done + count > words)
            return false;
        if (head & 0x8000) {
            if (at + 4 > n)
                return false;
            for (size_t k = 0; k < count; k++)
                out.insert(out.end(), p + at, p + at + 4);
            at += 4;
        } else {
            if (at + count * 4 > n)
                return false;
            out.insert(out.end(), p + at, p + at + count * 4);
            at += count * 4;
        }
        done += count;
    }
    if (n - at != size % 4)
        return false;
    out.insert(out.end(), p + at, p + n);
    return true;
}

struct In {
    const uint8_t *p;
    size_t n, at = 0;
    bool ok = true;
    void raw(void *dst, size_t len)
    {
        if (!ok || len > n - at) {
            ok = false;
            std::memset(dst, 0, len);
            return;
        }
        std::memcpy(dst, p + at, len);
        at += len;
    }
    void le(void *dst, size_t count, size_t size)
    {
        const size_t len = count * size;
        if (!ok || len > n - at) {
            ok = false;
            std::memset(dst, 0, len);
            return;
        }
        ts::copy_le(dst, p + at, count, size);
        at += len;
    }
    uint8_t u8() { uint8_t v; raw(&v, 1); return v; }
    int16_t i16() { int16_t v; le(&v, 1, 2); return v; }
    int32_t i32() { int32_t v; le(&v, 1, 4); return v; }
    uint32_t u32() { uint32_t v; le(&v, 1, 4); return v; }
    uint64_t u64() { uint64_t v; le(&v, 1, 8); return v; }
    std::vector<int16_t> shorts(size_t limit)
    {
        const uint32_t count = u32();
        if (!ok || count > limit || size_t(count) * 2 > n - at) {
            ok = false;
            return {};
        }
        std::vector<int16_t> v(count);
        le(v.data(), count, 2);
        return v;
    }
    std::string str(size_t limit = 8192)
    {
        const uint32_t len = u32();
        if (!ok || len > limit || len > n - at) {
            ok = false;
            return {};
        }
        std::string v(reinterpret_cast<const char *>(p + at), len);
        at += len;
        return v;
    }
    std::vector<uint8_t> bytes(size_t limit)
    {
        const uint32_t len = u32();
        if (!ok || len > limit || len > n - at) {
            ok = false;
            return {};
        }
        std::vector<uint8_t> v(p + at, p + at + len);
        at += len;
        return v;
    }
};

uint64_t new_tag(uint32_t &random)
{
    uint64_t tag = 0;
    for (int i = 0; i < 4 || tag == 0; i++) {
        random = random * 1103515245u + 12345u;
        tag = tag << 16 | ((random >> 12) & 0xffffu);
    }
    return tag;
}

// The Sim here that carries `tag` (0: none).
uint32_t sim_of_tag(const Neighborhood &hood, uint64_t tag)
{
    if (tag != 0)
        for (const auto &[guid, t] : hood.share_tags)
            if (t == tag && hood.by_guid(guid))
                return guid;
    return 0;
}

} // namespace

namespace {

constexpr uint64_t kPackLimit = 16u << 20;   // a pack bigger than this isn't sent

std::string folded(std::string s)
{
    for (char &c : s)
        c = char(std::tolower(uint8_t(c)));
    return s;
}

// The install's own Downloads folder, where players put the game's mods too: what is in it is
// sent as the added folder's is (the receiver asks only for what it hasn't got, so the game's own
// downloads, which every install has, never travel).
std::string install_downloads(const Content &content)
{
    return content.root().empty() ? std::string() : content.root() + "/Downloads";
}

bool under(const std::string &folder, const std::string &path)
{
    if (folder.empty() || path.size() <= folder.size() + 1)
        return false;
    std::string a = folder + "/", b = path.substr(0, folder.size() + 1);
    std::replace(a.begin(), a.end(), '\\', '/');
    std::replace(b.begin(), b.end(), '\\', '/');
    return folded(a) == folded(b);
}

// Content that can be sent: a file of the added folder, or of the install's Downloads folder.
bool sendable(const Content &content, const std::string &path)
{
    return content.is_added_path(path) || under(install_downloads(content), path);
}

// The folder a pack's files are in on this console.
std::string pack_root(const Content &content, const SharedLot::Pack &pack)
{
    return pack.install ? install_downloads(content) : content.added_folder();
}

// An added object's pack: the first folder of its file's place in the added folder (or the
// install's Downloads folder), or the file.
std::string pack_name(const std::string &root, const std::string &path)
{
    std::string rel = path.substr(root.size());
    std::replace(rel.begin(), rel.end(), '\\', '/');
    while (!rel.empty() && rel[0] == '/')
        rel.erase(0, 1);
    const size_t slash = rel.find('/');
    return slash == std::string::npos ? rel : rel.substr(0, slash);
}

// A pack's files on this console: each one's name within the pack and its size.
std::vector<std::pair<std::string, uint64_t>> pack_files(const std::string &added, const SharedLot::Pack &pack)
{
    namespace fs = std::filesystem;
    std::vector<std::pair<std::string, uint64_t>> out;
    std::error_code ec;
    if (pack.folder) {
        const fs::path base = fs::u8path(added + "/" + pack.name);
        for (fs::recursive_directory_iterator it(base, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code e;
            if (it->is_regular_file(e))
                out.emplace_back(it->path().lexically_relative(base).generic_u8string(), uint64_t(it->file_size(e)));
        }
    } else {   // a file of the folder itself, and its companions of the same name (its sounds)
        const std::string stem = folded(fs::u8path(pack.name).stem().u8string());
        for (fs::directory_iterator it(fs::u8path(added), ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code e;
            if (it->is_regular_file(e) && folded(it->path().stem().u8string()) == stem)
                out.emplace_back(it->path().filename().u8string(), uint64_t(it->file_size(e)));
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

// A pack found or made for a file of the added folder or the install's Downloads; -1: no room for
// another, or not such a file.
int16_t pack_of(const Content &content, SharedLot &out, const std::string &path)
{
    const bool install = !content.is_added_path(path);
    if (install && !under(install_downloads(content), path))
        return -1;
    SharedLot::Pack p;
    p.install = install;
    const std::string root = pack_root(content, p);
    const std::string name = pack_name(root, path);
    for (size_t i = 0; i < out.packs.size(); i++)
        if (out.packs[i].name == name && out.packs[i].install == install)
            return int16_t(i);
    if (name.empty() || out.packs.size() >= 32)
        return -1;
    p.name = name;
    p.folder = std::filesystem::is_directory(std::filesystem::u8path(root + "/" + name));
    uint64_t bytes = 0;
    for (const auto &[file, size] : pack_files(root, p))
        bytes += size;
    p.bytes = bytes > kPackLimit ? 0 : uint32_t(bytes);
    out.packs.push_back(std::move(p));
    return int16_t(out.packs.size() - 1);
}

}   // namespace

bool fill_packs(const Content &content, SharedLot &lot, uint32_t mask, std::string &error)
{
    for (size_t i = 0; i < lot.packs.size() && i < 32; i++) {
        SharedLot::Pack &p = lot.packs[i];
        p.files.clear();
        if (!(mask & (1u << i)) || p.bytes == 0)
            continue;
        const std::string root = pack_root(content, p);
        const std::string base = root + (p.folder ? "/" + p.name : std::string());
        for (const auto &[name, size] : pack_files(root, p)) {
            SharedLot::Pack::File f;
            f.name = name;
            if (!read_file(base + "/" + name, f.data)) {
                error = "the custom content's file " + name + " can't be read";
                return false;
            }
            p.files.push_back(std::move(f));
        }
    }
    return true;
}

SharedLot share_offer(const SharedLot &lot)
{
    SharedLot offer = lot;
    for (SharedLot::Pack &p : offer.packs)
        p.files.clear();   // (named and sized only: the receiver says which it wants)
    offer.lot_file.clear();
    offer.save.clear();   // (its picture stays: what the receiver is shown of the building that is coming)
    std::vector<uint8_t> whole;
    write_share(lot, whole);
    offer.lot_bytes = uint32_t(whole.size());
    return offer;
}

void write_share(const SharedLot &lot, std::vector<uint8_t> &out)
{
    out.clear();
    Out o{ out };
    o.u32(kMagic);
    o.u32(kVersion);
    o.u32(lot.build);
    o.i32(lot.house);
    o.i32(lot.zone);
    o.str(lot.name);
    o.str(lot.description);
    o.i32(lot.objects_value);
    o.i32(lot.architecture_value);
    o.bytes(lot.lot_file);
    o.bytes(lot.save);
    o.u32(uint32_t(lot.thumb.size()));   // the picture, packed (pack_words)
    {
        std::vector<uint8_t> packed;
        pack_words(lot.thumb, packed);
        o.bytes(packed);
    }
    o.u32(lot.lot_bytes);
    o.u32(uint32_t(lot.kinds.size()));
    for (const SharedLot::Kind &k : lot.kinds) {
        o.u32(k.guid);
        o.str(k.name);
        o.i16(k.pack);
        o.str(k.file);
    }
    o.u32(uint32_t(lot.packs.size()));
    for (const SharedLot::Pack &p : lot.packs) {
        o.str(p.name);
        o.u8((p.folder ? 1 : 0) | (p.install ? 2 : 0));
        o.u32(p.bytes);
        o.u32(uint32_t(p.files.size()));
        for (const SharedLot::Pack::File &f : p.files) {
            o.str(f.name);
            o.bytes(f.data);
        }
    }
    o.u32(uint32_t(lot.named.size()));
    for (const SharedLot::Named &x : lot.named) {
        o.i16(x.neighbor);
        o.u32(x.guid);
        o.u64(x.tag);
        o.str(x.name);
    }
    o.u8(lot.with_family ? 1 : 0);
    if (lot.with_family) {
        o.u64(lot.family_tag);
        o.str(lot.family_name);
        o.i32(lot.budget);
        o.i32(lot.net_worth);
        o.i32(lot.friends);
        o.u32(uint32_t(lot.sims.size()));
        for (const SharedSim &s : lot.sims) {
            o.u64(s.tag);
            o.u32(s.guid);
            o.i16(s.neighbor);
            o.str(s.name);
            o.str(s.bio);
            o.u32(uint32_t(s.body.size()));
            for (const std::string &b : s.body)
                o.str(b);
            o.shorts(s.person_data);
            o.u32(s.template_guid);
            o.u32(uint32_t(s.tokens.size()));
            for (const Token &t : s.tokens) {
                o.u8(t.kind);
                o.u32(t.guid);
                o.i16(t.count);
            }
            o.u32(uint32_t(s.relationships.size()));
            for (const auto &[other, values] : s.relationships) {
                o.i32(other);
                o.shorts(values);
            }
            o.u32(uint32_t(s.outside.size()));
            for (const SharedSim::Outside &x : s.outside) {
                o.u32(x.guid);
                o.u64(x.tag);
                o.str(x.name);
                o.shorts(x.to);
                o.shorts(x.from);
            }
        }
    }
    o.u32(vm::share_hash(out.data(), out.size()));
}

bool read_share(const uint8_t *data, size_t size, SharedLot &lot, std::string &error)
{
    lot = SharedLot();
    In in{ data, size };
    if (in.u32() != kMagic) {
        error = "not a shared lot";
        return false;
    }
    if (const uint32_t version = in.u32(); version != kVersion) {
        error = "a shared lot of another version (" + std::to_string(version) + ")";
        return false;
    }
    if (size < 16) {
        error = "the shared lot is cut short";
        return false;
    }
    const uint32_t hash = ts::load_le32(data + size - 4);
    if (hash != vm::share_hash(data, size - 4)) {
        error = "the shared lot didn't arrive whole";
        return false;
    }
    in.n = size - 4;
    lot.build = in.u32();
    lot.house = in.i32();
    lot.zone = in.i32();
    lot.name = in.str();
    lot.description = in.str();
    lot.objects_value = in.i32();
    lot.architecture_value = in.i32();
    lot.lot_file = in.bytes(16u << 20);
    lot.save = in.bytes(16u << 20);
    {
        const uint32_t size = in.u32();
        const std::vector<uint8_t> packed = in.bytes(16u << 20);
        if (in.ok && (size > (16u << 20) || !unpack_words(packed.data(), packed.size(), size, lot.thumb)))
            in.ok = false;
    }
    lot.lot_bytes = in.u32();
    for (uint32_t n = in.u32(); in.ok && n-- && lot.kinds.size() < 8192;) {
        SharedLot::Kind k;
        k.guid = in.u32();
        k.name = in.str();
        k.pack = in.i16();
        k.file = in.str();
        lot.kinds.push_back(std::move(k));
    }
    for (uint32_t n = in.u32(); in.ok && n-- && lot.packs.size() < 32;) {
        SharedLot::Pack p;
        p.name = in.str();
        const uint8_t how = in.u8();
        p.folder = (how & 1) != 0;
        p.install = (how & 2) != 0;
        p.bytes = in.u32();
        for (uint32_t files = in.u32(); in.ok && files-- && p.files.size() < 4096;) {
            SharedLot::Pack::File f;
            f.name = in.str();
            f.data = in.bytes(32u << 20);
            p.files.push_back(std::move(f));
        }
        lot.packs.push_back(std::move(p));
    }
    for (uint32_t n = in.u32(); in.ok && n-- && lot.named.size() < 1024;) {
        SharedLot::Named x;
        x.neighbor = in.i16();
        x.guid = in.u32();
        x.tag = in.u64();
        x.name = in.str();
        lot.named.push_back(std::move(x));
    }
    lot.with_family = in.u8() != 0;
    if (lot.with_family) {
        lot.family_tag = in.u64();
        lot.family_name = in.str();
        lot.budget = in.i32();
        lot.net_worth = in.i32();
        lot.friends = in.i32();
        for (uint32_t n = in.u32(); in.ok && n-- && lot.sims.size() < 64;) {
            SharedSim s;
            s.tag = in.u64();
            s.guid = in.u32();
            s.neighbor = in.i16();
            s.name = in.str();
            s.bio = in.str();
            for (uint32_t b = in.u32(); in.ok && b-- && s.body.size() < 64;)
                s.body.push_back(in.str());
            s.person_data = in.shorts(1024);
            s.template_guid = in.u32();
            for (uint32_t k = in.u32(); in.ok && k-- && s.tokens.size() < 4096;) {
                Token t;
                t.kind = in.u8();
                t.guid = in.u32();
                t.count = in.i16();
                s.tokens.push_back(t);
            }
            for (uint32_t r = in.u32(); in.ok && r-- && s.relationships.size() < 64;) {
                const int32_t other = in.i32();
                s.relationships[other] = in.shorts(64);
            }
            for (uint32_t r = in.u32(); in.ok && r-- && s.outside.size() < 1024;) {
                SharedSim::Outside x;
                x.guid = in.u32();
                x.tag = in.u64();
                x.name = in.str();
                x.to = in.shorts(64);
                x.from = in.shorts(64);
                s.outside.push_back(std::move(x));
            }
            lot.sims.push_back(std::move(s));
        }
    }
    if (!in.ok || in.at != in.n) {
        error = "the shared lot is cut short";
        return false;
    }
    return true;
}

bool make_share(Content &content, Neighborhood &hood, int house, bool with_family, std::vector<uint8_t> lot_file,
                std::vector<uint8_t> save, std::vector<uint8_t> thumb, int objects_value, int architecture_value, uint32_t build, uint32_t &random,
                SharedLot &out, bool &tagged, std::string &error)
{
    out = SharedLot();
    tagged = false;
    if (!hood.houses.count(house)) {
        error = "there is no lot " + std::to_string(house) + " here";
        return false;
    }
    if (lot_file.empty()) {
        error = "the lot's file can't be read";
        return false;
    }
    out.build = build;
    // The kinds of object on the lot, for the receiver to look for: the save's, else the file's.
    {
        std::vector<uint32_t> guids;
        std::vector<std::string> styles;   // the floor and wall files the house names (the save's and the lot file's)
        std::vector<std::pair<uint32_t, std::vector<int16_t>>> objects;   // each object's GUID and attributes (the save's, else the file's)
        if (!save.empty())
            vm::read_save_kinds(save.data(), save.size(), guids, &styles, &objects);
        {
            Lot lot;
            std::string err;
            if (load_lot(lot_file.data(), lot_file.size(), lot, err)) {
                if (save.empty())
                    for (const LotObject &o : lot.objects)
                        if (!o.person) {
                            guids.push_back(o.guid);
                            objects.push_back({ o.guid, o.attributes });
                        }
                for (const auto *list : { &lot.floor_styles, &lot.wall_styles })
                    for (const StyleEntry &s : *list)
                        styles.push_back(s.name);
            }
        }
        auto pack_for = [&](const std::string &path) { return pack_of(content, out, path); };
        std::sort(guids.begin(), guids.end());
        guids.erase(std::unique(guids.begin(), guids.end()), guids.end());
        for (uint32_t guid : guids)
            if (const ObjectInfo *info = content.object(guid)) {
                SharedLot::Kind k{ guid, !info->name.empty() ? info->name : info->label };
                // Added content: its pack (the first folder of its place in the added folder, or the file).
                if (content.is_added(*info))
                    k.pack = pack_for(info->ref.path);
                out.kinds.push_back(std::move(k));
            }
        // Then what is in the install's own Downloads folder (after the added folder's, so that
        // the game's own downloads a lot uses never take the 32 packs' room from those).
        for (SharedLot::Kind &k : out.kinds)
            if (const ObjectInfo *info = k.pack < 0 ? content.object(k.guid) : nullptr; info && !content.is_added(*info))
                k.pack = pack_for(info->ref.path);
        // Its custom floors and walls: the style files that are added content (the game's own and
        // the expansions' the receiver has).
        std::sort(styles.begin(), styles.end());
        styles.erase(std::unique(styles.begin(), styles.end()), styles.end());
        for (const std::string &style : styles)
            if (const FileRef *ref = content.file(style); ref && sendable(content, ref->path)) {
                SharedLot::Kind k{ 0, style };
                k.file = style;
                k.pack = pack_for(ref->path);
                out.kinds.push_back(std::move(k));
            }
        // The Sims its objects hold by neighbour id (tombstones' ghosts), named as friends outside
        // the family are: one of the game's own by GUID and name, one that came by a share by its
        // tag; one made on this console alone by its number only (it won't be on the other).
        std::map<uint32_t, int> ghost_of;   // per kind: its attribute (-1: none)
        const ShareArrival *arrived_save = nullptr;
        if (!save.empty()) {
            const uint32_t hash = vm::share_hash(save.data(), save.size());
            for (const ShareArrival &a : hood.arrivals)
                if (a.house == house && a.save_hash == hash)
                    arrived_save = &a;
        } else {
            for (const ShareArrival &a : hood.arrivals)
                if (a.house == house && a.save_hash == 0)
                    arrived_save = &a;
        }
        for (const auto &[guid, attributes] : objects) {
            auto it = ghost_of.find(guid);
            if (it == ghost_of.end()) {
                const ObjectInfo *info = content.object(guid);
                it = ghost_of.emplace(guid, info ? vm::ghost_attribute(content, *info) : -1).first;
            }
            if (it->second < 0 || size_t(it->second) >= attributes.size() || attributes[size_t(it->second)] == 0)
                continue;
            const int16_t id = attributes[size_t(it->second)];
            if (std::any_of(out.named.begin(), out.named.end(), [&](const SharedLot::Named &x) { return x.neighbor == id; }))
                continue;
            SharedLot::Named x;
            x.neighbor = id;
            // A save that arrived here and hasn't been opened since holds the first sender's ids:
            // who they are here is what its arrival says (Vm::import_arrival does the same at its load).
            int16_t here = id;
            if (arrived_save) {
                here = 0;
                for (const ShareArrival::Member &m : arrived_save->members)
                    if (m.old_neighbor == id)
                        here = m.neighbor;
                for (const auto &[from, to] : arrived_save->neighbors)
                    if (!here && from == id)
                        here = to;
            }
            if (const Neighbor *n = here ? hood.by_id(here) : nullptr) {
                const bool made = std::any_of(hood.made.begin(), hood.made.end(), [&](const MadeSim &m) { return m.guid == n->guid; });
                if (auto tag = hood.share_tags.find(n->guid); tag != hood.share_tags.end() && tag->second != 0) {
                    x.tag = tag->second;
                } else if (const ObjectInfo *info = made ? nullptr : content.object(n->guid)) {
                    x.guid = n->guid;
                    x.name = character_name(*info);
                }
            }
            out.named.push_back(std::move(x));
        }
    }
    out.house = house;
    if (auto it = hood.zoning.find(house); it != hood.zoning.end())
        out.zone = it->second;
    if (auto it = hood.lot_texts.find(house); it != hood.lot_texts.end()) {
        out.name = it->second.first;
        out.description = it->second.second;
    }
    out.objects_value = objects_value;
    out.architecture_value = architecture_value;
    if (auto it = hood.lot_values.find(house); it != hood.lot_values.end()) {
        out.objects_value = it->second.first;
        out.architecture_value = it->second.second;
    }
    const Family *family = with_family ? hood.family_in_house(house) : nullptr;
    if (family) {
        if (hood.family_away(*family)) {
            error = "the " + family->name + " family is away on a trip";
            return false;
        }
        // Sims made on the lot itself (a baby grown up, a pet from the pen) are in its save alone
        // until the lot is opened: their characters from there.
        std::vector<MadeSim> lot_made;
        vm::read_save_characters(save.data(), save.size(), lot_made);
        for (uint32_t guid : family->members) {
            const Neighbor *n = hood.by_guid(guid);
            SharedSim s;
            s.guid = guid;
            bool known = false;
            for (const MadeSim &m : hood.made)
                if (m.guid == guid) {
                    s.name = m.name;
                    s.bio = m.bio;
                    s.body = m.body;
                    s.template_guid = m.template_guid;
                    s.neighbor = m.neighbor;
                    s.person_data = m.person_data;
                    known = true;
                    break;
                }
            if (!known)
                for (const MadeSim &m : lot_made)
                    if (m.guid == guid) {
                        s.name = m.name;
                        s.body = m.body;
                        s.template_guid = m.template_guid;
                        s.neighbor = m.neighbor;
                        s.person_data = m.person_data;
                        known = true;
                        break;
                    }
            if (!known)
                if (const ObjectInfo *info = content.object(guid)) {   // one of the game's own
                    s.name = info->name;
                    s.body = sim_body_strings(content, *info);   // (its character file's)
                    // Its bio: the character file's catalogue text (CTSS string 1), as buy mode reads an object's.
                    if (const LoadedIff *file = content.load(info->ref))
                        if (const IffChunk *c = file->iff.find("CTSS", info->objd.get(Objd::CatalogStringsID))) {
                            StringTable t;
                            std::string err;
                            if (parse_str(file->body(*c), c->size, t, err))
                                if (const std::string *bio = t.get(1))
                                    s.bio = *bio;
                        }
                    known = true;
                }
            if (!known || s.body.empty()) {
                error = "no character for one of the " + family->name + " family (" + std::to_string(guid) + ")";
                return false;
            }
            if (n) {
                s.neighbor = n->id;
                if (!n->person_data.empty())
                    s.person_data = n->person_data;
                s.tokens = n->tokens;
                if (!n->body.empty())
                    s.body = n->body;   // as changed in play (clothes bought)
            }
            uint64_t &tag = hood.share_tags[guid];
            if (tag == 0) {
                tag = new_tag(random);
                tagged = true;
            }
            s.tag = tag;
            out.sims.push_back(std::move(s));
        }
        for (size_t i = 0; i < out.sims.size(); i++)
            if (const Neighbor *n = hood.by_id(out.sims[i].neighbor))
                for (const auto &[other, values] : n->relationships) {
                    bool family = false;
                    for (size_t j = 0; j < out.sims.size(); j++)
                        if (out.sims[j].neighbor == other) {
                            family = true;
                            if (j != i)
                                out.sims[i].relationships[int(j)] = values;
                        }
                    if (family || values.empty())
                        continue;
                    // Someone outside the family: carried when the other console can know who it is.
                    const Neighbor *o = hood.by_id(other);
                    if (!o)
                        continue;
                    SharedSim::Outside x;
                    const bool made = std::any_of(hood.made.begin(), hood.made.end(), [&](const MadeSim &m) { return m.guid == o->guid; });
                    if (auto tag = hood.share_tags.find(o->guid); tag != hood.share_tags.end() && tag->second != 0) {
                        x.tag = tag->second;
                    } else if (const ObjectInfo *info = made ? nullptr : content.object(o->guid)) {
                        x.guid = o->guid;
                        x.name = character_name(*info);
                    } else {
                        continue;   // a Sim made on this console alone
                    }
                    x.to = values;
                    if (auto back = o->relationships.find(n->id); back != o->relationships.end())
                        x.from = back->second;
                    out.sims[i].outside.push_back(std::move(x));
                }
        // Their custom skins: what the bodystrings name (a suit, its meshes' textures) that is a file
        // of the added folder, as a kind of the lot each (`file`). The names are the words between
        // the bodystring's commas, equals signs and semicolons; a file is one with a skin's ending.
        // A mesh (.cmx, text) names its parts ("xskin-B471FAfit_Cop-PELVIS-BODY": .skn files, whose
        // names aren't the mesh's): those too, so that a skin loose in the folder travels whole.
        {
            std::vector<std::string> seen, words;
            for (const SharedSim &s : out.sims)
                for (const std::string &entry : s.body)
                    for (size_t from = 0; from <= entry.size();) {
                        const size_t to = std::min(entry.find_first_of(",=;:", from), entry.size());
                        words.push_back(entry.substr(from, to - from));
                        from = to + 1;
                    }
            for (size_t w = 0; w < words.size() && w < 4096; w++) {
                const std::string word = words[w];
                if (word.size() < 3)
                    continue;
                for (const char *ending : { ".bmp", ".cmx", ".cmx.bcf", ".skn", ".bmf" }) {
                    const FileRef *ref = content.file(word + ending);
                    if (!ref || !sendable(content, ref->path))
                        continue;
                    const std::string file = folded(word + ending);
                    if (std::find(seen.begin(), seen.end(), file) != seen.end())
                        continue;
                    seen.push_back(file);
                    SharedLot::Kind k{ 0, word };
                    k.file = file;
                    k.pack = pack_of(content, out, ref->path);
                    out.kinds.push_back(std::move(k));
                    std::vector<uint8_t> text;
                    if (std::strcmp(ending, ".cmx") == 0 && read_ref(*ref, text))
                        for (size_t from = 0; from < text.size();) {   // its lines; a part's name begins "xskin-"
                            size_t to = from;
                            while (to < text.size() && text[to] != '\n' && text[to] != '\r')
                                to++;
                            std::string line(text.begin() + long(from), text.begin() + long(to));
                            while (!line.empty() && (line.back() == ' ' || line.back() == '\t'))
                                line.pop_back();
                            if (folded(line).rfind("xskin-", 0) == 0)
                                words.push_back(line);
                            from = to + 1;
                        }
                }
            }
        }
        // The lot arrived here by a share and hasn't been saved here since: its save still has
        // the family under what they were where it came from, so that is what the package says
        // of them (sent back before it was played, the family was left out of its own lot and
        // built again at the door).
        const uint32_t hash = save.empty() ? 0 : vm::share_hash(save.data(), save.size());
        // A lot with no save is its file, which has a family brought in from a family file under
        // the GUIDs that file gave them (Neighborhood::guid_alias: the file's -> the Sim made here).
        if (save.empty())
            for (SharedSim &s : out.sims)
                for (const auto &[old_guid, made] : hood.guid_alias)
                    if (made == s.guid) {
                        s.guid = old_guid;
                        break;
                    }
        for (const ShareArrival &a : hood.arrivals)
            if (a.house == house && a.save_hash == hash)
                for (SharedSim &s : out.sims)
                    for (const ShareArrival::Member &m : a.members)
                        if (m.guid == s.guid) {
                            s.guid = m.old_guid;
                            s.neighbor = m.old_neighbor;
                            break;
                        }
        uint64_t &tag = hood.family_tags[family->id];
        if (tag == 0) {
            tag = new_tag(random);
            tagged = true;
        }
        out.with_family = true;
        out.family_tag = tag;
        out.family_name = family->name;
        out.budget = family->budget;
        out.net_worth = family->net_worth;
        out.friends = family->friends;
    }
    out.lot_file = std::move(lot_file);
    out.save = std::move(save);
    out.thumb = std::move(thumb);
    return true;
}

bool apply_share(Content &content, Neighborhood &hood, const SharedLot &lot, const std::string &hood_name, bool plan_only,
                 ShareResult &result, std::string &error)
{
    result = ShareResult();
    result.house = lot.house;
    if (!hood.houses.count(lot.house)) {
        error = "there is no lot " + std::to_string(lot.house) + " in this neighbourhood";
        return false;
    }
    if (!plan_only && lot.lot_file.empty()) {   // (an offer has none: a plan can be made of it)
        error = "the shared lot has no lot in it";
        return false;
    }
    for (size_t i = 0; i < lot.packs.size(); i++)
        if (!lot.packs[i].files.empty())
            result.brought.push_back(int(i));
    for (const SharedLot::Kind &k : lot.kinds) {   // what the lot has that isn't here (custom content)
        if (k.file.empty() ? content.object(k.guid) != nullptr : content.file(k.file) != nullptr)
            continue;
        const bool has_pack = k.pack >= 0 && size_t(k.pack) < lot.packs.size() && k.pack < 32;
        if (has_pack && !lot.packs[size_t(k.pack)].files.empty())
            continue;   // (it comes with the lot)
        if (plan_only && has_pack && lot.packs[size_t(k.pack)].bytes > 0) {   // the sender can send it
            if (!(result.wanted & (1u << k.pack))) {
                result.wanted |= 1u << k.pack;
                result.wanted_bytes += lot.packs[size_t(k.pack)].bytes;
                result.wanted_names.push_back(lot.packs[size_t(k.pack)].name);
            }
            continue;
        }
        result.missing.push_back(k.name.empty() ? std::to_string(k.guid) : k.name);
    }
    // The family here with the arriving family's tag (an earlier share of it), and whoever lives
    // on the lot now.
    int16_t known_id = 0;
    if (lot.with_family)
        for (const auto &[id, tag] : hood.family_tags)
            if (tag == lot.family_tag && hood.family_by_id(id))
                known_id = id;
    const Family *there = hood.family_in_house(lot.house);
    const Family *known = known_id ? hood.family_by_id(known_id) : nullptr;
    for (const Family *f : { there, known })
        if (f && hood.family_away(*f)) {
            error = "the " + f->name + " family is away on a trip";
            return false;
        }
    if (there && there != known) {
        result.evicted = there->id;
        result.evicted_name = there->name;
    }
    std::vector<uint32_t> here(lot.sims.size(), 0);   // each arriving Sim's GUID here, 0: new
    if (lot.with_family) {
        result.family_name = lot.family_name;
        result.replaced = known != nullptr;
        if (known && known->house != lot.house)
            result.old_house = known->house;
        for (size_t i = 0; i < lot.sims.size(); i++) {
            here[i] = sim_of_tag(hood, lot.sims[i].tag);
            (here[i] ? result.replaced_sims : result.new_sims).push_back(lot.sims[i].name);
        }
        if (known)
            for (uint32_t guid : known->members)
                if (std::find(here.begin(), here.end(), guid) == here.end()) {
                    const ObjectInfo *info = content.object(guid);
                    result.removed_sims.push_back(info ? info->name : std::to_string(guid));
                }
    }
    for (size_t i = 0; i < lot.sims.size(); i++)   // (before anything is changed: all or nothing)
        if (!here[i] && !content.object(lot.sims[i].template_guid ? lot.sims[i].template_guid : kTemplatePerson)) {
            error = "no template here to make " + lot.sims[i].name + " from";
            return false;
        }
    if (plan_only) {
        result.family = known_id;
        return true;
    }

    // The family on the lot moves out, as the neighbourhood's eviction (do_evict): to the bin, the
    // house's worth added to its money.
    if (result.evicted)
        if (Family *f = hood.family_by_id(result.evicted)) {
            f->budget += std::max(0, f->net_worth);
            f->house = 0;
        }
    // What the neighbourhood keeps of the lot.
    hood.zoning[lot.house] = lot.zone;
    hood.bulldozed.erase(lot.house);
    hood.arrived_lots.insert(lot.house);   // (its lot's file is the sender's from now on)
    if (lot.save.empty())
        hood.lot_values.erase(lot.house);   // (never built on: the lot is its file, and worth what that says)
    else
        hood.lot_values[lot.house] = { lot.objects_value, lot.architecture_value };   // (built on: the lot is its save from now on)
    if (!lot.name.empty() || !lot.description.empty()) {
        hood.lot_texts[lot.house] = { lot.name, lot.description };
        if (!lot.name.empty())
            hood.lot_names[lot.house] = lot.name;
        if (!lot.description.empty())
            hood.lot_descs[lot.house] = lot.description;
    } else {
        hood.lot_texts.erase(lot.house);
    }
    ShareArrival arrival;
    arrival.house = lot.house;
    arrival.save_hash = lot.save.empty() ? 0 : vm::share_hash(lot.save.data(), lot.save.size());   // (0: the lot's file itself, load_lot)
    if (lot.with_family) {
        int16_t id = known_id;
        if (!id) {
            auto taken = [&](int n) {
                return std::any_of(hood.families.begin(), hood.families.end(), [&](const Family &f) { return f.id == n; });
            };
            int free_id = 1;
            while (taken(free_id))
                free_id++;
            Family f;
            f.made = true;
            f.id = int16_t(free_id);
            f.number = 1;
            for (const Family &o : hood.families)
                f.number = std::max(f.number, o.number + 1);
            hood.families.push_back(std::move(f));
            id = int16_t(free_id);
        }
        int16_t next = hood.saved_neighbor_top;
        for (const Neighbor &n : hood.neighbors)
            next = std::max(next, n.id);
        std::vector<uint32_t> members;
        std::vector<int16_t> ids;
        for (size_t i = 0; i < lot.sims.size(); i++) {
            const SharedSim &s = lot.sims[i];
            std::vector<int16_t> person = s.person_data;
            person.resize(std::max<size_t>(person.size(), 88), 0);
            uint32_t guid = here[i];
            int16_t neighbor = 0;
            if (guid) {   // its earlier version here: the same Sim, as it is now
                Neighbor *n = hood.by_guid(guid);
                neighbor = n->id;
                for (MadeSim &m : hood.made)
                    if (m.guid == guid) {
                        m.name = s.name;
                        m.bio = s.bio;
                        m.body = s.body;
                    }
                const ObjectInfo *info = content.object(guid);
                if (!info || sim_body_strings(content, *info) != s.body) {
                    n->body = s.body;
                    content.set_body_strings(guid, s.body);
                }
            } else {
                MadeSim m;
                uint32_t h = 2166136261u;
                for (char c : hood_name + "/share#" + std::to_string(s.tag))
                    h = (h ^ uint8_t(c)) * 16777619u;
                m.guid = 0xF1000000u | (h & 0xffffffu);
                auto used = [&](uint32_t g) {
                    return content.object(g) != nullptr ||
                           std::any_of(hood.made.begin(), hood.made.end(), [&](const MadeSim &k) { return k.guid == g; });
                };
                while (used(m.guid))
                    m.guid = 0xF1000000u | ((m.guid + 1) & 0xffffffu);
                m.neighbor = ++next;
                m.name = s.name;
                m.bio = s.bio;
                m.body = s.body;
                m.template_guid = s.template_guid;
                m.person_data = person;
                m.person_data[31] = m.neighbor;
                m.person_data[61] = id;
                give_made_defaults(m.person_data, &m.body);
                if (!register_made(content, &hood, m)) {
                    error = "no template to make " + s.name + " from";
                    return false;   // (the neighbourhood is part changed: the caller doesn't save it)
                }
                hood.made.push_back(m);
                guid = m.guid;
                neighbor = m.neighbor;
                hood.share_tags[guid] = s.tag;
            }
            if (Neighbor *n = hood.by_guid(guid)) {
                n->person_data = person;
                n->person_data[31] = neighbor;
                n->person_data[61] = id;
                give_made_defaults(n->person_data, &s.body);
                n->tokens = s.tokens;
            }
            members.push_back(guid);
            ids.push_back(neighbor);
            arrival.members.push_back({ s.guid, s.neighbor, guid, neighbor });
        }
        for (size_t i = 0; i < lot.sims.size(); i++)
            if (Neighbor *n = hood.by_id(ids[i])) {
                for (const auto &[other, values] : lot.sims[i].relationships)
                    if (other >= 0 && size_t(other) < ids.size() && size_t(other) != i)
                        n->relationships[ids[size_t(other)]] = values;
                // And with whoever outside the family is here too: both ways, as they were there.
                for (const SharedSim::Outside &x : lot.sims[i].outside) {
                    Neighbor *o = nullptr;
                    if (x.tag != 0) {
                        for (const auto &[guid, tag] : hood.share_tags)
                            if (tag == x.tag && std::find(members.begin(), members.end(), guid) == members.end())
                                o = hood.by_guid(guid);
                    } else if (const ObjectInfo *info = content.object(x.guid);
                               info && (character_name(*info) == x.name || info->name == x.name) &&
                               std::none_of(hood.made.begin(), hood.made.end(), [&](const MadeSim &m) { return m.guid == x.guid; })) {
                        o = hood.by_guid(x.guid);
                    }
                    if (!o || o->id == n->id)
                        continue;
                    n->relationships[o->id] = x.to;
                    if (!x.from.empty())
                        o->relationships[n->id] = x.from;
                    result.friendships++;
                }
            }
        for (Family &o : hood.families)   // (one of them counted in another family here: in this one now)
            if (o.id != id)
                o.members.erase(std::remove_if(o.members.begin(), o.members.end(),
                                               [&](uint32_t g) { return std::find(members.begin(), members.end(), g) != members.end(); }),
                                o.members.end());
        Family *f = hood.family_by_id(id);
        for (uint32_t guid : f->members)   // (the family is replaced whole: one no longer in it goes)
            if (std::find(members.begin(), members.end(), guid) == members.end())
                hood.share_tags.erase(guid);
        if (f->made || f->name.empty())
            f->name = lot.family_name;
        f->members = members;
        f->house = lot.house;
        f->budget = lot.budget;
        f->net_worth = lot.net_worth;
        f->friends = lot.friends;
        hood.family_tags[id] = lot.family_tag;
        arrival.family = id;
        result.family = id;
    }
    // The Sims the lot's objects hold (tombstones' ghosts): our number for each one who is here
    // too (one of the family that came: its number here; one of the game's own: by GUID and name;
    // one that came by a share: by tag), else 0.
    for (const SharedLot::Named &x : lot.named) {
        int16_t ours = 0;
        for (const ShareArrival::Member &m : arrival.members)
            if (m.old_neighbor == x.neighbor)
                ours = m.neighbor;
        if (!ours && x.tag != 0) {
            for (const auto &[guid, tag] : hood.share_tags)
                if (tag == x.tag)
                    if (const Neighbor *n = hood.by_guid(guid))
                        ours = n->id;
        } else if (!ours && x.guid != 0) {
            const ObjectInfo *info = content.object(x.guid);
            if (info && (character_name(*info) == x.name || info->name == x.name) &&
                std::none_of(hood.made.begin(), hood.made.end(), [&](const MadeSim &m) { return m.guid == x.guid; }))
                if (const Neighbor *n = hood.by_guid(x.guid))
                    ours = n->id;
        }
        arrival.neighbors.push_back({ x.neighbor, ours });
        result.named++;
        if (ours)
            result.named_here++;
    }
    hood.arrivals.erase(std::remove_if(hood.arrivals.begin(), hood.arrivals.end(),
                                       [&](const ShareArrival &a) { return a.house == lot.house; }),
                        hood.arrivals.end());
    hood.arrivals.push_back(std::move(arrival));
    return true;
}

} // namespace ts
