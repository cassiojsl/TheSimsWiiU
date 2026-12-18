#include "core/tls.h"
#include "core/memory_kind.h"

namespace ts {

namespace {
#if defined(__WIIU__)
ThreadLocal<MemKind> t_kind_tls{ MemKind::Other };
#define t_kind (t_kind_tls.get())
#else
thread_local MemKind t_kind = MemKind::Other;
#endif
}

const char *mem_kind_name(MemKind k)
{
    switch (k) {
    case MemKind::Other: return "other";
    case MemKind::Sprites: return "sprites";
    case MemKind::Files: return "files";
    case MemKind::FileReadBack: return "read back";
    case MemKind::Animations: return "animations";
    case MemKind::Textures: return "textures";
    case MemKind::Meshes: return "meshes";
    case MemKind::Sounds: return "sounds";
    case MemKind::ReadAhead: return "read ahead";
    case MemKind::Index: return "index";
    case MemKind::Save: return "save";
    case MemKind::Reserve: return "reserve";
    case MemKind::Interface: return "interface";
    case MemKind::Lot: return "lot";
    case MemKind::Hood: return "hood";
    case MemKind::Scene: return "scene";
    case MemKind::Game: return "game";
    case MemKind::Frame: return "frame";
    default: return "?";
    }
}

bool mem_kind_kept(MemKind k)
{
    // Only what goes within seconds, in bulk, churns: the sprites, the sprite chunks read back for
    // them, and the reserve. Sound samples, the read-ahead and a save's bytes live minutes among
    // them and broke the churn's end into pieces (the region's largest free 2.5 MB at downtown,
    // the 2026-11-05 soak); at the kept end their holes are filled again from the bottom.
    // The read-ahead too: a block of it lives seconds (until taken, or the store's oldest evicted),
    // and at the kept end those holes honeycombed it (455 free pieces, the largest 2.5 MB, 2026-11-05).
    return !(k == MemKind::Sprites || k == MemKind::FileReadBack || k == MemKind::ReadAhead || k == MemKind::Reserve);
}

MemKind current_mem_kind()
{
    return t_kind;
}

MemScope::MemScope(MemKind kind) : was_(t_kind)
{
    t_kind = kind;
}

MemScope::~MemScope()
{
    t_kind = was_;
}

} // namespace ts
