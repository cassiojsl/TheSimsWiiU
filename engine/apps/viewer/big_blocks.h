// A region of its own for the big allocations (operator new of the big size and more: pictures,
// files, sound samples, draw lists), apart from the heap the small, long-lived things live in.
// Mixed in one heap, the small ones pinned the gaps between the big ones: over a 47-minute session
// on the Vita the heap's biggest free piece fell from 77 MB to ~1 MB with 90 MB free, and a 1.37 MB
// draw list could no longer be had (the 2026-10-29 freeze). Here the big ones only break up among
// themselves, and freed neighbours join again.
//
// Placed by how long they live (core/memory_kind.h): the kept kinds (files, animations, textures)
// from the bottom up, the churn (sprites, read-ahead, canvases) from the top down, the free middle
// between. Kept blocks among the churn pinned slivers: with every sprite let go, the region had 20 MB
// free in pieces of 0.6 MB and no 1 MB piece (the 2026-11-05 downtown freeze). Now letting the churn
// go gives the top back whole.
#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>

#include "core/memory_kind.h"

namespace ts {

class BigBlocks {
public:
    static constexpr size_t kGrain = size_t(1) << 10;   // blocks are whole grains (and at least one; 4 KB to 2026-11-05: 16 KB blocks now)
    static constexpr size_t kTopSize = size_t(1) << 20;   // this size and more is placed from the top (alloc)

    // The region: `size` bytes at `base` (taken from the heap at start-up, kept for good).
    void init(void *base, size_t size);
    bool ready() const { return base_ != nullptr; }
    bool contains(const void *p) const { return p >= base_ && p < end_; }
    // Null when no free block is big enough (the caller decides what then). A kept kind's block is
    // the lowest that fits, a churn kind's the highest.
    // `site`: who asked (operator new's return address), kept in the header for the sites census.
    void *alloc(size_t size, MemKind kind = MemKind::Other, uint32_t site = 0);
    void free(void *p);

    // A block's size (the header in), for a pointer alloc gave; and its kind.
    static size_t size_of(const void *p) { return (static_cast<const Block *>(p) - 1)->size; }
    static MemKind kind_of(const void *p) { return MemKind((static_cast<const Block *>(p) - 1)->kind); }
    size_t used() const { return used_; }   // (read without the lock: a figure for the log)
    // The biggest free block now (the free list walked under the lock: cheap).
    size_t largest_free();
    struct Stats {
        size_t size = 0, used = 0, largest_free = 0;
        size_t kept = 0, churn = 0;   // bytes held by the kept kinds and the rest
        size_t by_kind[size_t(MemKind::Count)] = {};
        int count_by_kind[size_t(MemKind::Count)] = {};
        int blocks = 0, free_blocks = 0;
    };
    Stats stats();
    // Debug: the biggest allocation sites of the untagged ("other") blocks, "bytes@site" each, for
    // arm-vita-eabi-addr2line against heap_in_use's address (the memory line's offsets).
    std::string top_sites(int count, uintptr_t base);
    // Debug: every block walked, the sizes and links checked; false (and a line why) if broken.
    bool check();

private:
    struct Block {
        uint32_t size;        // the whole block, header in, in bytes
        uint32_t prev_size;   // the block before's (0: the first)
        uint16_t free;
        uint8_t kind;         // MemKind
        uint8_t kept;         // placed from the bottom (a kept kind)
        uint32_t site;        // who asked (debug)
        // Free blocks only, in the body: the free list.
        Block *&next_free() { return reinterpret_cast<Block **>(this + 1)[0]; }
        Block *&prev_free() { return reinterpret_cast<Block **>(this + 1)[1]; }
    };
    static_assert(sizeof(Block) == 16, "the header keeps bodies 16-byte aligned");
    Block *next_of(Block *b) const;
    Block *prev_of(Block *b) const;
    void link(Block *b);
    void unlink(Block *b);

    char *base_ = nullptr, *end_ = nullptr;
    Block *free_ = nullptr;
    size_t used_ = 0;
    std::mutex lock_;
};

} // namespace ts
