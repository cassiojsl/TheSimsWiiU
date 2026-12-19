#include "world/hood_import.h"
#include "core/endian.h"

#include "world/fam_file.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>

#include "files/chunks.h"
#include "files/content.h"
#include "files/iff.h"
#include "files/install.h"
#include "world/create_sim.h"

namespace ts {

namespace {

namespace fs = std::filesystem;

constexpr uint32_t kTemplatePerson = 0x7FD96B54, kTemplateDog = 0x4A70DF92, kTemplateCat = 0x7BEA0977;

std::string lower(std::string s)
{
    for (char &c : s)
        c = char(std::tolower(uint8_t(c)));
    return s;
}

// A family file's family, as its chunks have it: EXPi 0 (the family's id and up to eight of its
// Sims' neighbour ids there), FAMI <id> (house, money), FAMs <id> or CTSS 1000 (the name), and
// for each Sim uChr <its id> (the bodystring), CTSS 2000 + id (name, bio; CTSS <id> in older
// files) and its record in NBRS 1, the whole neighbour table of the neighbourhood it was saved
// from (person data, relationships by the ids there).
struct FamSim {
    int16_t old_id = 0;
    uint32_t old_guid = 0;
    std::string name, bio;
    std::vector<std::string> body;
    std::vector<int16_t> person_data;
    std::map<int, std::vector<int16_t>> relationships;
    // What the Sim carries (the file's FINV 2: rows by the file's neighbour id, each entry a kind, a GUID and a
    // count as ours). Not taken in until 2026-11-27: a family brought in had nothing of what it had gone out
    // with (the Pleasants' 500 MagiCoins, the run of the fixes never run). TS_IMPORT_INVENTORY_OLD=1: left out.
    std::vector<Token> tokens;
};
struct FamFile {
    int16_t id = 0;
    std::string name;
    int house = 0, budget = 0, value = 0, friends = 0;
    int flags = 0;   // the record's flags word (bit 0: its lot has a phone; Family::flags)
    std::vector<FamSim> sims;
};

// What an imported family's flags word starts as: the file's bit 0 alone, as the exe's import (a new
// record, 0, then the file's bit 0 ORed in; bit 1 not carried). Ours had left it at 0
// until 2026-12-07: a family brought in kept "no phone" (data 7) until its lot was opened and saved, and the phone
// refused to call any of them. TS_IMPORT_FAMILY_FLAGS_OLD=1: 0, as before.
int imported_flags(int file_flags)
{
    return std::getenv("TS_IMPORT_FAMILY_FLAGS_OLD") ? 0 : (file_flags & 1);
}

int32_t le32(const uint8_t *p)
{
    return int32_t(ts::load_le32(p));   // (the file's order, whatever the machine's: the Wii U is big-endian)
}

int16_t le16(const uint8_t *p)
{
    return int16_t(ts::load_le16(p));
}

bool strings_of(const std::vector<uint8_t> &bytes, const IffFile &iff, const char *type, int id, StringTable &out)
{
    const IffChunk *c = iff.find(type, uint16_t(id));
    std::string err;
    out = StringTable();
    return c && parse_str(bytes.data() + c->offset, c->size, out, err);
}

// The language a family file's table was written in. The PC game writes a Sim's bodystring, name and bio
// in its own language's place (a Spanish game's are language 6 and nothing else), and StringTable::get
// looks in the shown language, then English (US): a family from a game in another language had no
// bodystring at all ("Sim 362 has no bodystring or no neighbour record": Reddit, 2026-11-16; made here
// with a template family's tables marked Spanish). The shown language or English where they have the
// table's first string, else the first language in the file that does.
uint8_t written_language(const StringTable &t)
{
    auto has_first = [&](uint8_t language) {
        for (const StringItem &it : t.items)
            if (it.language == language)
                return !it.value.empty();   // (its first string)
        return false;
    };
    for (uint8_t language : { text_language(), uint8_t(1) })
        if (has_first(language))
            return language;
    for (const StringItem &it : t.items)
        if (has_first(it.language))
            return it.language;
    return 1;
}

// `records`: with the Sims' neighbour records (bringing the family in); without, what a Sim is
// made of alone (name, bio, bodystring), the 31 KB of NBRS not read.
bool read_fam(const std::string &path, FamFile &out, std::string &error, bool records)
{
    // Its family's chunks alone (a tenth of the file: the rest is the lot).
    static const std::vector<std::string> kWanted{ "EXPi", "FAMI", "FAMs", "uChr", "CTSS", "NBRS", "FINV" };
    static const std::vector<std::string> kMade{ "EXPi", "FAMI", "FAMs", "uChr", "CTSS" };
    std::vector<uint8_t> bytes;
    IffFile iff;
    if (!read_iff_chunks(path, records ? kWanted : kMade, bytes) || !parse_iff(bytes.data(), bytes.size(), iff, error)) {
        if (error.empty())
            error = "can't be read";
        return false;
    }
    // EXPi: 12 bytes (0, a version, "iPXE"), the family's id, eight neighbour ids (0: none).
    const IffChunk *expi = iff.find("EXPi", 0);
    if (!expi || expi->size < 12 + 2 + 16) {
        error = "no EXPi (not a family's file)";
        return false;
    }
    const uint8_t *e = bytes.data() + expi->offset;
    out.id = le16(e + 12);
    // FAMI: 12 bytes, then house, number, budget, value, friends, flags, how many members, their GUIDs.
    const IffChunk *fami = iff.find("FAMI", uint16_t(out.id));
    if (!fami || fami->size < 12 + 7 * 4) {
        error = "no FAMI " + std::to_string(out.id);
        return false;
    }
    const uint8_t *f = bytes.data() + fami->offset;
    out.house = le32(f + 12);
    out.budget = le32(f + 20);
    out.value = le32(f + 24);
    out.friends = le32(f + 28);
    out.flags = le32(f + 32);
    StringTable t;
    for (const auto &[type, id] : { std::make_pair("FAMs", int(out.id)), std::make_pair("CTSS", 1000) })
        if (out.name.empty() && strings_of(bytes, iff, type, id, t))
            if (const std::string *s = t.get(0, written_language(t)))
                out.name = *s;
    std::vector<Neighbor> neighbors;
    for (const IffChunk &c : iff.chunks)
        if (std::strcmp(c.type, "NBRS") == 0)
            read_neighbors(bytes.data() + c.offset, c.size, neighbors);
    FinvTable finv;   // (the Sims' inventories: FamSim::tokens)
    if (!std::getenv("TS_IMPORT_INVENTORY_OLD"))
        if (const IffChunk *c = iff.find("FINV", 2))
            read_finv(bytes.data() + c->offset, c->size, finv);
    for (int i = 0; i < 8; i++) {
        const int16_t id = le16(e + 14 + i * 2);
        if (id == 0)
            break;
        FamSim sim;
        sim.old_id = id;
        for (const FinvTable::Sim &row : finv.sims)
            if (row.present && row.id == id)
                for (const FinvTable::Sim::Entry &entry : row.entries)
                    if (entry.guid && entry.kind >= 0 && entry.kind <= 255)
                        sim.tokens.push_back({ uint8_t(entry.kind), entry.guid, int16_t(std::max<int>(1, entry.count)) });
        const bool has_body = strings_of(bytes, iff, "uChr", id, t);
        if (has_body) {
            const uint8_t language = written_language(t);
            for (size_t k = 0; k < 64; k++) {
                const std::string *s = t.get(k, language);
                if (!s)
                    break;
                sim.body.push_back(*s);
            }
        }
        for (int ctss : { 2000 + id, int(id) })
            if (sim.name.empty() && strings_of(bytes, iff, "CTSS", ctss, t)) {
                const uint8_t language = written_language(t);
                if (const std::string *s = t.get(0, language))
                    sim.name = *s;
                if (const std::string *s = t.get(1, language))
                    sim.bio = *s;
            }
        while (!sim.bio.empty() && std::isspace(uint8_t(sim.bio.back())))
            sim.bio.pop_back();
        for (const Neighbor &n : neighbors)
            if (n.id == id) {
                sim.old_guid = n.guid;
                sim.person_data = n.person_data;
                sim.relationships = n.relationships;
                break;
            }
        if (sim.body.empty()) {
            error = "Sim " + std::to_string(id) + (has_body ? " has an empty bodystring" : " has no bodystring (no uChr " + std::to_string(id) + ")");
            return false;
        }
        if (records && sim.old_guid == 0) {
            error = "Sim " + std::to_string(id) + " has no neighbour record (" + std::to_string(neighbors.size()) + " read)";
            return false;
        }
        out.sims.push_back(std::move(sim));
    }
    if (out.sims.empty()) {
        error = "no Sims";
        return false;
    }
    return true;
}

// A family file's flags word (its FAMI's, at +32) alone: two small chunks read, not the Sims.
bool read_fam_flags(const std::string &path, int &flags)
{
    static const std::vector<std::string> kWanted{ "EXPi", "FAMI" };
    std::vector<uint8_t> bytes;
    IffFile iff;
    std::string error;
    if (!read_iff_chunks(path, kWanted, bytes) || !parse_iff(bytes.data(), bytes.size(), iff, error))
        return false;
    const IffChunk *expi = iff.find("EXPi", 0);
    if (!expi || expi->size < 12 + 2)
        return false;
    const IffChunk *fami = iff.find("FAMI", uint16_t(le16(bytes.data() + expi->offset + 12)));
    if (!fami || fami->size < 12 + 7 * 4)
        return false;
    flags = le32(bytes.data() + fami->offset + 32);
    return true;
}

// The *.FAM names in a folder, in the order the exe's search of it gives them (by name).
std::vector<std::string> fam_files(const std::string &dir)
{
    std::vector<std::string> out;
    std::error_code ec;
    for (fs::directory_iterator it(fs::u8path(dir), ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().u8string();
        if (name.size() > 4 && lower(name.substr(name.size() - 4)) == ".fam")
            out.push_back(name);
    }
    std::sort(out.begin(), out.end(), [](const std::string &a, const std::string &b) { return lower(a) < lower(b); });
    return out;
}

std::string patch_dir(const std::string &folder) { return (fs::u8path(folder) / "Patch").u8string(); }
std::string template_dir(const std::string &root) { return (fs::u8path(root) / "TemplateFamilyUnleashed").u8string(); }

std::string g_import_store;   // set_import_store's

// Where a family file brought in is now: the player's own in the import store ("Imported/..."),
// else the neighbourhood's Patch, else the install's templates.
std::string fam_path(const std::string &folder, const std::string &root, const std::string &file)
{
    if (file.rfind("Imported/", 0) == 0) {
        const fs::path p = fs::u8path(g_import_store) / fs::u8path(file.substr(9));
        std::error_code ec;
        return !g_import_store.empty() && fs::is_regular_file(p, ec) ? p.u8string() : std::string();
    }
    for (const std::string &dir : { patch_dir(folder), template_dir(root) }) {
        const fs::path p = fs::u8path(dir) / fs::u8path(file);
        std::error_code ec;
        if (fs::is_regular_file(p, ec))
            return p.u8string();
    }
    return {};
}

// What one of a family file's Sims is made of: the template person, dog or cat by the
// bodystring's 13th entry ("female" / "dogmale" / "catfemale", as the exe), with
// the file's name, bio and bodystring. False without that template (no Unleashed: the exe leaves
// the pets out too).
bool made_from(const Content &content, const FamSim &sim, MadeSim &m)
{
    const std::string kind = sim.body.size() > 12 ? lower(sim.body[12]) : std::string();
    const uint32_t tmpl = kind.find("dog") != std::string::npos ? kTemplateDog : kind.find("cat") != std::string::npos ? kTemplateCat : 0;
    if (!content.object(tmpl ? tmpl : kTemplatePerson))
        return false;
    m.name = sim.name;
    m.bio = sim.bio;
    m.body = sim.body;
    m.template_guid = tmpl;
    return true;
}

// ---------------------------------------------------------------- the townies
// The Sims the exe makes for the places families visit, families of their own that live nowhere:
// Hot Date's "Townie" (2000, thirty adults), Vacation's ten tourist
// families (3000-3009), Superstar's "Somebody" (5000, twelve
// celebrities) and "Anybody" (5500, eighteen fans) and Makin' Magic's
// "Strange" (6000, thirty). The exe's makers weren't ported line by line: these are
// made to what they left in the neighbourhood the original wrote on its first run here
// (read 2026-11-11): each a character of its own with a first name from
// the game's tables (GameData/Live.iff STR# 150/151 the townies', 160-164 the tourists' family and
// first names, 165/166 the celebrities', 167/168 the fans', 181/182 Magic Town's), no bio, a body
// and a head, and in its person data only: sex (65) and skin (60) at random, age 27 (58), the
// fifteen interests (13, 14, 16, 20, 26, 46-55) each 0-1000 by hundreds, no personality (0); a
// tourist family is one or two adults and two children (age 9, job -1, grade 4, their skills at
// random); a Somebody has skills at random and its fame (80 points, 81 and 82 the level): 1000/10,
// 900/9 twice, 550/8 twice, 300/7 twice, 156/6, 78/5, 52/4 three times; 5000, 5500 and 6000 carry
// their family's number (61); the others have 0 there in the file, ours their family's too (below). Their families have number -1, no house, no money.
// Not the original's: which bodies and heads each maker may draw (ours: any of the Sim's age, sex
// and tone, the townies leaning to Hot Date's own 4xx and the celebrities' heads to the 8xx, as
// the first run's did).
// The made parts are kept as a name, a body and a head (Neighborhood::townies) and the Sims built
// from them on each loading; the families' records sit among the imports ("townies:2000").
// TS_TOWNIES_OFF=1: none made (as before).
bool is_townie_record(const std::string &file)
{
    return file.rfind("townies:", 0) == 0;
}

std::vector<std::string> english_strings(Content &content, const char *file, int table)
{
    std::vector<std::string> out;
    const FileRef *ref = content.file(file);
    const LoadedIff *iff = ref ? content.load(*ref) : nullptr;
    const IffChunk *c = iff ? iff->iff.find("STR#", uint16_t(table)) : nullptr;
    if (!c)
        return out;
    StringTable t;
    std::string err;
    if (!parse_str(iff->body(*c), c->size, t, err))
        return out;
    for (size_t i = 0; i < 4096; i++) {
        const std::string *s = t.get(i);
        if (!s)
            break;
        out.push_back(*s);
    }
    return out;
}

bool townie_made(const Content &content, const TownieLook &look, MadeSim &m)
{
    if (!content.object(kTemplatePerson))
        return false;
    m.guid = look.guid;
    m.neighbor = look.neighbor;
    m.name = look.name;
    m.body = body_strings(look.child != 0, look.female != 0, look.tone, look.child ? 9 : 27,
                          CasPart{ look.body_suit, look.body_texture }, CasPart{ look.head_suit, look.head_texture }, look.undies);
    return !m.body.empty();
}

void ensure_townies(Content &content, Neighborhood &hood, const std::string &hood_name, const std::function<void(const std::string &)> &say,
                    ImportResult &res)
{
    if (std::getenv("TS_TOWNIES_OFF") || !content.object(kTemplatePerson))
        return;
    // Which group each maker fills, and how (the exe's makers, read 2026-11-12: none has a list of
    // its own; each clones a template and draws a body and a head off Create-A-Sim's lists, at random).
    enum class Kind { Townie, Tourist, Celebrity, Fan, Strange };
    struct Plan {
        int id;
        int count;            // its Sims (0: a tourist family, made whole)
        Kind kind;
        int male, female;     // Live.iff's tables of first names
        const char *file;     // its family name's table
        int table, index;
        const char *fallback;
    };
    std::vector<Plan> plans = { { 2000, 30, Kind::Townie, 150, 151, "uitext.iff", 211, 0, "Townie" } };
    for (int i = 0; i < 10; i++)
        plans.push_back({ 3000 + i, 0, Kind::Tourist, 161, 162, "live.iff", 160, -1, "Tourist" });
    plans.push_back({ 5000, 12, Kind::Celebrity, 165, 166, "uitext.iff", 271, 0, "Somebody" });
    plans.push_back({ 5500, 18, Kind::Fan, 167, 168, "uitext.iff", 271, 9, "Anybody" });
    plans.push_back({ 6000, 30, Kind::Strange, 181, 182, "uitext.iff", 272, 9, "Strange" });
    auto record_of = [&](int id) -> FamilyImport * {
        const std::string mark = "townies:" + std::to_string(id);
        for (FamilyImport &f : hood.imports)
            if (f.file == mark)
                return &f;
        return nullptr;
    };
    // A group missing is made whole; one of ours short of Sims (one moved out) is made up to its
    // number again, as the exe's makers top their groups up each time they run.
    auto to_make = [&](const Plan &p) {
        const Family *f = hood.family_by_id(int16_t(p.id));
        const FamilyImport *r = record_of(p.id);
        if (!f)
            return r ? 0 : 1;
        return p.count > 0 && r && int(f->members.size()) < p.count ? 1 : 0;
    };
    if (std::none_of(plans.begin(), plans.end(), to_make))
        return;
    // The same Sims whenever they are made for this neighbourhood (a save lost brings them back).
    uint32_t seed = 2166136261u;
    for (char c : hood_name + "/townies")
        seed = (seed ^ uint8_t(c)) * 16777619u;
    auto roll = [&seed](uint32_t n) {
        seed = seed * 1664525u + 1013904223u;
        return n ? (seed >> 8) % n : 0u;
    };
    std::vector<std::string> names = content.file_names();
    std::sort(names.begin(), names.end());
    std::map<int, CasParts> pools;   // by child, sex, tone and Makin' Magic's bodies
    auto pool = [&](bool child, bool female, int tone, bool magic) -> const CasParts & {
        const int key = (magic ? 12 : 0) + (child ? 6 : 0) + (female ? 3 : 0) + tone;
        auto it = pools.find(key);
        if (it == pools.end())
            it = pools.emplace(key, cas_pool(names, child, female, tone, magic)).first;
        return it->second;
    };
    std::map<int, std::string> undies;   // by child, sex and tone: found once each
    auto undies_of = [&](bool child, bool female, int tone) -> const std::string & {
        const int key = (child ? 6 : 0) + (female ? 3 : 0) + tone;
        auto it = undies.find(key);
        if (it == undies.end())
            it = undies.emplace(key, underwear_texture(content, child, female, tone)).first;
        return it->second;
    };
    std::map<int, std::vector<std::string>> tables;
    auto table = [&](const char *file, int id) -> std::vector<std::string> & {
        auto it = tables.find(id);
        if (it == tables.end())
            it = tables.emplace(id, english_strings(content, file, id)).first;
        return it->second;
    };
    // A name off a table, not one already given from it while others are left.
    std::map<int, std::vector<size_t>> left;
    auto name_from = [&](const char *file, int id, const char *fallback) {
        const std::vector<std::string> &t = table(file, id);
        if (t.empty())
            return std::string(fallback);
        std::vector<size_t> &l = left[id];
        if (l.empty())
            for (size_t i = 0; i < t.size(); i++)
                l.push_back(i);
        const size_t k = roll(uint32_t(l.size()));
        const std::string out = t[l[k]];
        l.erase(l.begin() + std::ptrdiff_t(k));
        return out.empty() ? std::string(fallback) : out;
    };
    // Hot Date's ready-made townies (TemplateNPCs' HDT_<kind>_<sex><tone>.iff, the template type
    // 0x400): taken whole, renamed (as the exe). Each once.
    std::vector<std::string> ready;
    for (const char *kind : { "bombshell", "donjuan", "fatale", "loungel", "party", "wallflower" })
        for (const char *sex : { "f", "m" })
            for (const char *tone : { "l", "m", "d" })
                ready.push_back(std::string("hdt_") + kind + "_" + sex + tone + ".iff");
    auto ready_look = [&](const std::string &file, CasPart &body, CasPart &head) {   // its body and head, off its bodystring
        const std::vector<std::string> b = english_strings(content, file.c_str(), 200);
        auto part = [](const std::string &entry, const char *tag, CasPart &out) {
            const size_t comma = entry.find(','), eq = entry.find('=');
            if (comma == std::string::npos || eq == std::string::npos || entry.find(tag) == std::string::npos)
                return false;
            out.suit = entry.substr(0, comma);
            out.texture = entry.substr(eq + 1);
            return true;
        };
        return b.size() > 2 && part(b[1], ",BODY=", body) && part(b[2], ",HEAD-HEAD=", head);
    };
    static const int kInterests[15] = { 13, 14, 16, 20, 26, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55 };
    static const int kFameLevel[10] = { 10, 9, 9, 8, 8, 7, 7, 6, 5, 4 };   // a celebrity's by its place (as the exe); the 11th and 12th 4-10 at random
    auto fame_points = [](int level) {   // the exe's (fame.iff), as the first run's celebrities had them
        static const int kPoints[11] = { 0, 0, 0, 0, 52, 78, 156, 300, 550, 900, 1000 };
        return kPoints[std::clamp(level, 0, 10)];
    };
    int16_t next = hood.saved_neighbor_top;
    for (const Neighbor &n : hood.neighbors)
        next = std::max(next, n.id);
    int families = 0, sims = 0;
    for (const Plan &p : plans) {
        if (!to_make(p))
            continue;
        Family *existing = hood.family_by_id(int16_t(p.id));
        FamilyImport *existing_rec = existing ? record_of(p.id) : nullptr;
        Family family;
        if (!existing) {
            family.made = true;
            family.imported = true;
            family.id = int16_t(p.id);
            family.number = -1;   // (as the original's: not a family with a number of its own)
            if (p.index >= 0) {
                const std::vector<std::string> &t = table(p.file, p.table);
                family.name = size_t(p.index) < t.size() && !t[size_t(p.index)].empty() ? t[size_t(p.index)] : std::string(p.fallback);
            } else {
                family.name = name_from(p.file, p.table, p.fallback);
            }
        }
        Family &fam = existing ? *existing : family;
        struct Who {
            bool child, female;
            int tone;
            std::string ready;   // a ready-made townie's file
        };
        std::vector<Who> who;
        const int start = existing ? int(existing->members.size()) : 0;
        if (p.kind == Kind::Tourist) {   // as the exe: one or two adults, one or two children, the family's tones
            const uint32_t a = roll(100), c = roll(100), t = roll(100);
            const int tone_a = t < 33 ? 0 : t < 66 ? 1 : 2;
            const int tone_b = roll(100) < 70 ? tone_a : int(roll(3));
            if (a < 80)
                who.push_back({ false, false, tone_a, {} });
            if (a < 60 || a >= 80)
                who.push_back({ false, true, roll(100) < 75 ? tone_a : tone_b, {} });
            const int children = c < 25 ? 1 : c < 70 ? 2 : c < 85 ? 1 : 2;
            for (int k = 0; k < children; k++) {
                const uint32_t r = roll(100);
                const int tone = r < 45 ? tone_a : r < 90 ? tone_b : int(roll(3));
                who.push_back({ true, roll(2) != 0, tone, {} });
            }
        } else {
            for (int slot = start; slot < p.count; slot++) {
                Who w{ false, false, 0, {} };
                if (p.kind == Kind::Townie) {   // as the exe: ten of Hot Date's ready-made townies first, then one in five
                    if ((slot < 10 || roll(5) == 3) && !ready.empty()) {
                        const size_t k = roll(uint32_t(ready.size()));
                        w.ready = ready[k];
                        ready.erase(ready.begin() + std::ptrdiff_t(k));
                        const char sex = w.ready[w.ready.size() - 6], tone = w.ready[w.ready.size() - 5];   // "..._fl.iff"
                        w.female = sex == 'f';
                        w.tone = tone == 'l' ? 0 : tone == 'm' ? 1 : 2;
                    } else {
                        const uint32_t r1 = roll(500), r2 = roll(500);
                        w.female = r1 % 2 == 0;
                        w.tone = int(r2 % 3);
                    }
                } else {   // by place: the celebrities' and fans' first seven women, Strange's first sixteen
                    w.female = slot < (p.kind == Kind::Strange ? 16 : 7);
                    w.tone = int(p.kind == Kind::Strange ? roll(3) : roll(1000) % 3);
                }
                who.push_back(std::move(w));
            }
        }
        FamilyImport rec;
        rec.file = "townies:" + std::to_string(p.id);
        rec.family = fam.id;
        for (size_t j = 0; j < who.size(); j++) {
            const size_t i = size_t(start) + j;   // its place in the group
            const bool child = who[j].child, female = who[j].female;
            const int t = who[j].tone;
            CasPart body, head;
            if (who[j].ready.empty() || !ready_look(who[j].ready, body, head)) {
                const CasParts &bodies = pool(child, female, t, p.kind == Kind::Strange);
                const CasParts &heads = pool(child, female, t, false);
                if (bodies.bodies.empty() || heads.heads.empty())
                    continue;
                body = bodies.bodies[roll(uint32_t(bodies.bodies.size()))];
                head = heads.heads[roll(uint32_t(heads.heads.size()))];
            }
            TownieLook look;
            look.child = child, look.female = female, look.tone = uint8_t(t);
            look.body_suit = body.suit, look.body_texture = body.texture;
            look.head_suit = head.suit, look.head_texture = head.texture;
            look.undies = undies_of(child, female, t);
            look.name = p.count > 0 ? name_from("live.iff", female ? p.female : p.male, female ? "Jane" : "John")
                                    : name_from("live.iff", child ? (female ? 164 : 163) : (female ? 162 : 161), female ? "Jane" : "John");
            uint32_t h = 2166136261u;
            for (char c : hood_name + "/" + rec.file + "#" + std::to_string(i))
                h = (h ^ uint8_t(c)) * 16777619u;
            look.guid = 0xF1000000u | (h & 0xffffffu);
            auto used = [&](uint32_t guid) {
                return content.object(guid) != nullptr ||
                       std::any_of(hood.made.begin(), hood.made.end(), [&](const MadeSim &k) { return k.guid == guid; }) ||
                       std::any_of(hood.townies.begin(), hood.townies.end(), [&](const TownieLook &k) { return k.guid == guid; });
            };
            while (used(look.guid))
                look.guid = 0xF1000000u | ((look.guid + 1) & 0xffffffu);
            look.neighbor = ++next;
            MadeSim m;
            if (!townie_made(content, look, m)) {
                next--;
                continue;
            }
            m.person_data.assign(88, 0);
            for (int k : kInterests)
                m.person_data[size_t(k)] = int16_t(roll(11) * 100);
            m.person_data[58] = int16_t(child ? 9 : 27);
            m.person_data[60] = skin_code(t);
            m.person_data[65] = int16_t(female ? 1 : 0);
            m.person_data[31] = look.neighbor;
            // The family's number: the first run's townies and tourists have 0 here in the file, yet the
            // game's code asks for it (downtown's "Can this person visit?", PedMarkers.iff 4102: a Sim
            // with no house may come only if person data 61 is 2000): the exe must answer that from
            // the family's record; ours reads the value, so every townie carries its family's id.
            m.person_data[61] = int16_t(p.id);
            if (child) {
                m.person_data[56] = -1;   // school
                m.person_data[57] = 4;
                for (int k : { 9, 10, 11, 12, 15, 17, 18 })
                    m.person_data[size_t(k)] = int16_t(roll(1000));
            }
            if (p.kind == Kind::Celebrity) {
                for (int k : { 10, 11, 12, 15, 17, 18 })
                    m.person_data[size_t(k)] = int16_t(roll(1000));
                const int level = i < 10 ? kFameLevel[i] : int(roll(7)) + 4;
                m.person_data[80] = int16_t(fame_points(level));
                m.person_data[81] = m.person_data[82] = int16_t(level);
            }
            give_made_defaults(m.person_data, &m.body);
            register_made(content, &hood, m);
            if (!hood.by_id(m.neighbor)) {
                Neighbor n;
                n.id = m.neighbor;
                n.guid = m.guid;
                n.name = m.name;
                n.person_data = m.person_data;
                hood.neighbors.push_back(std::move(n));
            }
            rec.members.push_back({ int16_t(i), 0, m.guid, m.neighbor });
            fam.members.push_back(m.guid);
            hood.townies.push_back(std::move(look));
            hood.made.push_back(std::move(m));
            sims++;
        }
        if (rec.members.empty())
            continue;
        if (existing) {
            say(rec.file + ": the " + fam.name + " family made up to " + std::to_string(fam.members.size()) + " Sims again (" +
                std::to_string(rec.members.size()) + " new)");
            if (existing_rec)
                existing_rec->members.insert(existing_rec->members.end(), rec.members.begin(), rec.members.end());
            continue;
        }
        say(rec.file + ": the " + family.name + " family made, " + std::to_string(rec.members.size()) + " Sims (neighbours " +
            std::to_string(rec.members.front().neighbor) + "-" + std::to_string(rec.members.back().neighbor) + ")");
        families++;
        hood.families.push_back(std::move(family));
        hood.imports.push_back(std::move(rec));
    }
    res.families += families;
    res.sims += sims;
}

// What follows from the families brought in: each one's file, its house's lot file, its Sims'
// GUIDs in that lot; and their Sims made again from the files, which the neighbourhood's save
// leaves to them (their neighbours are in it: vm/save.cpp).
// The cache of the family files' Sims (import_families' `cache`): "TSIC", a version, a count, then
// each one's GUID here, template, name, bio and bodystring.
constexpr uint32_t kCacheMagic = 0x43495354, kCacheVersion = 1;

bool read_cache(const std::string &path, std::map<uint32_t, MadeSim> &out)
{
    std::vector<uint8_t> bytes;
    if (path.empty() || !read_file(path, bytes))
        return false;
    size_t at = 0;
    bool ok = true;
    auto u32 = [&]() -> uint32_t {
        if (at + 4 > bytes.size()) {
            ok = false;
            return 0;
        }
        const uint32_t v = ts::load_le32(bytes.data() + at);
        at += 4;
        return v;
    };
    auto str = [&]() -> std::string {
        const uint32_t n = u32();
        if (!ok || n > 65536 || at + n > bytes.size()) {
            ok = false;
            return {};
        }
        std::string s(reinterpret_cast<const char *>(bytes.data() + at), n);
        at += n;
        return s;
    };
    if (u32() != kCacheMagic || u32() != kCacheVersion)
        return false;
    for (uint32_t n = u32(); ok && n--;) {
        MadeSim m;
        m.guid = u32();
        m.template_guid = u32();
        m.name = str();
        m.bio = str();
        for (uint32_t b = u32(); ok && b-- && m.body.size() < 64;)
            m.body.push_back(str());
        if (ok)
            out[m.guid] = std::move(m);
    }
    if (!ok)
        out.clear();
    return ok;
}

void write_cache(const std::string &path, const std::vector<const MadeSim *> &sims)
{
    std::vector<uint8_t> bytes;
    auto u32 = [&](uint32_t v) { uint8_t t[4]; ts::store_le32(t, v); bytes.insert(bytes.end(), t, t + 4); };
    auto str = [&](const std::string &s) {
        u32(uint32_t(s.size()));
        bytes.insert(bytes.end(), s.begin(), s.end());
    };
    u32(kCacheMagic);
    u32(kCacheVersion);
    u32(uint32_t(sims.size()));
    for (const MadeSim *m : sims) {
        u32(m->guid);
        u32(m->template_guid);
        str(m->name);
        str(m->bio);
        u32(uint32_t(m->body.size()));
        for (const std::string &b : m->body)
            str(b);
    }
    std::lock_guard<std::mutex> card(card_mutex());
    if (FILE *f = std::fopen(path.c_str(), "wb")) {
        std::fwrite(bytes.data(), 1, bytes.size(), f);
        std::fclose(f);
    }
}

void link_imports(Content &content, Neighborhood &hood, const std::string &folder, const std::string &root,
                  const std::function<void(const std::string &)> &say, const std::string &cache, bool fresh)
{
    hood.house_files.clear();
    hood.guid_alias.clear();
    std::map<uint32_t, MadeSim> kept;   // the family files' Sims as the cache has them
    // (Families just brought in: their Sims were made now, under GUIDs an older cache may have for others. Written again.)
    const bool cached = !fresh && read_cache(cache, kept);
    bool lacking = !cached;             // the cache hasn't one of them: written again after
    std::vector<uint32_t> file_sims;    // the Sims the family files give, for the cache
    for (FamilyImport &f : hood.imports) {
        if (is_townie_record(f.file)) {   // the townies: made again from their names, bodies and heads
            if (Family *family = hood.family_by_id(f.family); family && family->made)
                family->imported = true;
            for (const FamilyImport::Member &member : f.members) {
                if (std::any_of(hood.made.begin(), hood.made.end(), [&](const MadeSim &k) { return k.guid == member.guid; }))
                    continue;
                auto look = std::find_if(hood.townies.begin(), hood.townies.end(), [&](const TownieLook &t) { return t.guid == member.guid; });
                MadeSim m;
                if (look == hood.townies.end() || !townie_made(content, *look, m)) {
                    say(f.file + ": one of its Sims can't be made again");
                    continue;
                }
                if (const Neighbor *n = hood.by_id(member.neighbor))
                    m.person_data = n->person_data;
                register_made(content, &hood, m);
                if (Neighbor *n = hood.by_id(member.neighbor); n && n->name.empty())
                    n->name = m.name;
                hood.made.push_back(std::move(m));
            }
            continue;
        }
        f.path = fam_path(folder, root, f.file);
        if (Family *family = hood.family_by_id(f.family); family && family->made)
            family->imported = true;
        for (const FamilyImport::Member &m : f.members)
            if (m.old_guid != 0 && m.guid != 0)
                hood.guid_alias[m.old_guid] = m.guid;
        if (f.house != 0 && !f.path.empty())
            hood.house_files[f.house] = f.path;
        auto is_made = [&](uint32_t guid) {
            return std::any_of(hood.made.begin(), hood.made.end(), [&](const MadeSim &k) { return k.guid == guid; });
        };
        for (const FamilyImport::Member &m : f.members)
            file_sims.push_back(m.guid);
        // From the cache when it has them all (no reading of the family file); else from the file.
        if (std::all_of(f.members.begin(), f.members.end(),
                        [&](const FamilyImport::Member &m) { return is_made(m.guid) || kept.count(m.guid); })) {
            for (const FamilyImport::Member &member : f.members) {
                if (is_made(member.guid))
                    continue;
                MadeSim m = kept[member.guid];
                m.neighbor = member.neighbor;
                if (const Neighbor *n = hood.by_id(member.neighbor))
                    m.person_data = n->person_data;
                register_made(content, &hood, m);
                if (Neighbor *n = hood.by_id(member.neighbor); n && n->name.empty())
                    n->name = m.name;
                hood.made.push_back(std::move(m));
            }
            continue;
        }
        lacking = true;
        FamFile fam;
        std::string err;
        if (f.path.empty() || !read_fam(f.path, fam, err, false)) {
            say(f.file + ": its Sims can't be made again: " + (f.path.empty() ? std::string("the file isn't there") : err));
            continue;
        }
        for (const FamilyImport::Member &member : f.members) {
            if (is_made(member.guid))
                continue;
            auto sim = std::find_if(fam.sims.begin(), fam.sims.end(), [&](const FamSim &s) { return s.old_id == member.old_id; });
            MadeSim m;
            if (sim == fam.sims.end() || !made_from(content, *sim, m))
                continue;
            m.guid = member.guid;
            m.neighbor = member.neighbor;
            if (const Neighbor *n = hood.by_id(member.neighbor))
                m.person_data = n->person_data;
            register_made(content, &hood, m);
            if (Neighbor *n = hood.by_id(member.neighbor); n && n->name.empty())
                n->name = m.name;
            hood.made.push_back(std::move(m));
        }
    }
    if (!cache.empty() && lacking && !file_sims.empty()) {
        std::vector<const MadeSim *> sims;
        for (const MadeSim &m : hood.made)
            if (std::find(file_sims.begin(), file_sims.end(), m.guid) != file_sims.end())
                sims.push_back(&m);
        write_cache(cache, sims);
        say("the family files' Sims kept in " + cache + " (" + std::to_string(sims.size()) + ")");
    }
}

} // namespace

ImportResult import_families(Content &content, Neighborhood &hood, const std::string &folder,
                             const std::function<bool(int house)> &house_has_save, const std::string &cache)
{
    const auto started = std::chrono::steady_clock::now();
    ImportResult res;
    const std::string &root = content.root();
    const bool list = std::getenv("TS_IMPORTS") != nullptr;   // debug: what was brought in, and what wasn't and why
    auto say = [&](const std::string &line) {
        if (list)
            std::printf("import: %s\n", line.c_str());
        res.lines.push_back(line);
    };
    auto done = [&]() -> ImportResult & {
        link_imports(content, hood, folder, root, say, cache, res.families > 0);
        // Saves written before 2026-12-07 have an imported family's flags word at 0 (imported_flags): the phone
        // refuses to call them until their lot is next opened and saved. While the lot has no save of ours it is
        // still the family file's own lot, so the file's bit 0 is what the lot holds: taken from it. Not for a
        // family since moved (its house not the file's), nor a lot with a save (its own census stands: a family
        // that sold its phone stays 0). Only ever raises the bit. TS_IMPORT_FAMILY_FLAGS_OLD=1: left as saved.
        if (!std::getenv("TS_IMPORT_FAMILY_FLAGS_OLD"))
            for (const FamilyImport &f : hood.imports) {
                Family *family = is_townie_record(f.file) || f.path.empty() ? nullptr : hood.family_by_id(f.family);
                if (!family || !family->imported || family->house == 0 || family->house != f.house || (family->flags & 1) ||
                    (house_has_save && house_has_save(family->house)))
                    continue;
                int file_flags = 0;
                if (!read_fam_flags(f.path, file_flags) || !imported_flags(file_flags))
                    continue;
                family->flags |= imported_flags(file_flags);
                say(f.file + ": family " + std::to_string(family->id) + " (lot " + std::to_string(family->house) +
                    ", no save of it) given its file's phone bit: flags now " + std::to_string(family->flags));
            }
        res.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
        if (list) {
            std::printf("import: %d families, %d Sims brought in (%d into their houses), %lu known in all, %.1f ms\n", res.families,
                        res.sims, res.housed, (unsigned long)hood.imports.size(), res.ms);   // (%lu: the Vita's printf has no %zu)
            for (const FamilyImport &f : hood.imports)
                std::printf("import: known: %s, family %d, house %d, %lu Sims, file %s\n", f.file.c_str(), int(f.family), f.house,
                            (unsigned long)f.members.size(), f.path.empty() ? "(not found)" : f.path.c_str());
            for (const Family &f : hood.families)   // (each family's flags word: bit 0 phone, bit 1 baby)
                if (f.house != 0)
                    std::printf("import: family %d (%s), lot %d, flags 0x%x%s\n", int(f.id), f.name.c_str(), f.house, unsigned(f.flags),
                                f.imported ? ", imported" : "");
        }
        return res;
    };
    if (std::getenv("TS_IMPORT_OFF")) {   // debug: nothing brought in, as before
        say("off (TS_IMPORT_OFF)");
        return done();
    }
    // The exe's test: a neighbourhood whose NGBH is older than version 0x45 hasn't
    // had its Patch families (a later one carries a flag for it, off once the exe has saved it, which
    // it does as soon as they're in). The install's copies are 0x3e and 0x3f; the Legacy Collection's
    // own (its Saved Games folder: these families already in, their files gone from Patch) 0x49.
    if (hood.ngbh_version == 0 || hood.ngbh_version >= 0x45) {
        char text[96];
        std::snprintf(text, sizeof text, "nothing to bring in: the neighbourhood's NGBH is version 0x%x (the game's own import is done)",
                      unsigned(hood.ngbh_version));
        say(text);
        return done();
    }
    std::string dir = patch_dir(folder);
    std::vector<std::string> files = fam_files(dir);
    if (files.empty()) {   // (a copy of the install without the Patch folders: the same six files)
        dir = template_dir(root);
        files = fam_files(dir);
    }
    const std::string hood_name = lower(fs::u8path(folder).filename().u8string());
    for (const std::string &file : files) {
        if (std::any_of(hood.imports.begin(), hood.imports.end(), [&](const FamilyImport &f) { return lower(f.file) == lower(file); }))
            continue;   // brought in before (the mark stays when the family has gone)
        const std::string path = (fs::u8path(dir) / fs::u8path(file)).u8string();
        FamFile fam;
        std::string err;
        if (!read_fam(path, fam, err, true)) {
            say(file + ": not brought in: " + err);
            continue;
        }
        // The family's id (as the exe): the file's when no family here has it, else the lowest
        // free from 1 (the user's own families were numbered from 6 up: the Kats' 6 is the first
        // of them). The Strays must be 4000, the id the game's code asks for them by: the exe
        // renumbers a family that has it first; here they are left until it's free.
        auto taken = [&](int id) {
            return std::any_of(hood.families.begin(), hood.families.end(), [&](const Family &f) { return f.id == id; });
        };
        int id = fam.id;
        if (id >= 2000 && taken(id)) {
            say(file + ": not brought in: family " + std::to_string(id) + " is another's here");
            continue;
        }
        if (id <= 0 || taken(id))
            for (id = 1; taken(id); id++) {
            }
        if (id >= 0x8000) {
            say(file + ": not brought in: no family id free");
            continue;
        }
        Family family;
        family.made = true;
        family.imported = true;
        family.id = int16_t(id);
        family.name = fam.name;
        family.friends = fam.friends;
        family.flags = imported_flags(fam.flags);
        family.number = 1;
        for (const Family &f : hood.families)
            family.number = std::max(family.number, f.number + 1);
        // The house: taken when it is as the install left it. (The exe takes it whatever is there:
        // a family in it is evicted to the bin with its money and the house's worth, and the lot's
        // file replaced by the family's.)
        std::string kept;
        if (fam.house != 0) {
            if (!hood.houses.count(fam.house))
                kept = "there is no such lot";
            else if (const Family *there = hood.family_in_house(fam.house))
                kept = "the " + there->name + " family lives there";
            else if (house_has_save && house_has_save(fam.house))
                kept = "the lot has a save";
            else if (hood.bulldozed.count(fam.house))
                kept = "the lot was bulldozed";
            else if (hood.lot_values.count(fam.house))
                kept = "the lot was built on";
            else if (hood.lot_texts.count(fam.house))
                kept = "the lot was named by the player";
        }
        if (fam.house != 0 && kept.empty()) {
            family.house = fam.house;
            family.budget = fam.budget;
            family.net_worth = fam.value;
        } else {   // to the bin, with what the house was worth (as the exe's evicted family)
            family.house = 0;
            family.budget = fam.budget + (fam.house != 0 ? fam.value : 0);
            family.net_worth = 0;
        }
        // Its Sims: made ones (made_from), each with a GUID
        // that is the same whenever this file is brought into this neighbourhood (the exe's are
        // the clock's: ours must come out the same if the neighbourhood's save wasn't written
        // before a lot's was), the next neighbour ids, the file's person data but the neighbour
        // id (31) and family (61), and the relationships between them by the new ids.
        int16_t next = hood.saved_neighbor_top;
        for (const Neighbor &n : hood.neighbors)
            next = std::max(next, n.id);
        FamilyImport rec;
        rec.file = file;
        rec.family = family.id;
        rec.house = family.house;
        std::vector<MadeSim> made;
        std::vector<const FamSim *> from;
        std::map<int, int16_t> new_id;
        for (size_t i = 0; i < fam.sims.size(); i++) {
            const FamSim &sim = fam.sims[i];
            MadeSim m;
            if (!made_from(content, sim, m)) {
                say(file + ": " + sim.name + " left out: no template object for them");
                continue;
            }
            uint32_t h = 2166136261u;
            for (char c : hood_name + "/" + lower(file) + "#" + std::to_string(i))
                h = (h ^ uint8_t(c)) * 16777619u;
            m.guid = 0xF1000000u | (h & 0xffffffu);
            auto used = [&](uint32_t guid) {
                return content.object(guid) != nullptr ||
                       std::any_of(hood.made.begin(), hood.made.end(), [&](const MadeSim &k) { return k.guid == guid; }) ||
                       std::any_of(made.begin(), made.end(), [&](const MadeSim &k) { return k.guid == guid; });
            };
            while (used(m.guid))
                m.guid = 0xF1000000u | ((m.guid + 1) & 0xffffffu);
            m.neighbor = ++next;
            m.person_data = sim.person_data;
            m.person_data.resize(std::max<size_t>(m.person_data.size(), 88), 0);
            m.person_data[31] = m.neighbor;
            m.person_data[61] = family.id;
            give_made_defaults(m.person_data, &m.body);   // (the autonomy level, 0 in the files' records: as every made Sim's on loading)
            new_id[sim.old_id] = m.neighbor;
            rec.members.push_back({ sim.old_id, sim.old_guid, m.guid, m.neighbor });
            family.members.push_back(m.guid);
            made.push_back(std::move(m));
            from.push_back(&sim);
        }
        if (made.empty()) {
            say(file + ": not brought in: none of its Sims could be made");
            continue;
        }
        for (size_t i = 0; i < made.size(); i++) {
            const MadeSim &m = made[i];
            register_made(content, &hood, m);   // (the neighbour too, when the GUID is new to the content)
            if (!hood.by_id(m.neighbor)) {
                Neighbor n;
                n.id = m.neighbor;
                n.guid = m.guid;
                n.name = m.name;
                n.person_data = m.person_data;
                hood.neighbors.push_back(std::move(n));   // (the highest id: the list stays in order)
            }
            // Only those with the family's own Sims come along (the exe's loop over the eight ids);
            // a record's entry for itself, which some files have, not.
            if (Neighbor *n = hood.by_id(m.neighbor))
                for (const auto &[other, values] : from[i]->relationships)
                    if (auto it = new_id.find(other); it != new_id.end() && it->second != m.neighbor)
                        n->relationships[it->second] = values;
            hood.made.push_back(m);
        }
        std::string text = file + ": the " + family.name + " family brought in as family " + std::to_string(family.id);
        if (family.id != fam.id)
            text += " (the file's " + std::to_string(fam.id) + " is another's)";
        text += ", " + std::to_string(made.size()) + " Sims (neighbours " + std::to_string(made.front().neighbor) + "-" +
                std::to_string(made.back().neighbor) + "), ";
        if (family.house != 0)
            text += "into house " + std::to_string(family.house) + ", $" + std::to_string(family.budget) + " and a house worth $" +
                    std::to_string(family.net_worth);
        else if (fam.house != 0)
            text += "to the bin with $" + std::to_string(family.budget) + ", house " + std::to_string(fam.house) + " not taken: " + kept;
        else
            text += "no house, $" + std::to_string(family.budget);
        say(text);
        res.families++;
        res.sims += int(made.size());
        res.housed += family.house != 0 ? 1 : 0;
        hood.families.push_back(std::move(family));
        hood.imports.push_back(std::move(rec));
    }
    ensure_townies(content, hood, hood_name, say, res);
    return done();
}

void set_import_store(const std::string &dir)
{
    g_import_store = dir;
}

namespace {

// plan_family_import and apply_family_import: the same steps, the neighbourhood changed only when `apply`.
bool family_import(Content &content, Neighborhood &hood, const std::string &folder, const std::string &path, const std::string &stored,
                   FamilyImportPlan &plan, bool apply, std::string &error)
{
    plan = FamilyImportPlan();
    FamFile fam;
    if (!read_fam(path, fam, error, true))
        return false;
    if (fam.sims.empty()) {
        error = "it has no Sims";
        return false;
    }
    plan.family_name = fam.name;
    for (const FamSim &s : fam.sims)
        plan.sims.push_back(s.name);
    plan.house = fam.house != 0 && hood.houses.count(fam.house) ? fam.house : 0;
    auto is_made = [&](uint32_t guid) {
        return std::any_of(hood.made.begin(), hood.made.end(), [&](const MadeSim &k) { return k.guid == guid; });
    };
    auto first_name = [&](uint32_t guid) -> std::string {
        for (const MadeSim &m : hood.made)
            if (m.guid == guid)
                return lower(m.name);
        if (const ObjectInfo *info = content.object(guid)) {
            const std::string &l = info->label;   // "user00010 - Bella", when it has no catalogue name
            const size_t dash = l.find(" - ");
            return lower(!info->name.empty() ? info->name : dash != std::string::npos ? l.substr(dash + 3) : l);
        }
        const Neighbor *n = hood.by_guid(guid);
        return n ? lower(n->name) : std::string();
    };
    // Whether the Sim here is the file's Sim of that name. By the name shown, or the character file's own label
    // ("user00036 - Waggles"): the name shown is the game's language's, and Unleashed's pets have their own only
    // in US English (the template's "Luna" in every other), the premade Sims other names in some (Betty is
    // Paulette in French). In UK English a family exported and brought back kept only its people: its pets were
    // "no longer in the family", new ones made beside them, and the lot's own stood there as strangers
    // (found 2026-11-26). TS_IMPORT_NAME_OLD=1: by the name shown alone.
    static const bool name_old = std::getenv("TS_IMPORT_NAME_OLD") != nullptr;
    auto is_named = [&](uint32_t guid, const std::string &name) {
        if (name.empty())
            return false;
        if (first_name(guid) == lower(name))
            return true;
        if (name_old)
            return false;
        const ObjectInfo *info = content.object(guid);
        const size_t dash = info ? info->label.find(" - ") : std::string::npos;
        return dash != std::string::npos && lower(info->label.substr(dash + 3)) == lower(name);
    };
    // The earlier version: a family here (not the townies' groups) of the same name with a Sim of the same name.
    const Family *earlier = nullptr;
    for (const Family &f : hood.families) {
        if (f.id <= 0 || f.id >= 2000 || f.members.empty() || lower(f.name) != lower(fam.name))
            continue;
        bool same = false;
        for (uint32_t g : f.members)
            for (const FamSim &s : fam.sims)
                same = same || is_named(g, s.name);
        if (same) {
            earlier = &f;
            break;
        }
    }
    const Family *there = plan.house ? hood.family_in_house(plan.house) : nullptr;
    for (const Family *f : { there, earlier })
        if (f && hood.family_away(*f)) {
            plan.vacation = true;
            error = "the " + f->name + " family is away on a trip";
            return false;
        }
    if (there && there != earlier) {
        plan.evicted = there->id;
        plan.evicted_name = there->name;
    }
    plan.vacant_house = plan.house && !there && !hood.bulldozed.count(plan.house);
    // Each of the file's Sims: the earlier version's of the same name, else a new one.
    std::vector<uint32_t> same(fam.sims.size(), 0);
    if (earlier) {
        plan.replaced = earlier->id;
        std::vector<uint32_t> free_ones = earlier->members;
        for (size_t i = 0; i < fam.sims.size(); i++) {
            for (auto it = free_ones.begin(); it != free_ones.end(); ++it)
                if (is_named(*it, fam.sims[i].name)) {
                    same[i] = *it;
                    free_ones.erase(it);
                    break;
                }
            (same[i] ? plan.kept : plan.added).push_back(fam.sims[i].name);
        }
        for (uint32_t g : free_ones) {
            const std::string n = first_name(g);
            plan.left.push_back(n.empty() ? std::string("?") : std::string(1, char(std::toupper(uint8_t(n[0])))) + n.substr(1));
        }
    } else {
        plan.added = plan.sims;
    }
    if (!apply)
        return true;

    // The family living on the lot moves out, as the exe's eviction: to the bin, the house's worth added to its money.
    if (plan.evicted)
        if (Family *f = hood.family_by_id(plan.evicted)) {
            f->budget += std::max(0, f->net_worth);
            f->net_worth = 0;
            f->house = 0;
        }
    // Its id: the earlier version's; else the file's when free, else the lowest free (as the exe).
    auto taken = [&](int id) { return std::any_of(hood.families.begin(), hood.families.end(), [&](const Family &f) { return f.id == id; }); };
    int id = plan.replaced;
    if (!id) {
        id = fam.id;
        if (id <= 0 || id >= 2000 || taken(id))
            for (id = 1; taken(id); id++) {
            }
    }
    Family fresh;
    Family *family = plan.replaced ? hood.family_by_id(plan.replaced) : &fresh;
    if (!plan.replaced) {
        family->made = true;
        family->imported = true;
        family->id = int16_t(id);
        family->number = 1;
        for (const Family &f : hood.families)
            family->number = std::max(family->number, f.number + 1);
    }
    family->name = fam.name;
    family->friends = fam.friends;
    if (!std::getenv("TS_IMPORT_FAMILY_FLAGS_OLD"))   // (the earlier version replaced too: its lot is the file's now)
        family->flags = imported_flags(fam.flags);
    family->house = plan.house;
    if (plan.house) {
        family->budget = fam.budget;
        family->net_worth = fam.value;
    } else {
        family->budget = fam.budget + (fam.house != 0 ? fam.value : 0);
        family->net_worth = 0;
    }
    // Records that gave this lot its file before (an earlier import of this family, a family
    // brought in whose house this was): the lot is this file's now.
    for (FamilyImport &r : hood.imports)
        if (!is_townie_record(r.file) && (r.house == plan.house || (plan.replaced && r.family == plan.replaced)))
            r.house = 0;
    FamilyImport rec;
    rec.file = stored;
    rec.family = int16_t(id);
    rec.house = plan.house;
    int16_t next = hood.saved_neighbor_top;
    for (const Neighbor &n : hood.neighbors)
        next = std::max(next, n.id);
    const std::string hood_name = lower(fs::u8path(folder).filename().u8string());
    std::map<int, int16_t> new_id;   // the file's neighbour id -> ours
    std::vector<uint32_t> members;
    for (size_t i = 0; i < fam.sims.size(); i++) {
        const FamSim &sim = fam.sims[i];
        std::vector<int16_t> person = sim.person_data;
        person.resize(std::max<size_t>(person.size(), 88), 0);
        person[61] = int16_t(id);
        if (same[i] && !is_made(same[i]) && content.object(same[i])) {
            // One of the game's own Sims (the Goths' Mortimer): stays itself, updated from the file.
            if (Neighbor *n = hood.by_guid(same[i])) {
                person[31] = n->id;
                n->person_data = person;
                n->body = sim.body;   // (as clothes changed in play: the neighbourhood's save keeps it)
                if (!sim.tokens.empty())
                    n->tokens = sim.tokens;
                content.set_body_strings(same[i], sim.body);
                new_id[sim.old_id] = n->id;
            }
            members.push_back(same[i]);
            continue;
        }
        MadeSim m;
        if (!made_from(content, sim, m)) {
            plan.added.erase(std::remove(plan.added.begin(), plan.added.end(), sim.name), plan.added.end());
            continue;   // (a pet without Unleashed's templates: the exe leaves it out too)
        }
        if (same[i]) {   // one made here before (an earlier import): its GUID and neighbour id kept
            auto old = std::find_if(hood.made.begin(), hood.made.end(), [&](const MadeSim &k) { return k.guid == same[i]; });
            m.guid = old->guid;
            m.neighbor = old->neighbor;
            hood.made.erase(old);
        } else {
            uint32_t h = 2166136261u;
            for (char c : hood_name + "/" + lower(stored) + "#" + std::to_string(i))
                h = (h ^ uint8_t(c)) * 16777619u;
            m.guid = 0xF1000000u | (h & 0xffffffu);
            while (content.object(m.guid) || is_made(m.guid))
                m.guid = 0xF1000000u | ((m.guid + 1) & 0xffffffu);
            m.neighbor = ++next;
        }
        person[31] = m.neighbor;
        m.person_data = person;
        give_made_defaults(m.person_data, &m.body);
        register_made(content, &hood, m);
        if (Neighbor *n = hood.by_id(m.neighbor)) {
            n->guid = m.guid;
            n->name = m.name;
            n->person_data = m.person_data;
            n->tokens = sim.tokens;
        } else {
            Neighbor added;
            added.id = m.neighbor;
            added.guid = m.guid;
            added.name = m.name;
            added.person_data = m.person_data;
            added.tokens = sim.tokens;
            hood.neighbors.push_back(std::move(added));
        }
        new_id[sim.old_id] = m.neighbor;
        rec.members.push_back({ sim.old_id, sim.old_guid, m.guid, m.neighbor });
        members.push_back(m.guid);
        hood.made.push_back(std::move(m));
    }
    if (members.empty()) {
        error = "none of its Sims could be made";
        return false;   // (the eviction above stands: the caller doesn't save the neighbourhood)
    }
    // Their feelings for each other, by the new ids (only the family's own, as the exe).
    for (const FamSim &sim : fam.sims)
        if (auto me = new_id.find(sim.old_id); me != new_id.end())
            if (Neighbor *n = hood.by_id(me->second))
                for (const auto &[other, values] : sim.relationships)
                    if (auto it = new_id.find(other); it != new_id.end() && it->second != me->second)
                        n->relationships[it->second] = values;
    family->members = members;
    for (Family &o : hood.families)   // (one of them counted in another family here: in this one now)
        if (&o != family)
            o.members.erase(std::remove_if(o.members.begin(), o.members.end(),
                                           [&](uint32_t g) { return std::find(members.begin(), members.end(), g) != members.end(); }),
                            o.members.end());
    if (plan.house) {   // what the neighbourhood keeps of the lot: residential, and worth what its file says
        hood.zoning[plan.house] = 0;
        hood.bulldozed.erase(plan.house);
        hood.lot_values.erase(plan.house);
    }
    plan.family = int16_t(id);
    if (!plan.replaced)
        hood.families.push_back(std::move(fresh));
    hood.imports.push_back(std::move(rec));
    link_imports(content, hood, folder, content.root(), [](const std::string &) {}, std::string(), true);
    return true;
}

} // namespace

bool plan_family_import(Content &content, const Neighborhood &hood, const std::string &path, FamilyImportPlan &plan, std::string &error)
{
    return family_import(content, const_cast<Neighborhood &>(hood), std::string(), path, std::string(), plan, false, error);
}

bool apply_family_import(Content &content, Neighborhood &hood, const std::string &folder, const std::string &path,
                         const std::string &stored, FamilyImportPlan &plan, std::string &error)
{
    return family_import(content, hood, folder, path, stored, plan, true, error);
}

bool imported_face(const Neighborhood &hood, uint32_t guid, std::vector<uint8_t> &bmp)
{
    for (const FamilyImport &f : hood.imports)
        for (const FamilyImport::Member &m : f.members) {
            if (m.guid != guid)
                continue;
            if (f.path.empty())
                return false;
            std::vector<uint8_t> bytes;
            IffFile iff;
            std::string err;
            if (!read_iff_chunks(f.path, { "BMP_ " + std::to_string(int(uint16_t(m.old_id))) }, bytes) ||
                !parse_iff(bytes.data(), bytes.size(), iff, err))
                return false;
            const IffChunk *c = iff.find("BMP_", uint16_t(m.old_id));
            if (!c || c->size == 0)
                return false;
            bmp.assign(bytes.begin() + std::ptrdiff_t(c->offset), bytes.begin() + std::ptrdiff_t(c->offset + c->size));
            return true;
        }
    return false;
}

} // namespace ts
