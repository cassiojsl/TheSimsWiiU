// What an allocation is for, told by the subsystem making it (a scope on its thread), so the
// Vita's allocator can place it by how long it lives and the memory log can say what holds the
// memory. The churn (decoded sprites, read-ahead, sound samples, a save's bytes) is let go within
// seconds or at a trim; everything else counts as kept, the untagged too (an untagged block that
// lives a lot's life placed among the churn would pin a sliver there for good). Mixed in one
// region, the kept ones pinned slivers between the churn: with every sprite let go, 20 MB free
// lay in pieces of 0.6 MB and a 1 MB canvas could not be had (the 2026-11-05 downtown freeze).
#pragma once

#include <cstdint>

namespace ts {

enum class MemKind : uint8_t {
    Other = 0,
    Sprites,        // decoded pictures (SpriteCache)
    Files,          // object files' bytes (Content)
    FileReadBack,   // a file's sprite chunk read back after a trim (LoadedIff::loose)
    Animations,     // keyframes (CharacterLibrary)
    Textures,       // people's textures
    Meshes,         // people's meshes, skeletons, suits
    Sounds,         // decoded samples
    ReadAhead,      // the background reader's bytes
    Index,          // the install's index
    Save,           // a save being written
    Reserve,        // the region's reserve (big_blocks)
    Interface,      // the interface's art (UiArt)
    Lot,            // a lot's own data (load_lot)
    Hood,           // the neighbourhood (load_neighborhood)
    Scene,          // the scene's draw lists and grass (Viewer::rebuild)
    Game,           // the game's thread (Vm::tick)
    Frame,          // the main thread's frame (compose, the interface, drawing)
    Count
};

const char *mem_kind_name(MemKind k);
// Whether allocations of this kind are kept (placed from the bottom, apart from the churn).
bool mem_kind_kept(MemKind k);
// The kind the calling thread allocates under now (Other outside any scope).
MemKind current_mem_kind();

// Allocations made on this thread while it lives are of the given kind.
class MemScope {
public:
    explicit MemScope(MemKind kind);
    ~MemScope();
    MemScope(const MemScope &) = delete;
    MemScope &operator=(const MemScope &) = delete;

private:
    MemKind was_;
};

} // namespace ts
