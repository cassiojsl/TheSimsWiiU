// Prints SimAntics routines (BHAVs) as readable instructions, to see what
// the game's code expects of a primitive.
//   dump_bhav <game dir> <cache file> <file.iff> <bhav id | name substring | *>
//   dump_bhav <game dir> <cache file> --find <opcode> [operand byte 0]   (every routine using it)
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>

#include "files/content.h"

namespace ts {
namespace {

const char *kPrimitives[] = {
    "sleep", "generic call", "expression", "find best interaction", "grab", "drop", "change suit", "refresh", "random number",
    "?9", "?10", "get distance to", "get direction to", "push interaction", "find best object for function",
    "breakpoint", "find location for", "idle for input", "remove object instance", "?19", "run functional tree",
    "?21", "look towards", "play sound", "old relationship", "transfer funds", "relationship", "goto relative",
    "run tree by name", "set motive deltas", "syslog", "set to next", "test object type", "?33", "?34",
    "special effect", "dialog private", "test sim interacting with", "dialog global", "dialog semiglobal",
    "?40", "set balloon headline", "create object instance", "drop onto", "animate", "goto routing slot", "snap",
    "reach", "stop all sounds", "notify out of idle", "change action string", "token operations",
};

const char *kOps[] = { ">", "<", "==", "+=", "-=", ":=", "*=", "/=", "flag set?", "set flag", "clear flag",
                       "++ <", "%=", "&=", ">=", "<=", "!=", "-- >", "push", "pop", ":= sqrt" };

const char *kScopes[] = { "my attr", "so attr", "target attr", "me", "so", "target", "global", "", "temp",
                          "param", "so id", "temp[temp]", "treead range", "so temp", "my motive",
                          "so motive", "so slot", "so motive[temp]", "my person", "so person", "my slot",
                          "so def", "so attr[param]", "room[temp0]", "neighbor in so", "local", "tuning",
                          "dynsprite[temp] of so", "treead personality", "treead min", "my person[temp]",
                          "so person[temp]", "neighbor person", "job data", "neighborhood", "so function",
                          "my type attr", "so type attr", "38", "39", "local[temp]", "so attr[temp]", "tempXL",
                          "city time", "tso time", "game time", "my list", "so list", "money32", "my lead attr",
                          "so lead attr", "my lead tile", "so lead tile", "so master def" };

std::string var(int scope, int data)
{
    if (scope == 7)
        return std::to_string(data);
    const char *s = scope < int(sizeof(kScopes) / sizeof(*kScopes)) ? kScopes[scope] : "?";
    return std::string(s) + " " + std::to_string(data);
}

void dump(Content &content, const LoadedIff &file, const IffChunk &c, const LoadedIff *global)
{
    Bhav b;
    std::string err;
    if (!parse_bhav(file.body(c), c.size, b, err))
        return;
    std::printf("BHAV %d \"%s\": %d args, %d locals\n", c.id, c.label.c_str(), b.args, b.locals);
    for (size_t i = 0; i < b.instructions.size(); i++) {
        const BhavInstruction &ins = b.instructions[i];
        const uint8_t *o = ins.operand;
        std::string what;
        if (ins.opcode >= 256) {
            const LoadedIff *f = ins.opcode >= 4096 ? &file : global;
            const IffChunk *callee = f ? f->iff.find("BHAV", ins.opcode) : nullptr;
            what = "call " + std::to_string(ins.opcode) + " \"" + (callee ? callee->label : std::string("?")) + "\"";
            char args[64];
            std::snprintf(args, sizeof args, " (%d, %d, %d, %d)", int16_t(o[0] | o[1] << 8), int16_t(o[2] | o[3] << 8),
                          int16_t(o[4] | o[5] << 8), int16_t(o[6] | o[7] << 8));
            what += args;
        } else if (ins.opcode == 2) {
            const int lhs = int16_t(o[0] | o[1] << 8), rhs = int16_t(o[2] | o[3] << 8);
            what = var(o[6], lhs) + " " + (o[5] < 21 ? kOps[o[5]] : "?") + " " + var(o[7], rhs);
        } else {
            what = ins.opcode < sizeof(kPrimitives) / sizeof(*kPrimitives) ? kPrimitives[ins.opcode]
                                                                            : "primitive " + std::to_string(ins.opcode);
        }
        auto ptr = [](int p) {
            return p == 254 ? std::string("true") : p == 255 ? std::string("false") : p == 253 ? std::string("error")
                                                                                              : std::to_string(p);
        };
        std::printf("  %2zu  %-70s  [%02x %02x %02x %02x %02x %02x %02x %02x]  T:%s F:%s\n", i, what.c_str(), o[0], o[1],
                    o[2], o[3], o[4], o[5], o[6], o[7], ptr(ins.true_pointer).c_str(), ptr(ins.false_pointer).c_str());
    }
    (void)content;
}

} // namespace
} // namespace ts

int main(int argc, char **argv)
{
    using namespace ts;
    if (argc < 5) {
        std::fprintf(stderr, "usage: %s <game dir> <cache file> <file.iff> <bhav id | name substring>\n", argv[0]);
        return 2;
    }
    Content content;
    std::string err;
    if (!content.open(argv[1], argv[2], err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    if (std::strcmp(argv[3], "--census") == 0) {
        // Every primitive the install's code uses: instructions, files, and for the multiplexed
        // ones (1 generic call, 35 special effect: byte 0; 36/38/39 dialogs: their type, byte 5); the
        // feature census (docs/FEATURES.md).
        std::map<int, std::pair<long, std::set<std::string>>> ops;
        std::map<int, std::map<int, std::pair<long, std::set<std::string>>>> subs;
        for (const std::string &name : content.names_ending(".iff")) {
            const FileRef *r = content.file(name);
            const LoadedIff *f = r ? content.load(*r) : nullptr;
            if (!f)
                continue;
            for (const IffChunk &c : f->iff.chunks) {
                Bhav b;
                std::string e;
                if (std::strcmp(c.type, "BHAV") != 0 || !parse_bhav(f->body(c), c.size, b, e))
                    continue;
                for (const BhavInstruction &ins : b.instructions) {
                    if (ins.opcode >= 256)
                        continue;
                    auto &o = ops[ins.opcode];
                    o.first++;
                    o.second.insert(name);
                    if (ins.opcode == 1 || ins.opcode == 35 || ins.opcode == 36 || ins.opcode == 38 || ins.opcode == 39) {
                        // (a dialog's type is its operand byte 5: FreeSO VMDialogOperand; the others' byte 0)
                        const bool dialog = ins.opcode >= 36;
                        auto &sub = subs[ins.opcode][ins.operand[dialog ? 5 : 0]];
                        sub.first++;
                        sub.second.insert(name);
                    }
                }
            }
        }
        for (const auto &[op, o] : ops)
            std::printf("op %3d %-28s %8ld instructions in %4zu files\n", op,
                        op < int(sizeof(kPrimitives) / sizeof(*kPrimitives)) ? kPrimitives[op] : "?", o.first, o.second.size());
        for (const auto &[op, m] : subs)
            for (const auto &[id, sub] : m) {
                std::string files;
                int k = 0;
                for (const std::string &fn : sub.second)
                    if (k++ < 3)
                        files += (files.empty() ? "" : ", ") + fn.substr(fn.find_last_of("/:") + 1);
                std::printf("op %d sub %3d: %6ld instructions in %3zu files (%s%s)\n", op, id, sub.first, sub.second.size(),
                            files.c_str(), sub.second.size() > 3 ? ", ..." : "");
            }
        return 0;
    }
    if ((std::strcmp(argv[3], "--global") == 0 && argc > 4) || (std::strcmp(argv[3], "--var") == 0 && argc > 5)) {
        // Every expression that reads or writes game global N (owner 6), or with --var <owner> <N> any
        // owner's (0 my object data, 3 the stack object's, ...): file, routine, instruction.
        const bool any_owner = std::strcmp(argv[3], "--var") == 0;
        const int owner = any_owner ? std::atoi(argv[4]) : 6;
        const int want = std::atoi(argv[any_owner ? 5 : 4]);
        for (const std::string &name : content.names_ending(".iff")) {
            const FileRef *r = content.file(name);
            const LoadedIff *f = r ? content.load(*r) : nullptr;
            if (!f)
                continue;
            for (const IffChunk &c : f->iff.chunks) {
                Bhav b;
                std::string e;
                if (std::strcmp(c.type, "BHAV") != 0 || !parse_bhav(f->body(c), c.size, b, e))
                    continue;
                for (size_t i = 0; i < b.instructions.size(); i++) {
                    const BhavInstruction &ins = b.instructions[i];
                    if (ins.opcode != 2)
                        continue;
                    const uint8_t *o = ins.operand;
                    const int lhs = int16_t(o[0] | o[1] << 8), rhs = int16_t(o[2] | o[3] << 8);
                    if ((o[6] == owner && lhs == want) || (o[7] == owner && rhs == want))
                        std::printf("%s BHAV %d \"%s\" #%zu: lhs owner %d data %d, op %d, rhs owner %d data %d\n", name.c_str(),
                                    c.id, c.label.c_str(), i, o[6], lhs, o[5], o[7], rhs);
                }
            }
        }
        return 0;
    }
    if (std::strcmp(argv[3], "--entries") == 0) {
        // Which OBJf entry points objects define (the functions the engine must call).
        std::map<int, std::pair<long, std::set<std::string>>> entries;
        for (const std::string &name : content.names_ending(".iff")) {
            const FileRef *r = content.file(name);
            const LoadedIff *f = r ? content.load(*r) : nullptr;
            if (!f)
                continue;
            for (const IffChunk &c : f->iff.chunks) {
                std::vector<ObjFunction> fns;
                std::string e;
                if (std::strcmp(c.type, "OBJf") != 0 || !parse_objf(f->body(c), c.size, fns, e))
                    continue;
                for (size_t i = 0; i < fns.size(); i++)
                    if (fns[i].action != 0 || fns[i].condition != 0) {
                        entries[int(i)].first++;
                        entries[int(i)].second.insert(name);
                    }
            }
        }
        for (const auto &[i, e] : entries) {
            std::string files;
            int k = 0;
            for (const std::string &fn : e.second)
                if (k++ < 3)
                    files += (files.empty() ? "" : ", ") + fn.substr(fn.find_last_of("/:") + 1);
            std::printf("entry %2d: %5ld objects in %4zu files (%s%s)\n", i, e.first, e.second.size(), files.c_str(),
                        e.second.size() > 3 ? ", ..." : "");
        }
        return 0;
    }
    if (std::strcmp(argv[3], "--label") == 0 && argc > 4) {   // every routine named <label> (the trees the exe runs by name: "import lot"), printed
        for (const std::string &name : content.names_ending(".iff")) {
            const FileRef *r = content.file(name);
            const LoadedIff *f = r ? content.load(*r) : nullptr;
            if (!f)
                continue;
            for (const IffChunk &c : f->iff.chunks)
                if (std::strcmp(c.type, "BHAV") == 0 && c.label == argv[4]) {
                    std::printf("== %s\n", name.c_str());
                    dump(content, *f, c, nullptr);
                }
        }
        return 0;
    }
    if (std::strcmp(argv[3], "--find") == 0) {   // every routine using primitive <opcode> [with operand byte 0 = n]
        const long opcode = std::strtol(argv[4], nullptr, 10), byte0 = argc > 5 ? std::strtol(argv[5], nullptr, 10) : -1;
        const long byte1 = argc > 6 ? std::strtol(argv[6], nullptr, 10) : -1;   // [and byte 1 = m]
        // [and any more: i=v, operand byte i equal to v]
        std::vector<std::pair<int, int>> more;
        for (int k = 7; k < argc; k++)
            if (const char *eq = std::strchr(argv[k], '='))
                more.push_back({ std::atoi(argv[k]), std::atoi(eq + 1) });
        for (const std::string &name : content.names_ending(".iff")) {
            const FileRef *r = content.file(name);
            const LoadedIff *f = r ? content.load(*r) : nullptr;
            if (!f)
                continue;
            for (const IffChunk &c : f->iff.chunks) {
                Bhav b;
                std::string e;
                if (std::strcmp(c.type, "BHAV") != 0 || !parse_bhav(f->body(c), c.size, b, e))
                    continue;
                for (size_t i = 0; i < b.instructions.size(); i++)
                    if (b.instructions[i].opcode == opcode && (byte0 < 0 || b.instructions[i].operand[0] == byte0) &&
                        (byte1 < 0 || b.instructions[i].operand[1] == byte1) &&
                        std::all_of(more.begin(), more.end(), [&](const std::pair<int, int> &m) {
                            return m.first >= 0 && m.first < 8 && b.instructions[i].operand[m.first] == m.second;
                        }))
                        std::printf("%s BHAV %d \"%s\" line %zu\n", name.c_str(), c.id, c.label.c_str(), i);
            }
        }
        return 0;
    }
    if (std::strcmp(argv[3], "--tokens") == 0) {   // every token the game's code names (Token Operations, 51): kind, guid, the object, a file using it
        std::map<std::pair<int, uint32_t>, std::pair<int, std::string>> seen;
        for (const std::string &name : content.names_ending(".iff")) {
            const FileRef *r = content.file(name);
            const LoadedIff *f = r ? content.load(*r) : nullptr;
            if (!f)
                continue;
            for (const IffChunk &c : f->iff.chunks) {
                Bhav b;
                std::string e;
                if (std::strcmp(c.type, "BHAV") != 0 || !parse_bhav(f->body(c), c.size, b, e))
                    continue;
                for (const BhavInstruction &i : b.instructions)
                    if (i.opcode == 51) {
                        const uint32_t guid = uint32_t(i.operand[4]) | uint32_t(i.operand[5]) << 8 | uint32_t(i.operand[6]) << 16 |
                                              uint32_t(i.operand[7]) << 24;
                        auto &s = seen[{ int(i.operand[1]), guid }];
                        if (s.first++ == 0)
                            s.second = name;
                    }
            }
        }
        for (const auto &[key, use] : seen) {
            const ObjectInfo *info = key.second ? content.object(key.second) : nullptr;
            std::printf("%d %08x %-44s %3d uses, %s\n", key.first, unsigned(key.second),
                        info ? (info->name.empty() ? ("[" + info->label + "]").c_str() : info->name.c_str()) : "(no object)", use.first,
                        use.second.c_str());
        }
        return 0;
    }
    const FileRef *ref = content.file(argv[3]);
    const LoadedIff *file = ref ? content.load(*ref) : nullptr;
    if (!file) {
        std::fprintf(stderr, "no %s\n", argv[3]);
        return 1;
    }
    if (std::strcmp(argv[4], "--objf") == 0) {   // the file's entry point tables (OBJf): each entry's check and action routines
        for (const IffChunk &c : file->iff.chunks) {
            std::vector<ObjFunction> fns;
            std::string e;
            if (std::strcmp(c.type, "OBJf") != 0 || !parse_objf(file->body(c), c.size, fns, e))
                continue;
            std::printf("OBJf %d \"%s\"\n", c.id, c.label.c_str());
            for (size_t i = 0; i < fns.size(); i++)
                if (fns[i].action != 0 || fns[i].condition != 0)
                    std::printf("  entry %2zu: check %d, action %d\n", i, int(fns[i].condition), int(fns[i].action));
        }
        return 0;
    }
    if (std::strcmp(argv[4], "--strings") == 0) {   // the file's STR# tables (one by id with a 6th argument), English
        const long want = argc > 5 ? std::strtol(argv[5], nullptr, 10) : -1;
        for (const IffChunk &c : file->iff.chunks) {
            const char *kind = argc > 6 ? argv[6] : "STR#";   // (a 7th argument names another string chunk: TTAs, CTSS)
            if (std::strcmp(c.type, kind) != 0 || (want >= 0 && c.id != want))
                continue;
            StringTable t;
            std::string e;
            if (!parse_str(file->body(c), c.size, t, e)) {
                std::printf("STR# %d \"%s\": %s\n", c.id, c.label.c_str(), e.c_str());
                continue;
            }
            std::printf("STR# %d \"%s\" (format %d, %zu items)\n", c.id, c.label.c_str(), int(t.format), t.items.size());
            for (size_t i = 0; const std::string *s = t.get(i); i++)
                std::printf("  %3zu  %s\n", i, s->c_str());
        }
        return 0;
    }
    const FileRef *gref = content.file("global.iff");
    const LoadedIff *global = gref ? content.load(*gref) : nullptr;
    char *end = nullptr;
    const long id = std::strtol(argv[4], &end, 10);
    for (const IffChunk &c : file->iff.chunks) {
        if (std::strcmp(c.type, "BHAV") != 0)
            continue;
        if (std::strcmp(argv[4], "*") == 0 || (*end == 0 ? c.id == id : c.label.find(argv[4]) != std::string::npos))
            dump(content, *file, c, global);
    }
    return 0;
}
