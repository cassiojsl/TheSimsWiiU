// Decoded sprite frames, kept for as long as the cache lives so draw lists
// can point at them. Also holds wall faces (a wallpaper cut to a wall shape).
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <mutex>

#include "files/content.h"
#include "world/characters.h"

#include <unordered_set>
#include <vector>

namespace ts {

class SpriteCache {
public:
    explicit SpriteCache(Content &content) : content_(content), characters_(std::make_unique<CharacterLibrary>(content)) {}

    // The people's 3D content; its textures live as long as this cache.
    CharacterLibrary &characters() { return *characters_; }

    // SPR2 `id` of the file, or SPR# when there's no SPR2 with that id. The
    // frame index is clamped to the sprite's last frame. Null if it can't decode.
    const Image *any(const FileRef &file, uint16_t id, uint32_t frame);
    // SPR# only; null if `frame` doesn't exist.
    const Image *spr(const FileRef &file, uint16_t id, uint32_t frame);
    // SPR2 `id`'s frame with each pixel's palette index as its grey (r = g = b = index), for
    // sprites whose indices are values (floors.iff's shadows: the index is the brightness).
    const Image *indices(const FileRef &file, uint16_t id, uint32_t frame);
    // A loose .bmp file, by its path relative to the install (roof textures).
    const Image *loose_bmp(const std::string &path);
    // `paper`'s colours where `mask` is opaque, with the mask's alpha.
    const Image *masked(const Image &paper, const Image &mask);
    // A picture made from others (an object's layers merged), by a key naming what went in:
    // `fresh` true when it's new and must be filled in. Kept until clear().
    Image &made(const std::string &key, bool &fresh)
    {
        std::lock_guard<std::mutex> hold(lock_);
        auto [it, inserted] = made_.try_emplace(key);
        fresh = inserted || !it->second.has_pixels();   // (or its pixels let go by a trim: filled in again)
        return it->second;
    }
    // Held by a caller of made() from asking to filling in what's fresh: objects are drawn afresh
    // on three threads (compose_frame), and two of the same object would otherwise fill in, or
    // read half filled in, the same merged picture.
    std::mutex &merge_lock() { return merge_lock_; }

    // `keep_characters`: a lot left on a trip still has VMs pointing at these animations.
    void clear(bool keep_characters = false);
    // Counts the clears: a pointer to a wall face or its sprites (kept through the trims) is good
    // while this is the same (the wall painter's own table of faces).
    unsigned generation() const { return generation_; }
    // A number no other cache has had (each cache, and each clear, a new one): the wall painter's
    // table of faces is one for all painters, and caches each starting at 0 matched one another. A
    // build mode catalogue picture's painter (its own cache, thrown away after) left faces in the
    // table that the next picture's took for its own: the Vita's crash going into build mode
    // (Whitewash Wall, then Mephitol Wall, both custom wallpapers at the same pattern number), 2026-11-06.
    static unsigned next_generation();
    // Lets go of every decoded image not in `used` (what the caller's draws still point at),
    // returning the ones let go (whatever else keeps a pointer to them must forget it).
    std::vector<const Image *> keep_only(const std::unordered_set<const Image *> &used);
    // An image kept through every trim (until clear()): the floors' pictures, which the floor painter
    // keeps pointers to by pattern and zoom. Kept by their file's name before (".flr", "/floors/"),
    // which the expansions' floors inside their archives don't have: downtown's let go at a zoom
    // change came back empty, the diner's floor drawn as the grass under it (the user, 2026-11-07).
    void pin(const Image *img)
    {
        std::lock_guard<std::mutex> hold(lock_);
        pinned_.insert(img);
    }
    // The decoded images with their pixels (an Image whose pixels a trim let go stays, empty).
    size_t size() const
    {
        size_t n = 0;
        for (const auto &e : frames_)
            n += e.second.has_pixels() ? 1 : 0;
        for (const auto &e : masked_)
            n += e.second.has_pixels() ? 1 : 0;
        return n;
    }
    // Memory held by the decoded images.
    size_t bytes() const
    {
        size_t n = 0;
        auto add = [&](const Image &i) { n += i.rgba.size() * 4 + i.depth.size(); };
        for (const auto &e : frames_)
            add(e.second);
        for (const auto &e : masked_)
            add(e.second);
        for (const auto &e : loose_)
            add(e.second);
        for (const auto &e : made_)
            add(e.second);
        return n;
    }

private:
    using Key = std::tuple<std::string, uint64_t, uint16_t, uint32_t, bool>;
    const Image *decode(const FileRef &file, uint16_t id, uint32_t frame, bool spr_only);

    Content &content_;
    unsigned generation_ = next_generation();
    std::mutex lock_;         // the maps (decoding goes on outside it: the threads' work)
    std::mutex merge_lock_;
    std::map<Key, Image> frames_;   // empty image: tried and failed
    std::map<std::pair<const Image *, const Image *>, Image> masked_;
    std::map<std::string, Image> loose_;
    std::map<std::string, Image> made_;
    std::unordered_set<const Image *> pinned_;
    std::unique_ptr<CharacterLibrary> characters_;
};

} // namespace ts
