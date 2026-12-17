// Every suit there is a name for, asked of the people's library, with what it found: to compare the search
// through the files (TS_SUIT_TABLE_OFF=1) with the table's (files/content.h, suit_files) name by name, and to
// count what each costs (the library's own "suit search:" line).
//
// usage: suit_test <game dir> <index cache> all       one library, every name: "= name -> what was found"
//        suit_test <game dir> <index cache> fresh     a library made anew for each name (each search at its full cost)
//        suit_test <game dir> <index cache> threads   one library, four threads asking at once, against one alone
//        suit_test <game dir> <index cache> ask <name>...   each name given, asked of a library of its own
//        suit_test <game dir> <index cache> pose [suit] [busy]
//            Sims posed on three threads from a library that has read nothing, each holding `suit` (default
//            "suit-spatula-left"), while a fourth asks the library for the marker's mesh every 2 ms as the
//            drawing does, and says how long it waited at the longest. `busy`: a fifth reads the objects'
//            files whole meanwhile (the catalogue's descriptions). With TS_CARD_MS for a card's speed.
//            TS_TEST_TRIM=1: another lets go of every texture over and over meanwhile (the trims), and each
//            Sim is posed TS_TEST_ROUNDS times (default 1).
//
// The names: every suit in every character file; "suit-" with each accessory file's name; every string of
// every object's STR# 304 (the accessories its code asks for); and names nothing has.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "core/strings.h"
#include "files/character.h"
#include "files/chunks.h"
#include "files/content.h"
#include "files/install.h"
#include "render/sim_painter.h"
#include "world/characters.h"

namespace {

bool ends_with(const std::string &s, const char *tail)
{
    const size_t n = std::strlen(tail);
    return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
}

std::vector<std::string> gather(ts::Content &content)
{
    std::set<std::string> seen;
    std::vector<std::string> names;
    auto add = [&](const std::string &n) {
        if (!n.empty() && seen.insert(ts::fold_path(n)).second)
            names.push_back(n);
    };
    size_t files = 0, suits = 0;
    for (const std::string &file : content.file_names()) {
        const bool binary = ends_with(file, ".cmx.bcf");
        if (!binary && !ends_with(file, ".cmx"))
            continue;
        const ts::FileRef *ref = content.file(file);
        std::vector<uint8_t> bytes;
        ts::CharacterFile parsed;
        std::string err;
        if (!ref || !ts::read_ref(*ref, bytes) ||
            !(binary ? ts::parse_bcf(bytes.data(), bytes.size(), parsed, err) : ts::parse_cmx(bytes.data(), bytes.size(), parsed, err)))
            continue;
        files++;
        const std::string base = file.substr(0, file.size() - (binary ? 8 : 4));
        for (const ts::Suit &s : parsed.suits) {
            suits++;
            add(s.name);
            if (suits % 20 == 0)
                add("q" + s.name);   // (a name nothing has, with a real one's last word)
        }
        if (base.compare(0, 10, "accessory-") == 0)
            add("suit-" + base.substr(10));
        else if (base.compare(0, 9, "accessory") == 0)
            add("suit-" + base.substr(9));
    }
    std::printf("names: %zu character files read, %zu suits in them\n", files, suits);
    std::set<std::pair<std::string, uint64_t>> done;
    size_t strings = 0;
    for (const auto &[guid, info] : content.objects().by_guid) {
        if (!done.insert({ info.ref.path, info.ref.offset }).second)
            continue;
        const ts::LoadedIff *f = content.load(info.ref);
        if (!f)
            continue;
        for (const ts::IffChunk &c : f->iff.chunks)
            if (std::strcmp(c.type, "STR#") == 0 && c.id == 304) {
                ts::StringTable table;
                std::string err;
                if (const uint8_t *body = f->body(c); body && ts::parse_str(body, c.size, table, err))
                    for (const ts::StringItem &item : table.items) {
                        strings++;
                        add(item.value);
                    }
            }
    }
    std::printf("names: %zu strings in the objects' STR# 304 (%zu files)\n", strings, done.size());
    for (const char *made_up : { "suit-nothing-of-the-kind", "b999zzfit_nobody", "xx", "none", "suit-", "suit-x", "nothing_at_all" })
        add(made_up);
    std::printf("names: %zu to ask for\n", names.size());
    return names;
}

std::string what(const ts::Suit *s)
{
    if (!s)
        return "-";
    return s->name + " | type " + std::to_string(s->type) + " | " + std::to_string(s->bindings.size()) + " meshes" +
           (s->bindings.empty() ? std::string() : " | " + s->bindings.front().mesh);
}

} // namespace

int main(int argc, char **argv)
{
    if (argc < 4) {
        std::fprintf(stderr, "usage: %s <game dir> <index cache> all|fresh|threads\n", argv[0]);
        return 2;
    }
    std::setvbuf(stdout, nullptr, _IOFBF, 1 << 16);
    ts::Content content;
    std::string err;
    const auto t0 = std::chrono::steady_clock::now();
    if (!content.open(argv[1], argv[2], err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    const ts::IoStats opened = ts::io_stats();
    std::printf("opened in %.0f ms%s: %llu reads, %llu KB\n",
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(),
                content.loaded_from_cache() ? " (from the cache)" : "", (unsigned long long)opened.reads,
                (unsigned long long)(opened.bytes / 1024));
    if (content.suits_indexed()) {
        const ts::Content::SuitTableMade &made = content.suit_table_made();
        std::printf("suits' files: %zu names %s in %.0f ms (%zu files read), %zu bytes on the card\n", made.names,
                    made.how == 0 ? "from their file" : made.how == 1 ? "made with the index" : "made from the character files", made.ms,
                    made.files_read, made.bytes);
    }
    const std::string mode = argv[3];
    if (mode == "files" && argc > 4) {   // every file the index knows whose name has the word, with where it is
        for (const std::string &name : content.file_names())
            if (name.find(ts::fold_path(argv[4])) != std::string::npos)
                if (const ts::FileRef *ref = content.file(name))
                    std::printf("%s  (%s, %u bytes)\n", name.c_str(), ref->path.c_str(), unsigned(ref->size));
        return 0;
    }
    if (mode == "textures") {
        // Every mesh of every suit in every character file: is its own texture in the install? (A Sim's look names
        // its own textures for the body and head; a held thing's mesh has only its own.) Said for the suits
        // that are not bodies, heads or hands by their file's name.
        ts::CharacterLibrary library(content);
        std::map<std::string, std::set<std::string>> missing;   // texture -> the suits that want it
        size_t suits = 0, meshes = 0, no_mesh = 0;
        for (const std::string &file : content.file_names()) {
            const bool binary = ends_with(file, ".cmx.bcf");
            if (!binary && !ends_with(file, ".cmx"))
                continue;
            const ts::FileRef *ref = content.file(file);
            std::vector<uint8_t> bytes;
            ts::CharacterFile parsed;
            std::string err;
            if (!ref || !ts::read_ref(*ref, bytes) ||
                !(binary ? ts::parse_bcf(bytes.data(), bytes.size(), parsed, err) : ts::parse_cmx(bytes.data(), bytes.size(), parsed, err)))
                continue;
            for (const ts::Suit &s : parsed.suits) {
                suits++;
                for (const ts::SuitBinding &b : s.bindings) {
                    const ts::CharMesh *mesh = library.mesh(b.mesh);
                    if (!mesh) {
                        no_mesh++;
                        continue;
                    }
                    meshes++;
                    if (mesh->texture.empty() || ts::fold_path(mesh->texture) == "x")
                        continue;   // (none of its own: the look gives it)
                    if (!content.file(ts::fold_path(mesh->texture) + ".bmp"))
                        missing[ts::fold_path(mesh->texture)].insert(s.name + " [" + file + "]");
                }
            }
        }
        std::printf("textures: %zu suits, %zu meshes found (%zu not), %zu different textures of their own not in the install\n", suits,
                    meshes, no_mesh, missing.size());
        for (const auto &[texture, who] : missing) {
            std::printf("no texture \"%s\": %zu suits:", texture.c_str(), who.size());
            int n = 0;
            for (const std::string &w : who)
                if (n++ < 4)
                    std::printf(" %s;", w.c_str());
            std::printf("%s\n", who.size() > 4 ? " ..." : "");
        }
        return 0;
    }
    if (mode == "events" && argc > 4) {
        // Every event of every animation whose name has the word, with all of its properties; and, with "keys" for
        // the word, how many events of all the animations carry each property name.
        ts::CharacterLibrary library(content);
        std::map<std::string, int> keys;
        std::map<std::string, std::set<std::string>> values;
        const bool all = std::strcmp(argv[4], "keys") == 0;
        for (const std::string &name : content.animation_names()) {
            if (!all && name.find(ts::fold_path(argv[4])) == std::string::npos)
                continue;
            const ts::CharAnimation *a = library.animation(name);
            if (!a)
                continue;
            if (!all)
                std::printf("%s: %zu events, %zu motions\n", name.c_str(), a->events.size(), a->motions.size());
            for (const ts::AnimEvent &e : a->events)
                for (const auto &[key, value] : e.properties) {
                    keys[key]++;
                    if (values[key].size() < 12 || key == "dress" || key == "undress")
                        values[key].insert(value);
                    if (!all)
                        std::printf("   %6u ms  %s = %s\n", unsigned(e.time_ms), key.c_str(), value.c_str());
                }
        }
        if (all) {   // every name an animation dresses a Sim in: found by the library, or not (it says which itself)
            size_t found = 0;
            for (const std::string &name : values["dress"])
                if (library.suit(name))
                    found++;
            std::printf("dress: %zu different names, %zu found by the library\n", values["dress"].size(), found);
            size_t never_off = 0;
            for (const std::string &name : values["dress"])
                if (!values["undress"].count(name)) {
                    never_off++;
                    std::printf("dress with no undress of the same name anywhere: %s\n", name.c_str());
                }
            std::printf("dress: %zu names never taken off by an animation\n", never_off);
        }
        for (const auto &[key, count] : keys) {
            if (all && (key == "dress" || key == "undress")) {
                std::printf("property \"%s\": %d events, %zu different names\n", key.c_str(), count, values[key].size());
                continue;
            }
            std::printf("property \"%s\": %d events; values:", key.c_str(), count);
            for (const std::string &v : values[key])
                std::printf(" %s;", v.c_str());
            std::printf("\n");
        }
        return 0;
    }
    if (mode == "body" && argc > 4) {
        // The bodystring and the suit names (STR# 304) of every object whose label has the word, and what the
        // library finds for each name in them that could be a suit.
        ts::CharacterLibrary library(content);
        for (const auto &[guid, info] : content.objects().by_guid) {
            if (ts::fold_path(info.label).find(ts::fold_path(argv[4])) == std::string::npos)
                continue;
            std::printf("%08x %s (%s)\n", unsigned(guid), info.label.c_str(), info.where.c_str());
            const std::vector<std::string> body = ts::sim_body_strings(content, info);
            for (size_t i = 0; i < body.size(); i++)
                if (!body[i].empty())
                    std::printf("  bodystring %2zu: %s\n", i, body[i].c_str());
            if (const ts::LoadedIff *f = content.load(info.ref))
                for (const ts::IffChunk &c : f->iff.chunks)
                    if (std::strcmp(c.type, "STR#") == 0 && (c.id == 304 || (c.id >= 129 && c.id <= 132))) {
                        ts::StringTable table;
                        std::string err;
                        if (const uint8_t *b = f->body(c); b && ts::parse_str(b, c.size, table, err))
                            for (size_t i = 0; table.get(i); i++)
                                std::printf("  STR# %d [%zu]: %s%s\n", int(c.id), i, table.get(i)->c_str(),
                                            c.id == 304 ? (" -> " + what(library.suit(*table.get(i)))).c_str() : "");
                    }
            ts::SimLook look;
            if (ts::read_sim_look(content, info, look))
                for (const ts::SimLook::Part &part : look.parts)
                    std::printf("  look part: %s -> %s\n", part.suit.c_str(), part.suit.empty() ? "" : what(library.suit(part.suit)).c_str());
        }
        return 0;
    }
    if (mode == "anim") {
        // (The audit of 2026-12-01: every object whose OBJD names animation table 128, and for each Animate in its own
        // and its semi-global's code that takes the object's table by a number: the name the old rule gave, from
        // the OBJD's number, against the one from 129, for each of the four pairings of ages.)
        struct Tables {
            std::map<int, ts::StringTable> own, semi;
        };
        auto tables_of = [&](const ts::LoadedIff *f, std::map<int, ts::StringTable> &into) {
            if (!f)
                return;
            for (const ts::IffChunk &c : f->iff.chunks)
                if (std::strcmp(c.type, "STR#") == 0 && c.id >= 128 && c.id <= 132) {
                    std::string err;
                    ts::StringTable t;
                    if (const uint8_t *body = f->body(c); body && ts::parse_str(body, c.size, t, err) && t.get(0))
                        into[c.id] = std::move(t);
                }
        };
        auto resolve = [&](const Tables &t, int base, int k, int id, int *used) -> std::string {
            const ts::StringTable *table = nullptr;
            for (int which : { base + k, base, 129 + k, 129 }) {
                for (const auto *set : { &t.own, &t.semi })
                    if (auto it = set->find(which); it != set->end()) {
                        table = &it->second;
                        *used = which;
                        break;
                    }
                if (table)
                    break;
            }
            const std::string *entry = table ? table->get(size_t(id)) : nullptr;
            if (!entry || entry->empty())
                return "(none)";
            std::string name = *entry;
            if (name.find('-') == std::string::npos)
                for (int kk = 0; kk < 4; kk++)
                    for (const auto *set : { &t.own, &t.semi })
                        if (auto it = set->find(base + kk); it != set->end())
                            if (const std::string *s = it->second.get(size_t(id)); s && s->find('-') != std::string::npos)
                                return *s + " (for the placeholder \"" + name + "\")";
            return name;
        };
        std::map<int, int> by_number, people_by_number;
        std::map<std::string, std::vector<std::string>> groups;   // what differs -> the objects it is so for
        size_t with_128 = 0;
        for (const auto &[guid, info] : content.objects().by_guid) {
            const int number = info.objd.get(ts::Objd::AnimationTableID);
            by_number[number]++;
            if (info.objd.get(ts::Objd::ObjectType) == 2)
                people_by_number[number]++;
            if (number != 128)
                continue;
            with_128++;
            const ts::LoadedIff *own = content.load(info.ref), *semi = nullptr;
            if (!info.semi_global.empty())
                if (const ts::FileRef *s = content.file(info.semi_global + ".iff"))
                    semi = content.load(*s);
            Tables t;
            tables_of(own, t.own);
            tables_of(semi, t.semi);
            std::string said = "semi-global " + (info.semi_global.empty() ? std::string("(none)") : ts::fold_path(info.semi_global)) + "; tables own";
            for (const auto &[id, table] : t.own)
                said += " " + std::to_string(id) + "(" + std::to_string(table.items.size()) + ")";
            said += ", semi";
            for (const auto &[id, table] : t.semi)
                said += " " + std::to_string(id) + "(" + std::to_string(table.items.size()) + ")";
            {
                const std::vector<std::string> body = ts::sim_body_strings(content, info);
                said += "; age in its bodystring: " + (body.size() > 13 ? body[13] : std::string("(no entry)")) + ", skeleton " +
                        (body.size() > 0 ? body[0] : std::string("?"));
            }
            said += "\n";
            int animates = 0, by_parameter = 0, source4 = 0;
            std::map<std::string, std::set<std::string>> lines;   // a difference -> the trees with it
            int differ[4] = {};
            for (const ts::LoadedIff *f : { own, semi }) {
                if (!f)
                    continue;
                for (const ts::IffChunk &c : f->iff.chunks) {
                    if (std::strcmp(c.type, "BHAV") != 0)
                        continue;
                    ts::Bhav code;
                    std::string err;
                    const uint8_t *body = f->body(c);
                    if (!body || !ts::parse_bhav(body, c.size, code, err))
                        continue;
                    for (const ts::BhavInstruction &in : code.instructions) {
                        if (in.opcode != 44)
                            continue;
                        const int source = in.operand[4], flags = in.operand[5], id = in.operand[0] | in.operand[1] << 8;
                        if (source == 4)
                            source4++;
                        if (source != 0)
                            continue;
                        if (flags & 4) {
                            by_parameter++;
                            continue;
                        }
                        animates++;
                        for (int k = 0; k < 4; k++) {
                            int used_old = 0, used_new = 0;
                            const std::string was = resolve(t, 128, k, id, &used_old), is = resolve(t, 129, k, id, &used_new);
                            if (was == is)
                                continue;
                            differ[k]++;
                            static const char *const kPairing[4] = { "an adult", "a child", "an adult with a child", "a child with an adult" };
                            lines[std::string("    ") + kPairing[k] + ", entry " + std::to_string(id) + ": was " + was + " (table " +
                                  std::to_string(used_old) + "), now " + is + " (table " + std::to_string(used_new) + ")"]
                                .insert(c.label + (f == semi ? " [semi]" : ""));
                        }
                    }
                }
            }
            said += "  Animates by a number " + std::to_string(animates) + " (by a parameter's " + std::to_string(by_parameter) + ", source 4: " +
                    std::to_string(source4) + "); differing: adult " + std::to_string(differ[0]) + ", child " + std::to_string(differ[1]) +
                    ", adult with child " + std::to_string(differ[2]) + ", child with adult " + std::to_string(differ[3]) + "\n";
            for (const auto &[line, trees] : lines) {
                said += line + "   <-";
                int n = 0;
                for (const std::string &tree : trees)
                    if (n++ < 3)
                        said += " \"" + tree + "\"";
                if (trees.size() > 3)
                    said += " and " + std::to_string(trees.size() - 3) + " more trees";
                said += "\n";
            }
            groups[said].push_back(info.label.empty() ? info.name : info.label);
        }
        std::printf("OBJD animation table numbers, all objects:");
        for (const auto &[n, count] : by_number)
            std::printf(" %d: %d;", n, count);
        std::printf("\n   of the people (object type 2):");
        for (const auto &[n, count] : people_by_number)
            std::printf(" %d: %d;", n, count);
        std::printf("\n%zu objects name 128; %zu distinct cases\n\n", with_128, groups.size());
        for (const auto &[said, who] : groups) {
            std::printf("%zu objects (", who.size());
            for (size_t i = 0; i < who.size() && i < 6; i++)
                std::printf("%s%s", i ? ", " : "", who[i].c_str());
            std::printf("%s): %s\n", who.size() > 6 ? ", ..." : "", said.c_str());
        }
        return 0;
    }
    if (mode == "pose") {
        const std::string held = argc > 4 && std::strcmp(argv[4], "busy") != 0 ? argv[4] : "suit-spatula-left";
        const bool busy = std::strcmp(argv[argc - 1], "busy") == 0;
        std::vector<ts::SimLook> looks;
        std::vector<ts::FileRef> object_files;
        {
            std::set<std::pair<std::string, uint64_t>> done;
            for (const auto &[guid, info] : content.objects().by_guid) {
                if (done.insert({ info.ref.path, info.ref.offset }).second && info.ref.size > (256u << 10))
                    object_files.push_back(info.ref);
                ts::SimLook look;
                if (looks.size() < 24 && info.objd.get(ts::Objd::ObjectType) == 2 && ts::read_sim_look(content, info, look) &&
                    !look.parts.empty()) {
                    ts::SimLook::Part part;
                    part.suit = held;
                    look.parts.push_back(part);
                    looks.push_back(std::move(look));
                }
            }
        }
        content.release_except({});
        // One thread alone first, on a library of its own: what each pose should come to.
        auto pose = [&](ts::CharacterLibrary &library, const ts::SimLook &look, std::string &problem) {
            ts::DrawMesh mesh;
            const ts::Projector p{ ts::metrics(ts::Zoom::Near), 0 };
            const bool ok = ts::draw_sim_mesh(mesh, p, library, look, 10, 10, 0, 0, ts::SimPose{}, problem);
            uint64_t sum = ok ? 1469598103934665603ull : 0;
            for (const ts::MeshTri &t : mesh.tris)
                for (int k = 0; k < 3; k++) {
                    uint32_t bits[4];
                    std::memcpy(bits, &t.px[k], 4);
                    std::memcpy(bits + 1, &t.py[k], 4);
                    std::memcpy(bits + 2, &t.u[k], 4);
                    std::memcpy(bits + 3, &t.v[k], 4);
                    for (uint32_t b : bits)
                        sum = (sum ^ b) * 1099511628211ull;
                }
            return sum ^ (uint64_t(mesh.tris.size()) << 40);
        };
        const char *const card = std::getenv("TS_CARD_MS");
        std::vector<uint64_t> alone_sums;
        std::vector<std::string> alone_problems(looks.size());
        {
            ts::CharacterLibrary alone(content);
            for (size_t i = 0; i < looks.size(); i++)
                alone_sums.push_back(pose(alone, looks[i], alone_problems[i]));
        }
        const ts::IoStats before = ts::io_stats();
        ts::CharacterLibrary library(content);
        (void)library.mesh("xskin-head-arrow-ROOT-ARROW");   // (the marker's own mesh is in: every ask after is the lock alone)
        std::atomic<bool> stop{ false };
        std::atomic<size_t> next{ 0 };
        std::vector<uint64_t> sums(looks.size());
        std::vector<std::string> problems(looks.size());
        double longest_wait = 0, total_wait = 0;
        size_t asks = 0, over_16 = 0;
        const auto t1 = std::chrono::steady_clock::now();
        std::thread drawing([&] {
            while (!stop.load()) {
                const auto a = std::chrono::steady_clock::now();
                (void)library.mesh("xskin-head-arrow-ROOT-ARROW");
                const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count();
                asks++;
                longest_wait = std::max(longest_wait, ms);
                total_wait += ms;
                if (ms > 16)
                    over_16++;
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        });
        std::thread reader;
        std::atomic<size_t> big_reads{ 0 };
        if (busy)
            reader = std::thread([&] {
                std::vector<uint8_t> bytes;
                for (size_t i = 0; !stop.load(); i = (i + 1) % object_files.size()) {
                    ts::read_ref(object_files[i], bytes);
                    big_reads++;
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));   // (it works on what it read)
                }
            });
        if (busy)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        std::thread trimmer;
        std::atomic<size_t> trims{ 0 }, let_go{ 0 };
        if (std::getenv("TS_TEST_TRIM"))
            trimmer = std::thread([&] {
                while (!stop.load()) {
                    let_go += library.let_go_textures({}, 0).size();
                    trims++;
                    std::this_thread::yield();
                }
            });
        const size_t rounds = std::getenv("TS_TEST_ROUNDS") ? size_t(std::atoi(std::getenv("TS_TEST_ROUNDS"))) : 1;
        std::atomic<size_t> round_differ{ 0 };
        std::vector<std::thread> posers;
        for (int t = 0; t < 3; t++)
            posers.emplace_back([&] {
                for (size_t k; (k = next.fetch_add(1)) < looks.size() * rounds;) {
                    const size_t i = k % looks.size();
                    std::string problem;
                    const uint64_t sum = pose(library, looks[i], problem);
                    if (k < looks.size()) {
                        sums[i] = sum;
                        problems[i] = problem;
                    } else if (sum != alone_sums[i] || problem != alone_problems[i]) {
                        round_differ++;
                    }
                }
            });
        for (std::thread &t : posers)
            t.join();
        const double posed_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
        stop = true;
        drawing.join();
        if (trimmer.joinable()) {
            trimmer.join();
            std::printf("pose: %zu rounds; textures let go %zu times meanwhile (%zu let go in all); %zu later poses differ\n", rounds,
                        trims.load(), let_go.load(), round_differ.load());
        }
        if (reader.joinable())
            reader.join();
        const ts::IoStats after = ts::io_stats();
        size_t differ = 0;
        for (size_t i = 0; i < looks.size(); i++)
            if (sums[i] != alone_sums[i] || problems[i] != alone_problems[i])
                differ++;
        std::printf("pose: %zu Sims holding \"%s\" posed on 3 threads in %.0f ms (card %s%s): %llu reads; %zu poses differ from one thread's alone\n",
                    looks.size(), held.c_str(), posed_ms, card ? card : "as it is", busy ? ", and busy" : "",
                    (unsigned long long)(after.reads - before.reads) - (unsigned long long)big_reads.load(), differ);
        std::printf("pose: the drawing's asks for the marker's mesh: %zu, the longest wait %.1f ms, %zu over 16 ms, %.0f ms waited in all\n", asks,
                    longest_wait, over_16, total_wait);
        if (!alone_problems.empty())
            std::printf("pose: the first Sim's problems: %s\n", alone_problems.front().empty() ? "none" : alone_problems.front().c_str());
        return 0;
    }
    if (mode == "ask") {   // the names given, each asked of a library of its own: what a look or a script naming it gets
        for (int i = 4; i < argc; i++) {
            if (std::strncmp(argv[i], "file:", 5) == 0) {   // file:<name with its ending>: the suits that file holds, each mesh and whether it is there
                const std::string file = ts::fold_path(argv[i] + 5);
                const ts::FileRef *ref = content.file(file);
                std::vector<uint8_t> bytes;
                ts::CharacterFile parsed;
                std::string err;
                if (!ref || !ts::read_ref(*ref, bytes) ||
                    !(ends_with(file, ".bcf") ? ts::parse_bcf(bytes.data(), bytes.size(), parsed, err) : ts::parse_cmx(bytes.data(), bytes.size(), parsed, err))) {
                    std::printf("file %s: not read\n", file.c_str());
                    continue;
                }
                ts::CharacterLibrary library(content);
                std::printf("file %s: %zu skeletons, %zu suits, %zu animations\n", file.c_str(), parsed.skeletons.size(), parsed.suits.size(),
                            parsed.animations.size());
                for (const ts::Suit &s : parsed.suits) {
                    std::printf("   suit \"%s\": %zu meshes:", s.name.c_str(), s.bindings.size());
                    for (const ts::SuitBinding &b : s.bindings)
                        std::printf(" %s on %s (%s);", b.mesh.c_str(), b.bone.c_str(), library.mesh(b.mesh) ? "there" : "NOT in the install");
                    std::printf("\n");
                }
                continue;
            }
            ts::CharacterLibrary library(content);
            std::printf("= %s -> %s\n", argv[i], what(library.suit(argv[i])).c_str());
        }
        return 0;
    }
    const std::vector<std::string> names = gather(content);
    const ts::IoStats before = ts::io_stats();
    const auto t1 = std::chrono::steady_clock::now();
    if (mode == "all") {
        ts::CharacterLibrary library(content);
        for (const std::string &n : names)
            std::printf("= %s -> %s\n", n.c_str(), what(library.suit(n)).c_str());
    } else if (mode == "fresh") {
        for (const std::string &n : names) {
            ts::CharacterLibrary library(content);
            std::printf("= %s -> %s\n", n.c_str(), what(library.suit(n)).c_str());
        }
    } else if (mode == "threads") {
        ts::CharacterLibrary alone(content), shared(content);
        std::vector<std::string> one;
        for (const std::string &n : names)
            one.push_back(what(alone.suit(n)));
        constexpr int kThreads = 4;
        std::vector<std::vector<const ts::Suit *>> got(kThreads, std::vector<const ts::Suit *>(names.size()));
        std::vector<std::thread> threads;
        for (int t = 0; t < kThreads; t++)
            threads.emplace_back([&, t] {
                for (size_t k = 0; k < names.size(); k++) {
                    const size_t i = (k * (t % 2 ? names.size() - 1 : 1) + size_t(t) * names.size() / kThreads) % names.size();
                    got[t][i] = shared.suit(names[i]);
                }
            });
        for (std::thread &t : threads)
            t.join();
        size_t differ = 0, apart = 0;
        for (size_t i = 0; i < names.size(); i++)
            for (int t = 0; t < kThreads; t++) {
                if (what(got[t][i]) != one[i])
                    differ++;
                if (got[t][i] != got[0][i])
                    apart++;
            }
        std::printf("threads: %zu names by %d threads at once: %zu answers differ from one thread's alone, %zu not the same suit between threads\n",
                    names.size(), kThreads, differ, apart);
    } else {
        std::fprintf(stderr, "unknown mode %s\n", mode.c_str());
        return 2;
    }
    const ts::IoStats after = ts::io_stats();
    std::printf("asked in %.0f ms: %llu reads, %llu KB\n",
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count(),
                (unsigned long long)(after.reads - before.reads), (unsigned long long)((after.bytes - before.bytes) / 1024));
    return 0;
}
