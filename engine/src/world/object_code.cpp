#include "world/object_code.h"

#include <set>
#include <vector>

namespace ts {

namespace {

// SimAntics primitive 2, Expression: lhs data, rhs data, signed, operator, lhs scope, rhs scope.
constexpr uint16_t kExpression = 2;
constexpr int kSetFlag = 9;
constexpr int kScopeMyObject = 3, kScopeLiteral = 7;
// BHAV ids: below 256 primitives, then global.iff, the object's own file, its semi-global file.
constexpr uint16_t kFirstGlobal = 256, kFirstPrivate = 4096, kFirstSemiGlobal = 8192;
constexpr int kMaxDepth = 16;

struct Scan {
    Content &content;
    const FileRef &own;
    const FileRef *semi_global;
    const FileRef *global;
    int field, flag;
    std::set<std::pair<int, uint16_t>> seen;

    bool visit(uint16_t id, int depth)
    {
        if (id < kFirstGlobal || depth > kMaxDepth)
            return false;
        const int scope = id >= kFirstSemiGlobal ? 2 : id >= kFirstPrivate ? 1 : 0;
        const FileRef *file = scope == 2 ? semi_global : scope == 1 ? &own : global;
        if (!file || !seen.insert({ scope, id }).second)
            return false;
        const LoadedIff *f = content.load(*file);
        const IffChunk *c = f ? f->iff.find("BHAV", id) : nullptr;
        Bhav bhav;
        std::string err;
        if (!c || !parse_bhav(f->body(*c), c->size, bhav, err))
            return false;
        for (const BhavInstruction &in : bhav.instructions) {
            if (in.opcode == kExpression) {
                const int lhs = int16_t(in.operand[0] | in.operand[1] << 8);
                const int rhs = int16_t(in.operand[2] | in.operand[3] << 8);
                if (in.operand[5] == kSetFlag && in.operand[6] == kScopeMyObject && lhs == field &&
                    in.operand[7] == kScopeLiteral && rhs == flag)
                    return true;
            } else if (visit(in.opcode, depth + 1)) {
                return true;
            }
        }
        return false;
    }
};

} // namespace

bool ObjectCode::sets_own_flag(const ObjectInfo &info, int field, int flag)
{
    auto key = std::make_pair(info.guid, field << 8 | flag);
    auto it = cache_.find(key);
    if (it != cache_.end())
        return it->second;

    Scan scan{ content_, info.ref, info.semi_global.empty() ? nullptr : content_.file(info.semi_global + ".iff"),
               content_.file("global.iff"), field, flag, {} };
    std::vector<uint16_t> entries;
    for (Objd::Field f : { Objd::BhavInit, Objd::BhavMain, Objd::BhavLoad, Objd::BhavPlace, Objd::BhavUserPlace,
                           Objd::BhavWallAdjacencyChanged, Objd::BhavRoomChange, Objd::BhavLevelInfo })
        entries.push_back(info.objd.get(f));
    if (const LoadedIff *file = content_.load(info.ref))
        if (const IffChunk *c = file->iff.find("OBJf", info.objd_id)) {
            std::vector<ObjFunction> functions;
            std::string err;
            if (parse_objf(file->body(*c), c->size, functions, err))
                for (const ObjFunction &fn : functions) {
                    entries.push_back(fn.condition);
                    entries.push_back(fn.action);
                }
        }
    bool found = false;
    for (uint16_t id : entries)
        if ((found = scan.visit(id, 0)))
            break;
    return cache_[key] = found;
}

} // namespace ts
