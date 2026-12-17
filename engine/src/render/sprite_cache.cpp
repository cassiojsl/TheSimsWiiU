#include "render/sprite_cache.h"
#include "core/memory_kind.h"
#include "core/env.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstring>

#include "core/bmp.h"

namespace ts {

const Image *SpriteCache::any(const FileRef &file, uint16_t id, uint32_t frame)
{
    return decode(file, id, frame, false);
}

const Image *SpriteCache::spr(const FileRef &file, uint16_t id, uint32_t frame)
{
    return decode(file, id, frame, true);
}

const Image *SpriteCache::indices(const FileRef &file, uint16_t id, uint32_t frame)
{
    bool fresh = false;
    Image &img = made("indices " + file.path + " " + std::to_string(file.offset) + " " + std::to_string(id) + " " +
                          std::to_string(frame),
                      fresh);
    if (!fresh)
        return img.width ? &img : nullptr;
    static const Palette grey = [] {
        Palette p;
        for (uint32_t i = 0; i < 256; i++)
            p.colors.push_back(0xff000000u | i << 16 | i << 8 | i);
        return p;
    }();
    const LoadedIff *f = content_.load(file);
    const IffChunk *chunk = f ? f->iff.find("SPR2", id) : nullptr;
    std::vector<uint8_t> read_back;
    const uint8_t *body = chunk ? f->body(*chunk) : nullptr;
    if (chunk && !body && content_.chunk_bytes(*f, *chunk, read_back))
        body = read_back.data();
    Spr2 s;
    std::string err;
    if (!body || !parse_spr2(body, chunk->size, s, err) || s.frames.empty() ||
        !decode_spr2_frame(s.frames[std::min<size_t>(frame, s.frames.size() - 1)], &grey, img, err))
        img = Image();
    return img.width ? &img : nullptr;
}

const Image *SpriteCache::decode(const FileRef &file, uint16_t id, uint32_t frame, bool spr_only)
{
    MemScope scope(MemKind::Sprites);   // (placed and counted as such on the Vita: core/memory_kind.h)
    Key key{ file.path, file.offset, id, frame, spr_only };
    {
        std::lock_guard<std::mutex> hold(lock_);
        auto it = frames_.find(key);
        if (it != frames_.end() && (!it->second.width || it->second.has_pixels()))
            return it->second.width ? &it->second : nullptr;
        // (Its pixels let go by a trim: decoded again below, into the same Image.)
    }
    // Decoded outside the lock (the threads' work), kept under it: another thread may have decoded
    // the same meanwhile (fifty of a shop's shelf), whose copy is then the one kept. An Image once
    // made keeps its address for the cache's life (a trim lets go of its pixels only): a draw list
    // still pointing at one draws nothing instead of reading freed memory (the 2026-11-05 crashes,
    // "pictures of impossible sizes").
    auto keep = [&](Image &&made) -> const Image * {
        std::lock_guard<std::mutex> hold(lock_);
        auto [it, inserted] = frames_.try_emplace(key, std::move(made));
        if (!inserted && it->second.width && !it->second.has_pixels() && made.has_pixels())
            it->second = std::move(made);   // (refilled; another thread may have refilled it first)
        return it->second.width ? &it->second : nullptr;
    };
    Image img;
    const LoadedIff *f = content_.load(file);
    if (!f)
        return keep(Image());
    std::string err;
    bool ok = false;
    // (A file kept with its sprites taken out to save memory: the chunk read back from the card.)
    std::vector<uint8_t> read_back;
    auto bytes_of = [&](const IffChunk &c) -> const uint8_t * {
        if (const uint8_t *b = f->body(c))
            return b;
        return content_.chunk_bytes(*f, c, read_back) ? read_back.data() : nullptr;
    };
    if (const IffChunk *spr2_chunk = spr_only ? nullptr : f->iff.find("SPR2", id)) {
        Spr2 s;
        const uint8_t *body = bytes_of(*spr2_chunk);
        if (body && parse_spr2(body, spr2_chunk->size, s, err) && !s.frames.empty()) {
            const Spr2Frame &fr = s.frames[std::min<size_t>(frame, s.frames.size() - 1)];
            auto pal = f->palettes.find(fr.palette_id);
            ok = decode_spr2_frame(fr, pal == f->palettes.end() ? nullptr : &pal->second, img, err);
        }
    } else if (const IffChunk *spr_chunk = f->iff.find("SPR#", id)) {
        Spr s;
        const uint8_t *body = bytes_of(*spr_chunk);
        if (body && parse_spr(body, spr_chunk->size, s, err) && !s.frames.empty() &&
            (!spr_only || frame < s.frames.size())) {
            auto pal = f->palettes.find(s.palette_id);
            const SprFrame &fr = s.frames[std::min<size_t>(frame, s.frames.size() - 1)];
            ok = decode_spr_frame(fr, pal == f->palettes.end() ? nullptr : &pal->second, img, err);
        }
    }
    if (!ok)
        img = Image();
    return keep(std::move(img));
}

const Image *SpriteCache::masked(const Image &paper, const Image &mask)
{
    MemScope scope(MemKind::Sprites);   // (a wall face goes with the sprites: 16 MB of them sat among the kept, 2026-11-05)
    auto key = std::make_pair(&paper, &mask);
    std::lock_guard<std::mutex> hold(lock_);   // (made under the lock: a mask is quick)
    auto it = masked_.find(key);
    if (it != masked_.end() && it->second.has_pixels())
        return &it->second;
    if (!paper.has_pixels() || !mask.has_pixels())   // (theirs let go too: made again once they're back)
        return nullptr;
    Image &out = masked_[key];
    out.width = std::min(paper.width, mask.width);
    out.height = std::min(paper.height, mask.height);
    out.rgba.assign(size_t(out.width) * out.height, 0);
    // The paper's own see-through pixels stay see-through: the bare studs the wall tool drags (walls.iff
    // pattern 255) are mostly gaps, which came out black. Opaque papers are as before.
    // TS_PAPER_ALPHA_OLD=1: the shape's alpha alone, as before.
    static const bool paper_alpha_old = TS_ENV("TS_PAPER_ALPHA_OLD") != nullptr;
    for (int y = 0; y < out.height; y++)
        for (int x = 0; x < out.width; x++) {
            uint32_t a = mask.rgba[size_t(y) * mask.width + x] >> 24;
            if (!paper_alpha_old)
                a = std::min(a, paper.rgba[size_t(y) * paper.width + x] >> 24);
            if (a)
                out.rgba[size_t(y) * out.width + x] = (paper.rgba[size_t(y) * paper.width + x] & 0x00ffffffu) | a << 24;
        }
    return &out;
}

const Image *SpriteCache::loose_bmp(const std::string &path)
{
    std::lock_guard<std::mutex> hold(lock_);   // (read under the lock: roof textures, a few)
    auto it = loose_.find(path);
    if (it != loose_.end())
        return it->second.width ? &it->second : nullptr;
    Image &img = loose_[path];
    std::vector<uint8_t> bytes;
    std::string err;
    if (!read_file(content_.root() + "/" + path, bytes) || !decode_bmp(bytes.data(), bytes.size(), img, err))
        img = Image();
    return img.width ? &img : nullptr;
}

std::vector<const Image *> SpriteCache::keep_only(const std::unordered_set<const Image *> &drawn)
{
    // Every wall face and what it was made from stays, drawn now or not, and so do the walls' and
    // floors' own sprites (walls.iff, floors.iff): a camera turn needs the other angles' at once,
    // and read back from the card and decoded again they were 170-640 ms of a turn at Solana
    // (the scene rebuild's walls). A lot's patterns are few: a few megabytes at most.
    std::unordered_set<const Image *> used = drawn;
    for (const auto &[key, img] : masked_) {
        used.insert(&img);
        used.insert(key.first);
        used.insert(key.second);
    }
    {
        std::lock_guard<std::mutex> hold(lock_);
        used.insert(pinned_.begin(), pinned_.end());   // (the floors' pictures: pin())
    }
    // (And the expansions' patterns, GameData/Floors/... and GameData/Walls/...: the floor and wall
    // painters keep their sprite pointers through trims, and a restaurant's floor let go showed
    // grass, 2026-11-05.)
    auto base_art = [](const Key &key) {
        std::string path = std::get<0>(key);
        for (char &ch : path)
            ch = ch == '\\' ? '/' : char(std::tolower(static_cast<unsigned char>(ch)));
        for (const char *name : { "walls.iff", "floors.iff", ".flr", ".wll" }) {
            const size_t n = std::strlen(name);
            if (path.size() >= n && path.compare(path.size() - n, n, name) == 0)
                return true;
        }
        return path.find("/floors/") != std::string::npos || path.find("/walls/") != std::string::npos;
    };
    std::vector<const Image *> gone;
    std::unordered_set<const Image *> gone_set;
    // The pixels go, the Image stays (its address is what draw lists hold): see decode().
    auto let_go = [](Image &img) {
        std::vector<uint32_t>().swap(img.rgba);
        std::vector<uint8_t>().swap(img.depth);
    };
    for (auto &[key, img] : frames_)
        if (img.width && img.has_pixels() && !used.count(&img) && !base_art(key)) {   // (failed ones, empty, stay: no retrying)
            gone.push_back(&img);
            gone_set.insert(&img);
            let_go(img);
        }
    // Wall faces: theirs, and any made from an image let go (their key names it).
    for (auto &[key, img] : masked_)
        if (img.has_pixels() && (!used.count(&img) || gone_set.count(key.first) || gone_set.count(key.second))) {
            gone.push_back(&img);
            let_go(img);
        }
    for (auto &[key, img] : made_)
        if (img.has_pixels() && !used.count(&img)) {
            gone.push_back(&img);
            let_go(img);
        }
    return gone;
}

unsigned SpriteCache::next_generation()
{
    static std::atomic<unsigned> last{ 0 };
    return ++last;
}

void drop_poses();   // (lot_painter.h: poses under way read the characters' library, which may go here)

void SpriteCache::clear(bool keep_characters)
{
    drop_poses();
    generation_ = next_generation();
    pinned_.clear();
    frames_.clear();
    masked_.clear();
    loose_.clear();
    made_.clear();
    if (!keep_characters)
        characters_ = std::make_unique<CharacterLibrary>(content_);
}

} // namespace ts
