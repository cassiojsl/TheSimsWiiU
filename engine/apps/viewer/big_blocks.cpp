#include "big_blocks.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <vector>

namespace ts {

void BigBlocks::init(void *base, size_t size)
{
    char *b = static_cast<char *>(base);
    const uintptr_t at = (reinterpret_cast<uintptr_t>(b) + 15) & ~uintptr_t(15);
    size -= size_t(at - reinterpret_cast<uintptr_t>(b));
    size -= size % kGrain;
    if (size < kGrain || size > 0xffffffffu)
        return;
    base_ = reinterpret_cast<char *>(at);
    end_ = base_ + size;
    Block *all = reinterpret_cast<Block *>(base_);
    all->size = uint32_t(size);
    all->prev_size = 0;
    all->free = 1;
    all->kind = 0;
    all->kept = 0;
    all->site = 0;
    free_ = nullptr;
    link(all);
}

BigBlocks::Block *BigBlocks::next_of(Block *b) const
{
    char *n = reinterpret_cast<char *>(b) + b->size;
    return n < end_ ? reinterpret_cast<Block *>(n) : nullptr;
}

BigBlocks::Block *BigBlocks::prev_of(Block *b) const
{
    return b->prev_size ? reinterpret_cast<Block *>(reinterpret_cast<char *>(b) - b->prev_size) : nullptr;
}

void BigBlocks::link(Block *b)
{
    b->next_free() = free_;
    b->prev_free() = nullptr;
    if (free_)
        free_->prev_free() = b;
    free_ = b;
}

void BigBlocks::unlink(Block *b)
{
    if (b->prev_free())
        b->prev_free()->next_free() = b->next_free();
    else
        free_ = b->next_free();
    if (b->next_free())
        b->next_free()->prev_free() = b->prev_free();
}

void *BigBlocks::alloc(size_t size, MemKind kind, uint32_t site)
{
    if (!base_ || size > size_t(end_ - base_))
        return nullptr;
    const size_t need = (size + sizeof(Block) + kGrain - 1) / kGrain * kGrain;
    // Placed by size, since 2026-11-05 afternoon: the small blocks (under 1 MB: sprites, sounds,
    // most files, animations, textures) take the lowest free block that fits, from its bottom; the
    // big ones (canvases, layers, draw lists, whole files) the highest, from its top. Placing by how
    // long they lived (kept kinds low, churn high) honeycombed the low end all the same: sounds,
    // files and animations come and go at lot changes and trims (56 MB free in 441 pieces, the
    // largest 2.8, downtown). Among small blocks the holes are small and the small churn fills them
    // again; at the top only big blocks are made and freed, so its free pieces are big.
    const bool kept = need < kTopSize;
    std::lock_guard<std::mutex> hold(lock_);
    Block *pick = nullptr;
    for (Block *b = free_; b; b = b->next_free())
        if (b->size >= need && (!pick || (kept ? b < pick : b > pick)))
            pick = b;
    if (!pick)
        return nullptr;
    unlink(pick);
    Block *made = pick;
    if (pick->size - need >= kGrain) {   // the rest stays free
        if (kept) {
            Block *rest = reinterpret_cast<Block *>(reinterpret_cast<char *>(pick) + need);
            rest->size = uint32_t(pick->size - need);
            rest->prev_size = uint32_t(need);
            rest->free = 1;
            rest->kind = 0;
            rest->kept = 0;
            rest->site = 0;
            if (Block *after = next_of(rest))
                after->prev_size = rest->size;
            pick->size = uint32_t(need);
            link(rest);
        } else {
            // The block made at the top of the free one; the free one, shorter, stays where it is.
            const uint32_t rest_size = uint32_t(pick->size - need);
            made = reinterpret_cast<Block *>(reinterpret_cast<char *>(pick) + rest_size);
            made->size = uint32_t(need);
            made->prev_size = rest_size;
            if (Block *after = next_of(made))
                after->prev_size = made->size;
            pick->size = rest_size;
            link(pick);
        }
    }
    made->free = 0;
    made->kind = uint8_t(kind);
    made->kept = kept ? 1 : 0;
    made->site = site;
    used_ += made->size;
    return made + 1;
}

void BigBlocks::free(void *p)
{
    Block *b = static_cast<Block *>(p) - 1;
    std::lock_guard<std::mutex> hold(lock_);
    used_ -= b->size;
    b->free = 1;
    b->kind = 0;
    b->kept = 0;
    if (Block *after = next_of(b); after && after->free) {   // joined with the free neighbours
        unlink(after);
        b->size += after->size;
    }
    if (Block *before = prev_of(b); before && before->free) {
        unlink(before);
        before->size += b->size;
        b = before;
    }
    if (Block *after = next_of(b))
        after->prev_size = b->size;
    link(b);
}

size_t BigBlocks::largest_free()
{
    std::lock_guard<std::mutex> hold(lock_);
    size_t largest = 0;
    for (Block *b = free_; b; b = b->next_free())
        if (b->size > largest)
            largest = b->size;
    return largest;
}

BigBlocks::Stats BigBlocks::stats()
{
    Stats s;
    std::lock_guard<std::mutex> hold(lock_);
    if (!base_)
        return s;
    s.size = size_t(end_ - base_);
    s.used = used_;
    for (Block *b = reinterpret_cast<Block *>(base_); b; b = next_of(b)) {
        s.blocks++;
        if (b->free) {
            s.free_blocks++;
            if (b->size > s.largest_free)
                s.largest_free = b->size;
            continue;
        }
        (b->kept ? s.kept : s.churn) += b->size;
        const size_t k = b->kind < uint8_t(MemKind::Count) ? b->kind : 0;
        s.by_kind[k] += b->size;
        s.count_by_kind[k]++;
    }
    return s;
}

std::string BigBlocks::top_sites(int count, uintptr_t base)
{
    std::map<uint32_t, std::pair<size_t, int>> by_site;
    {
        std::lock_guard<std::mutex> hold(lock_);
        for (Block *b = reinterpret_cast<Block *>(base_); b; b = next_of(b))
            if (!b->free && b->kind == uint8_t(MemKind::Other)) {
                by_site[b->site].first += b->size;
                by_site[b->site].second++;
            }
    }
    std::vector<std::pair<size_t, uint32_t>> order;
    for (const auto &[site, held] : by_site)
        order.emplace_back(held.first, site);
    std::sort(order.rbegin(), order.rend());
    std::string out;
    char item[64];
    for (size_t i = 0; i < order.size() && int(i) < count; i++) {
        std::snprintf(item, sizeof item, "%s%.1f MB (%d) at %+ld", i ? ", " : "", order[i].first / 1048576.0,
                      by_site[order[i].second].second, long(uintptr_t(order[i].second) - base));
        out += item;
    }
    return out;
}

bool BigBlocks::check()
{
    std::lock_guard<std::mutex> hold(lock_);
    size_t walked = 0, free_bytes = 0;
    int free_walked = 0;
    uint32_t prev = 0;
    bool prev_free = false;
    for (Block *b = reinterpret_cast<Block *>(base_); b; b = next_of(b)) {
        if (b->size < kGrain || b->size % kGrain || b->prev_size != prev || (b->free && prev_free)) {
            std::printf("big blocks: broken at +%lu (size %u, prev %u/%u, free %u after free %d)\n",
                        (unsigned long)(reinterpret_cast<char *>(b) - base_), b->size, b->prev_size, prev, unsigned(b->free),
                        int(prev_free));
            return false;
        }
        walked += b->size;
        if (b->free) {
            free_walked++;
            free_bytes += b->size;
        }
        prev = b->size;
        prev_free = b->free != 0;
    }
    int listed = 0;
    for (Block *b = free_; b; b = b->next_free())
        listed++;
    if (walked != size_t(end_ - base_) || listed != free_walked || free_bytes + used_ != walked) {
        std::printf("big blocks: sums wrong (walked %lu of %lu, %d listed of %d free, used %lu)\n",
                    (unsigned long)walked, (unsigned long)(end_ - base_), listed, free_walked, (unsigned long)used_);
        return false;
    }
    return true;
}

} // namespace ts
