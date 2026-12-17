#include "core/env.h"
#include "core/memory_kind.h"
#include "world/characters.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "core/bmp.h"
#include "core/strings.h"
#include "files/install.h"

namespace ts {

CharacterLibrary::CharacterLibrary(Content &content) : content_(content), pose_cache_(std::make_unique<PoseCache>()) {}

CharacterLibrary::~CharacterLibrary() = default;

namespace {

std::string lower(std::string s)
{
    for (char &c : s)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// A search for a suit through other files than its own, said when it went through more than 8 of them (the
// search that read some 840 files one by one, 0.8 s on the console and 9 s with the card busy: 2026-12-01),
// and always with TS_SUIT_LOG.
// (`among`: which search it was. The accessories' is the one the table is for: a line of it over 8 files means
// the table was not used. The other, among the files with the suit's last word in their names, goes through
// 12 to 40 files by design.)
void say_search(const std::string &name, int gone_through, int reads, std::chrono::steady_clock::time_point from,
                const std::string &where, const char *among)
{
    static const bool always = std::getenv("TS_SUIT_LOG") != nullptr;
    if (gone_through <= 8 && !always)
        return;
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
    std::printf("suit search: \"%s\": %d files gone through, %d read from the card, %.0f ms, %s%s (%s)\n", name.c_str(), gone_through,
                reads, ms, where.empty() ? "nowhere" : "found in ", where.c_str(), among);
}

} // namespace

const CharacterFile *CharacterLibrary::character_file(const std::string &base, int *reads)
{
    MemScope scope(MemKind::Meshes);   // (placed and counted as such on the Vita: core/memory_kind.h)
    const std::string key = lower(base);
    {
        std::lock_guard<std::recursive_mutex> hold(lock_);
        auto it = files_.find(key);
        if (it != files_.end())
            return it->second.get();
    }
    std::unique_ptr<CharacterFile> f;   // read without the lock
    std::vector<uint8_t> bytes;
    std::string err;
    // Expansion and download versions are binary; some base-game suits are only text.
    if (const FileRef *ref = content_.file(key + ".cmx.bcf")) {
        auto c = std::make_unique<CharacterFile>();
        if (reads)
            ++*reads;
        if (read_ref(*ref, bytes) && parse_bcf(bytes.data(), bytes.size(), *c, err))
            f = std::move(c);
    }
    if (!f)
        if (const FileRef *ref = content_.file(key + ".cmx")) {
            auto c = std::make_unique<CharacterFile>();
            if (reads)
                ++*reads;
            if (read_ref(*ref, bytes) && parse_cmx(bytes.data(), bytes.size(), *c, err))
                f = std::move(c);
        }
    std::lock_guard<std::recursive_mutex> hold(lock_);
    auto [it, fresh] = files_.emplace(key, nullptr);   // (the other thread may have it by now)
    if (fresh)
        it->second = std::move(f);
    return it->second.get();
}

const CharSkeleton *CharacterLibrary::skeleton(const std::string &name)
{
    MemScope scope(MemKind::Meshes);   // (placed and counted as such on the Vita: core/memory_kind.h)
    // (adult-skeleton and child-skeleton; the pets' are Unleashed's dog_skeleton and kat_skeleton)
    for (const std::string &base : { name + "-skeleton", name + "_skeleton", name })
        if (const CharacterFile *f = character_file(base))
            for (const CharSkeleton &s : f->skeletons)
                if (iequals_path(s.name, name))
                    return &s;
    return nullptr;
}

const Suit *CharacterLibrary::suit(const std::string &name)
{
    const Suit *found = suit_lookup(name);
    // A name nothing has: said once, with the name. The Sim is drawn without that part and nothing else says
    // so: a thing in a hand that is not there was only ever found by somebody noticing it by eye (the street
    // player's saxophone, 2026-12-01). "none" and the empty name are how a look says "no hand".
    if (!found && !name.empty() && !iequals_path(name, "none")) {
        bool first;
        {
            std::lock_guard<std::recursive_mutex> hold(lock_);
            first = suits_not_found_.insert(lower(name)).second;
        }
        if (first)
            std::printf("suit not found: \"%s\": no character file has a suit of that name; nothing is drawn for it\n", name.c_str());
    }
    return found;
}

std::string CharacterLibrary::texture_name(const Image *image) const
{
    std::lock_guard<std::recursive_mutex> hold(lock_);
    for (const auto &[name, img] : textures_)
        if (img.get() == image)
            return name;
    return image && image == flat_.get() ? "(flat)" : "(not the library's)";
}

const Image *CharacterLibrary::flat_texture()
{
    MemScope scope(MemKind::Textures);   // (placed and counted as such on the Vita: core/memory_kind.h)
    std::lock_guard<std::recursive_mutex> hold(lock_);
    if (!flat_) {
        flat_ = std::make_unique<Image>();
        flat_->width = flat_->height = 4;
        flat_->rgba.assign(16, 0xffffffffu);
    }
    return flat_.get();
}

bool CharacterLibrary::first_not_found(const std::string &what)
{
    std::lock_guard<std::recursive_mutex> hold(lock_);
    return suits_not_found_.insert(what).second;
}

const Suit *CharacterLibrary::suit_lookup(const std::string &name)
{
    MemScope scope(MemKind::Meshes);   // (placed and counted as such on the Vita: core/memory_kind.h)
    if (const CharacterFile *f = character_file(name)) {
        for (const Suit &s : f->suits)
            if (iequals_path(s.name, name))
                return &s;
        // The file named after it, with one suit under another name ending in the same word: that
        // one. Deluxe's harlequin (b511fafit_harlequin.cmx.bcf, Create-A-Sim's name from the file)
        // calls its suit "b511fafit_01_harlequin": drawn without a body (2026-11-10); the child head
        // c203mc_creepyben's is "c203fc_creepyben". (Not "adult" -> "adult-needs", "dog-censor" ->
        // "dog-needs": other things.) TS_SUIT_ONE_OFF=1: as before.
        static const bool one_off = std::getenv("TS_SUIT_ONE_OFF") != nullptr;
        if (!one_off && f->suits.size() == 1) {
            const auto last_word = [](const std::string &s) {
                const size_t us = s.rfind('_');
                return us == std::string::npos ? std::string() : lower(s.substr(us + 1));
            };
            const std::string word = last_word(name);
            if (!word.empty() && word == last_word(f->suits.front().name))
                return &f->suits.front();
            // ... or under the file's name less its last word: Hot Date's shop sleepwear L401FaFat_black.cmx
            // holds the suit "L401FAFat" (the three L401 for women and the three L406 for men, each build).
            // The exe goes by the suit's own name (it registers every suit of every character file under the
            // name read from the file, and a look is put on by that name
            // exactly), so it has these as "L401FAFat". Ours lists what is on
            // sale by the files' names, offered all six, set the file's name in the look, found no suit of that
            // name and drew the Sim with no body in their sleepwear (found by reading, 2026-12-02; nobody had
            // bought one). TS_SUIT_FILE_WORD_OFF=1: as before.
            static const bool file_word_off = std::getenv("TS_SUIT_FILE_WORD_OFF") != nullptr;
            if (!file_word_off) {
                const std::string own = lower(f->suits.front().name), asked = lower(name);
                if (!own.empty() && asked.size() > own.size() + 1 && asked.compare(0, own.size(), own) == 0 && asked[own.size()] == '_')
                    return &f->suits.front();
            }
        }
    }
    // An object's accessory ("suit-book101", the bookcase's STR# 304) is in accessory-book101.cmx.
    if (name.size() > 5 && iequals_path(name.substr(0, 5), "suit-"))
        return accessory_suit(name);
    if (const Suit *s = suit_elsewhere(name))
        return s;
    // Some accessories are named without "suit-": the hand puppets' "puppet-monkey" (and its
    // "-open", the mouth open), in accessory-puppet-monkey.cmx. Not found, the puppet wasn't drawn
    // while the animation took the hand away for it (gesture 3, none): "Entertain with puppet" left
    // John with no hand (the user's report, 2026-11-06). TS_ACCESSORY_PLAIN_OFF=1: as before.
    // (Only the file named after it: no search of every accessory file for a name that isn't one.)
    static const bool plain_off = std::getenv("TS_ACCESSORY_PLAIN_OFF") != nullptr;
    // (Three letters count: the dance floor's "lei", in accessory-lei.cmx, the one name the audit of
    // every object's STR# 304 found that the exe's exact-name lookup has and ours didn't, 2026-11-10.
    // TS_ACCESSORY_SHORT_OLD=1: four at least, as before.)
    static const bool short_old = std::getenv("TS_ACCESSORY_SHORT_OLD") != nullptr;
    if (plain_off || name.size() < (short_old ? 4u : 3u) || iequals_path(name, "none"))
        return nullptr;
    if (const CharacterFile *f = character_file("accessory-" + name)) {
        for (const Suit &s : f->suits)
            if (iequals_path(s.name, name))
                return &s;
        if (!f->suits.empty())
            return &f->suits.front();
    }
    return nullptr;
}

// The game loads every character file and finds a suit by its own name; ours reads the file named
// after the suit. Ten townies' bodies and heads (Melissa's b634fafitlgt_petrova in B634FA_Petrova.cmx,
// Oliver's head c630mamed_locke in C630MA_Locke.cmx, ...) weren't found and drew as a floating head
// or a headless body. On a miss: the character files whose names start with the suit's first four
// letters and have its last word ("petrova") in them. TS_SUIT_ELSEWHERE_OFF=1: as before.
const Suit *CharacterLibrary::suit_elsewhere(const std::string &name)
{
    static const bool off = std::getenv("TS_SUIT_ELSEWHERE_OFF") != nullptr;
    const std::string key = lower(name);
    if (off || key.size() < 6 || key == "none")
        return nullptr;
    {
        std::lock_guard<std::recursive_mutex> hold(lock_);
        auto it = elsewhere_suits_.find(key);
        if (it != elsewhere_suits_.end())
            return it->second;
    }
    const size_t us = key.rfind('_');
    std::string word = us == std::string::npos ? std::string() : key.substr(us + 1);
    while (!word.empty() && std::isdigit(uint8_t(word.back())))
        word.pop_back();
    const std::string head = key.substr(0, 4);
    const Suit *found = nullptr;
    const auto from = std::chrono::steady_clock::now();
    int gone_through = 0, reads = 0;
    std::string where;
    // The files that have a suit of this name are known (Content::suit_files, made with the index): only
    // those are read, in the order and by the rule of the search below, which read every file with the word
    // in its name to see. TS_SUIT_TABLE_OFF=1: the search, as before.
    // Only with the wide table (TS_SUIT_TABLE_WIDE=1). The table is made over the accessory files alone now
    // (Content::suits_wide), which this search does not look in: it goes through its 12 to 40 files as it
    // always did, a townie's body or head the first time they are drawn.
    if (word.size() >= 3 && content_.suits_indexed() && content_.suits_wide()) {
        if (const std::vector<std::string> *holders = content_.suit_files(name))
            for (const std::string &base : *holders) {
                if (base == key || base.find(word) == std::string::npos)
                    continue;
                gone_through++;
                if (const CharacterFile *cf = character_file(base, &reads))
                    for (const Suit &s : cf->suits)
                        if (iequals_path(s.name, name)) {
                            found = &s;
                            where = base;
                            break;
                        }
                if (found)
                    break;
            }
    } else if (word.size() >= 3)
        for (const std::string &file : content_.file_names()) {
            std::string f = lower(file);
            const size_t slash = f.find_last_of("/\\");
            if (slash != std::string::npos)
                f = f.substr(slash + 1);
            std::string base;
            if (f.size() > 8 && f.compare(f.size() - 8, 8, ".cmx.bcf") == 0)
                base = f.substr(0, f.size() - 8);
            else if (f.size() > 4 && f.compare(f.size() - 4, 4, ".cmx") == 0)
                base = f.substr(0, f.size() - 4);
            else
                continue;
            // (Its last word anywhere in the file's name: the organ grinder's head OrganMAfat_Grinder is
            // in corganmafat_grinder.cmx; the first four letters were a first guess and miss that.)
            (void)head;
            if (base == key || base.find(word) == std::string::npos)
                continue;
            gone_through++;
            if (const CharacterFile *cf = character_file(base, &reads))
                for (const Suit &s : cf->suits)
                    if (iequals_path(s.name, name)) {
                        found = &s;
                        where = base;
                        break;
                    }
            if (found)
                break;
        }
    // The other way round: a suit asked for by its own name, in a file named with a word more ("L401FAFat", as
    // the exe has it and as a look written by the original names it: a family brought over wearing one). The
    // files whose name is this one and "_" and more, for a suit of exactly this name. TS_SUIT_FILE_WORD_OFF=1:
    // not looked for, as before.
    static const bool file_word_off = std::getenv("TS_SUIT_FILE_WORD_OFF") != nullptr;
    if (!found && !file_word_off)
        for (const std::string &file : content_.file_names_beginning(key + "_")) {   // (the index's names are folded as `key` is)
            std::string base;
            if (file.size() > 8 && file.compare(file.size() - 8, 8, ".cmx.bcf") == 0)
                base = file.substr(0, file.size() - 8);
            else if (file.size() > 4 && file.compare(file.size() - 4, 4, ".cmx") == 0)
                base = file.substr(0, file.size() - 4);
            else
                continue;
            gone_through++;
            if (const CharacterFile *cf = character_file(base, &reads))
                for (const Suit &s : cf->suits)
                    if (iequals_path(s.name, name)) {
                        found = &s;
                        where = base;
                        break;
                    }
            if (found)
                break;
        }
    say_search(name, gone_through, reads, from, where, "among the files with its last word in their names");
    if (std::getenv("TS_SUIT_LOG"))   // debug
        std::printf("suit %s: %s\n", name.c_str(), found ? "found in another file" : "not found anywhere");
    std::lock_guard<std::recursive_mutex> hold(lock_);
    elsewhere_suits_.emplace(key, found);
    return found;
}

const Suit *CharacterLibrary::accessory_suit(const std::string &name)
{
    MemScope scope(MemKind::Meshes);   // (placed and counted as such on the Vita: core/memory_kind.h)
    const std::string key = lower(name);
    {
        std::lock_guard<std::recursive_mutex> hold(lock_);
        auto it = accessory_suits_.find(key);
        if (it != accessory_suits_.end())
            return it->second;
    }
    const auto in = [&](const CharacterFile *f) -> const Suit * {
        if (f)
            for (const Suit &s : f->suits)
                if (iequals_path(s.name, name))
                    return &s;
        return nullptr;
    };
    const std::string base = key.substr(5);
    const Suit *found = in(character_file("accessory-" + base));
    if (!found)
        if (const CharacterFile *f = character_file("accessory-" + base); f && !f->suits.empty())
            found = &f->suits.front();
    if (!found) {
        // The file isn't always named after its suit (suit-trashbag is in accessory-trashbag-export.cmx,
        // the plunger, scrub brush and mop likewise): look in the accessory files, those whose
        // name has the suit's in it first, then the rest (once per name: kept, found or not).
        const auto from = std::chrono::steady_clock::now();
        int gone_through = 0, reads = 0;
        std::string where;
        std::vector<std::string> near, rest;
        // ("accessory", with or without the hyphen: the squeeze mop's is accessorymopexport.cmx,
        // the one such file, so nobody mopping a flood held a mop: the user's report, 2026-11-10.
        // TS_ACCESSORY_HYPHEN_OLD=1: only "accessory-", as before.)
        static const bool hyphen_old = std::getenv("TS_ACCESSORY_HYPHEN_OLD") != nullptr;
        // The files that have a suit of this name are known (Content::suit_files, made with the index): the
        // accessory files among them are the whole search, in its order, and a name no file has reads
        // nothing. Going through every accessory file to see was some 870 small reads the first time in a
        // launch (the spatula, the watering can, the sponge: 0.8 s on the console, and 9 s while the
        // catalogue's descriptions had the card), with the posing thread holding the library the while.
        // TS_SUIT_TABLE_OFF=1: every accessory file, as before.
        const bool table = content_.suits_indexed();
        if (table)
            if (const std::vector<std::string> *holders = content_.suit_files(name))
                for (const std::string &stem : *holders) {
                    if (stem.compare(0, hyphen_old ? 10 : 9, hyphen_old ? "accessory-" : "accessory") != 0 || stem == "accessory-" + base)
                        continue;
                    (stem.find(base) != std::string::npos ? near : rest).push_back(stem);
                }
        for (const std::string &file : table ? std::vector<std::string>() : content_.file_names()) {
            if (file.compare(0, hyphen_old ? 10 : 9, hyphen_old ? "accessory-" : "accessory") != 0)
                continue;
            std::string stem = file;
            for (const char *ext : { ".cmx.bcf", ".cmx" })
                if (stem.size() > std::strlen(ext) && stem.compare(stem.size() - std::strlen(ext), std::string::npos, ext) == 0) {
                    stem.resize(stem.size() - std::strlen(ext));
                    break;
                }
            if (stem == file || stem == "accessory-" + base)
                continue;
            std::vector<std::string> &to = stem.find(base) != std::string::npos ? near : rest;
            if (std::find(to.begin(), to.end(), stem) == to.end())
                to.push_back(stem);
        }
        for (const std::vector<std::string> *list : { &near, &rest })
            for (size_t i = 0; i < list->size() && !found; i++) {
                gone_through++;
                if ((found = in(character_file((*list)[i], &reads))))
                    where = (*list)[i];
            }
        say_search(name, gone_through, reads, from, where, "among the accessory files");
    }
    std::lock_guard<std::recursive_mutex> hold(lock_);
    accessory_suits_[key] = found;
    return found;
}

const CharMesh *CharacterLibrary::mesh(const std::string &name)
{
    MemScope scope(MemKind::Meshes);   // (placed and counted as such on the Vita: core/memory_kind.h)
    const std::string key = lower(name);
    {
        std::lock_guard<std::recursive_mutex> hold(lock_);
        auto it = meshes_.find(key);
        if (it != meshes_.end())
            return it->second.get();
    }
    std::unique_ptr<CharMesh> m;
    std::vector<uint8_t> bytes;
    std::string err;
    for (const char *ext : { ".bmf", ".skn" }) {
        const FileRef *ref = content_.file(key + ext);
        auto c = std::make_unique<CharMesh>();
        if (ref && read_ref(*ref, bytes) &&
            (ext[1] == 'b' ? parse_bmf(bytes.data(), bytes.size(), *c, err) : parse_skn(bytes.data(), bytes.size(), *c, err))) {
            m = std::move(c);
            break;
        }
    }
    std::lock_guard<std::recursive_mutex> hold(lock_);
    auto [it, fresh] = meshes_.emplace(key, nullptr);
    if (fresh)
        it->second = std::move(m);
    return it->second.get();
}

const CharAnimation *CharacterLibrary::animation(const std::string &name)
{
    MemScope scope(MemKind::Animations);   // (placed and counted as such on the Vita: core/memory_kind.h)
    const std::string key = lower(name);
    {
        std::lock_guard<std::recursive_mutex> hold(lock_);
        auto it = animations_.find(key);
        if (it != animations_.end()) {
            it->second.used = std::chrono::steady_clock::now();
            return it->second.anim.get();
        }
    }
    std::unique_ptr<CharAnimation> a;
    // Files hold variations ("adult-idle-armsdown" has "a2o-idle-armsdown-breathe",
    // "-fidget", ...): the content index knows which file has which; a file's own
    // name means its first animation.
    const std::string *bundle = content_.animation_file(key);
    const CharacterFile *f = bundle ? character_file(*bundle) : nullptr;
    if (!f)
        f = character_file(key);
    if (f)
        for (const CharAnimation &candidate : f->animations)
            if (iequals_path(candidate.name, key) || (!bundle && &candidate == &f->animations.front())) {
                auto copy = std::make_unique<CharAnimation>(candidate);
                std::vector<uint8_t> bytes;
                std::string err;
                const FileRef *ref = content_.file(lower(copy->xskill) + ".cfp");
                if (ref && read_ref(*ref, bytes) && decode_cfp(bytes.data(), bytes.size(), *copy, err))
                    a = std::move(copy);
                break;
            }
    std::lock_guard<std::recursive_mutex> hold(lock_);
    auto [it, fresh] = animations_.emplace(key, KeptAnimation{});
    if (fresh)
        it->second.anim = std::move(a);
    it->second.used = std::chrono::steady_clock::now();
    return it->second.anim.get();
}

std::vector<const CharAnimation *> CharacterLibrary::let_go_animations(size_t budget, double recent_seconds,
                                                                       const std::unordered_set<const CharAnimation *> &playing)
{
    std::lock_guard<std::recursive_mutex> hold(lock_);
    let_go_count_++;   // (the poses' kept lookups: see PoseLookups)
    auto bytes_of = [](const CharAnimation &a) {
        return a.translations.size() * sizeof(Vec3) + a.rotations.size() * sizeof(Quat) + a.motions.size() * sizeof(AnimMotion) +
               a.events.size() * sizeof(AnimEvent);
    };
    size_t held = 0;
    std::vector<std::map<std::string, KeptAnimation>::iterator> order;
    for (auto it = animations_.begin(); it != animations_.end(); ++it)
        if (it->second.anim) {
            held += bytes_of(*it->second.anim);
            order.push_back(it);
        }
    std::vector<const CharAnimation *> gone;
    if (held <= budget)
        return gone;
    std::sort(order.begin(), order.end(), [](const auto &a, const auto &b) { return a->second.used < b->second.used; });
    const auto now = std::chrono::steady_clock::now();
    for (auto it : order) {
        if (held <= budget)
            break;
        const CharAnimation *a = it->second.anim.get();
        if (playing.count(a) || std::chrono::duration<double>(now - it->second.used).count() < recent_seconds)
            continue;
        held -= bytes_of(*a);
        gone.push_back(a);
        for (auto m = pose_cache_->motion_bones.begin(); m != pose_cache_->motion_bones.end();)
            m = m->first.first == a ? pose_cache_->motion_bones.erase(m) : std::next(m);
        animations_.erase(it);
    }
    return gone;
}

bool CharacterLibrary::animation_loaded(const std::string &name)
{
    std::lock_guard<std::recursive_mutex> hold(lock_);
    return animations_.count(lower(name)) != 0;
}

std::vector<FileRef> CharacterLibrary::animation_files(const std::string &name)
{
    std::vector<FileRef> out;
    const std::string key = lower(name);
    const std::string *bundle = content_.animation_file(key);
    const std::string base = bundle ? lower(*bundle) : key;
    bool have_file = false;
    {
        std::lock_guard<std::recursive_mutex> hold(lock_);
        if (animations_.count(key))
            return out;
        have_file = files_.count(base) != 0;
    }
    if (!have_file) {   // the bundle first; once it's in, the .cfp's name is known
        const FileRef *r = content_.file(base + ".cmx.bcf");
        if (!r)
            r = content_.file(base + ".cmx");
        // Read in already (the background reader's store): taken in now, from memory, and on to its
        // .cfp. It lay in the store unread, and the Sim waited the whole 12 ticks for every animation
        // not played before, then read on the spot (the genie's zap after Linda's outcome box, the
        // user, 2026-11-07). TS_ANIM_BUNDLE_WAIT=1: as before.
        static const bool bundle_wait = std::getenv("TS_ANIM_BUNDLE_WAIT") != nullptr;
        if (!r || bundle_wait || !read_ahead_has(*r)) {
            if (r)
                out.push_back(*r);
            return out;
        }
    }
    const CharacterFile *f = character_file(base);   // (in: no read)
    if (!f)
        return out;
    for (const CharAnimation &candidate : f->animations)
        if (iequals_path(candidate.name, key) || (!bundle && &candidate == &f->animations.front())) {
            if (const FileRef *r = content_.file(lower(candidate.xskill) + ".cfp"))
                out.push_back(*r);
            break;
        }
    return out;
}

size_t CharacterLibrary::animation_bytes() const
{
    std::lock_guard<std::recursive_mutex> hold(lock_);
    size_t n = 0;
    for (const auto &[name, k] : animations_)
        if (const CharAnimation *a = k.anim.get())
            n += a->translations.size() * sizeof(Vec3) + a->rotations.size() * sizeof(Quat) +
                 a->motions.size() * sizeof(AnimMotion) + a->events.size() * sizeof(AnimEvent);
    return n;
}

size_t CharacterLibrary::texture_bytes() const
{
    std::lock_guard<std::recursive_mutex> hold(lock_);
    size_t n = 0;
    for (const auto &[name, img] : textures_)
        if (img)
            n += img->rgba.size() * 4;
    return n;
}

size_t CharacterLibrary::mesh_bytes() const
{
    std::lock_guard<std::recursive_mutex> hold(lock_);
    size_t n = 0;
    for (const auto &[name, m] : meshes_)
        if (m)
            n += m->positions.size() * sizeof(Vec3) * 2 + m->blend_positions.size() * sizeof(Vec3) * 2 +
                 m->indices.size() * sizeof(uint16_t) + m->uvs.size() * sizeof(float);
    return n;
}

const Image *CharacterLibrary::texture(const std::string &name)
{
    MemScope scope(MemKind::Textures);   // (placed and counted as such on the Vita: core/memory_kind.h)
    const std::string key = lower(name);
    {
        std::lock_guard<std::recursive_mutex> hold(lock_);
        auto it = textures_.find(key);
        if (it != textures_.end() && (!it->second || it->second->has_pixels())) {
            texture_used_[key] = std::chrono::steady_clock::now();
            return it->second.get();
        }
        // (In, its pixels let go by a trim: read again below, into the same Image.)
    }
    std::unique_ptr<Image> img;
    std::vector<uint8_t> bytes;
    std::string err;
    if (const FileRef *ref = content_.file(key + ".bmp")) {
        auto c = std::make_unique<Image>();
        if (read_ref(*ref, bytes) && decode_bmp(bytes.data(), bytes.size(), *c, err))
            img = std::move(c);
    }
    std::lock_guard<std::recursive_mutex> hold(lock_);
    auto [it, fresh] = textures_.emplace(key, nullptr);
    if (fresh)
        it->second = std::move(img);
    else if (it->second && !it->second->has_pixels() && img)
        *it->second = std::move(*img);   // (refilled in place: its address is what the posed Sims hold)
    texture_used_[key] = std::chrono::steady_clock::now();
    return it->second.get();
}

std::vector<const Image *> CharacterLibrary::let_go_textures(const std::unordered_set<std::string> &wanted, double recent_seconds)
{
    std::lock_guard<std::recursive_mutex> hold(lock_);
    let_go_count_++;   // (the poses' kept lookups: see PoseLookups)
    std::vector<const Image *> gone;
    const auto now = std::chrono::steady_clock::now();
    for (auto &[name, img] : textures_) {
        if (!img || !img->has_pixels() || wanted.count(name))
            continue;
        if (const auto used = texture_used_.find(name);
            used != texture_used_.end() && std::chrono::duration<double>(now - used->second).count() < recent_seconds)
            continue;
        std::vector<uint32_t>().swap(img->rgba);
        std::vector<uint8_t>().swap(img->depth);
        gone.push_back(img.get());
    }
    if (!gone.empty())
        pose_cache_->parts.clear();   // (they name these textures; made again as the Sims are posed)
    return gone;
}

namespace {

// "b004mafit_01,BODY=B004MAFitlgt_rat" -> suit and tag -> texture.
SimLook::Part parse_part(const std::string &s)
{
    SimLook::Part part;
    size_t start = 0;
    bool first = true;
    while (start <= s.size()) {
        size_t comma = s.find(',', start);
        if (comma == std::string::npos)
            comma = s.size();
        const std::string item = s.substr(start, comma - start);
        if (first) {
            part.suit = item;
            first = false;
        } else if (const size_t eq = item.find('='); eq != std::string::npos) {
            part.textures[lower(item.substr(0, eq))] = item.substr(eq + 1);
        }
        start = comma + 1;
    }
    return part;
}

// A body string's entry may hold alternatives, ";" between them ("b603maskn_gunther,BODY=
// b603masknlgt_gunther;b803maskn_gunther,BODY=b803masknlgt_gunther", Unleashed's townies): the first
// whose suit and texture are both in the install, else the first whose texture is, else the first.
// Read as one, the suit came from the first and the texture from the second, a texture that isn't
// there: Gunther and Elden were a head and hands with no body (the user's report, 2026-11-05).
SimLook::Part parse_entry(Content &content, const std::string &s)
{
    if (s.find(';') == std::string::npos)
        return parse_part(s);
    std::vector<SimLook::Part> options;
    for (size_t start = 0; start <= s.size();) {
        size_t semi = s.find(';', start);
        if (semi == std::string::npos)
            semi = s.size();
        if (semi > start)
            options.push_back(parse_part(s.substr(start, semi - start)));
        start = semi + 1;
    }
    if (options.empty())
        return parse_part(s);
    auto has_texture = [&](const SimLook::Part &part) {
        for (const auto &[tag, tex] : part.textures)
            if (!content.file(lower(tex) + ".bmp"))
                return false;
        return true;
    };
    auto has_suit = [&](const SimLook::Part &part) {
        const std::string suit = lower(part.suit);
        return content.file(suit + ".cmx.bcf") != nullptr || content.file(suit + ".cmx") != nullptr;
    };
    for (const SimLook::Part &part : options)
        if (has_suit(part) && has_texture(part))
            return part;
    for (const SimLook::Part &part : options)
        if (has_texture(part))
            return part;
    return options.front();
}

} // namespace

void SimLook::set_hands(int left, int right)
{
    if (parts.size() < 2 || skeleton.empty())
        return;
    // The hands are the last two parts (accessories are added after the look is copied).
    const size_t at = parts.size() - 2;
    if (hands_fixed)
        return;
    const int l = left >= 0 && left < 5 ? left : 0, r = right >= 0 && right < 5 ? right : 0;
    if (hands[l][0].suit.empty() && hands[0][0].suit.empty())
        return;   // (a look with no hands at all: the animals)
    parts[at] = hands[l][0];
    parts[at + 1] = hands[r][1];
}

namespace {

// Makin' Magic's and Superstar's outfits (19-60, as the exe dresses them): the body's suit and
// texture, the head's (none: their own), and the hands' texture ($h the gesture's letter).
struct ExeOutfit {
    int outfit;
    const char *body, *body_tex, *head, *head_tex, *hands;
};
const ExeOutfit kExeOutfits[] = {
    { 19, "superstar$gaFit_movieactor1", "superstar$gaFit$c_movieactor1", nullptr, nullptr, nullptr },
    { 20, "superstar$gaFit_movieactor2", "superstar$gaFit$c_movieactor2", nullptr, nullptr, nullptr },
    { 21, "superstar$gaFit_movieactor3", "superstar$gaFit$c_movieactor3", nullptr, nullptr, nullptr },
    { 22, "Superstar$gAfit_Doctor", "Superstar$gAfit$c_Doctor", nullptr, nullptr, nullptr },
    { 23, "Superstar$gAfit_Relative", "Superstar$gAfit$c_Relative", nullptr, nullptr, nullptr },
    { 24, "Runway$gAfit_Coffee", "Runway$gAfit$c_Coffee", nullptr, nullptr, nullptr },
    { 25, "Runway$gAfit_Floral", "Runway$gAfit$c_Floral", nullptr, nullptr, nullptr },
    { 26, "Runway$gAfit_Architectural", "Runway$gAfit$c_Architectural", nullptr, nullptr, nullptr },
    { 27, "Runway$gAfit_Formal1", "Runway$gAfit$c_Formal1", nullptr, nullptr, nullptr },
    { 28, "Runway$gAfit_Formal2", "Runway$gAfit$c_Formal2", nullptr, nullptr, nullptr },
    { 29, "Runway$gAfit_Formal3", "Runway$gAfit$c_Formal3", nullptr, nullptr, nullptr },
    { 30, "Runway$gAfit_Lingerie1", "Runway$gAfit$c_Lingerie1", nullptr, nullptr, nullptr },
    { 31, "Runway$gAfit_Lingerie2", "Runway$gAfit$c_Lingerie2", nullptr, nullptr, nullptr },
    { 32, "Runway$gAfit_Lingerie3", "Runway$gAfit$c_Lingerie3", nullptr, nullptr, nullptr },
    { 33, "Superstar$gAfit_JumpSuit", "Superstar$gAfit$c_JumpSuit", nullptr, nullptr, nullptr },
    { 34, "Superstar$gAfit_WetSuit", "Superstar$gAfit$c_WetSuit", nullptr, nullptr, nullptr },
    { 35, "Superstar$gAFit_BackupDancerDance", "Superstar$gAFit$c_BackupDancerDance", nullptr, nullptr, nullptr },
    { 36, "Superstar$gAfit_BackupDancerPop", "Superstar$gAfit$c_BackupDancerPop", nullptr, nullptr, nullptr },
    { 37, "Superstar$gAfit_BackupDancerRock", "Superstar$gAfit$c_BackupDancerRock", nullptr, nullptr, nullptr },
    { 38, "MagicMAFat_BeeKeeper", "MagicMAFat_BeeKeeper", nullptr, nullptr, "HUA$h_BeeKeeper" },
    { 39, "Magic$gAFit_BlueGenie", "BMagic$gAFit_BlueGenie", "CMagic$gAFit_BlueGenie", "CMagic$gA_BlueGenie", "H$gA$h_BlueGenie" },
    { 40, "MagicMAFit_Minotaur", "BMagicMAFit_Minotaur", "CMagicMAFit_Minotaur", "CMagicMAFit_Minotaur", "HMA$h_Minotaur" },
    { 41, "Magic$gAFit_Spookshow", "Magic$gAFit$c_Spookshow", nullptr, nullptr, nullptr },
    { 42, "Magic$gAFit_SideShow", "Magic$gAFit$c_SideShow", nullptr, nullptr, nullptr },
    { 43, "MagicFAFit_Vampire", "MagicFAFit_Vampire", "CMagicFAFit_Vampire", "CMagicFAFit_Vampire", "HFA$h_Vampire" },
    { 44, "Magic$gAFit_Werewolf", "Magic$gAFit_Werewolf", "CMagic$gAFit_Werewolf", "CMagic$gAFit_Werewolf", "HMA$h_Werewolf" },
    { 45, "MagicMAFit_Headless", "MagicMAFit_Headless", "CMagicMA_Headless", "CMagicMA_Headless", "HUA$h_Headless" },
    { 46, "MagicMAFat_Troll", "MagicMAFat_Troll", "CMagicMAFat_Troll", "CMagicMAFat_Troll", "HUA$h_Troll" },
    { 47, "MagicMAFat_Hunchback", "MagicMAFat_Hunchback", "CMagicMAFat_Hunchback", "CMagicMAFat_Hunchback", "HUA$h_Hunchback" },
    { 48, "Magic$gAFit_Sorcerer", "Magic$gAFit_Sorcerer", "CMagic$gAFit_Sorcerer", "CMagic$gAFit_Sorcerer", "HMA$h_Sorcerer" },
    { 49, "MagicFAFit_Witch", "MagicFAFit_Witch", "CMagicFAFit_Witch", "CMagicFAFit_Witch", "HUA$h_Hunchback" },   // (sic)
    { 50, "MagicFAFat_Ogress", "BMagicFAFat_Ogress", "CMagicFAFat_Ogress", "CMagicFAFat_Ogress", "HFA$h_Ogress" },
    { 51, "MagicFASkn_Crone", "BMagicFASkn_Crone", "CMagicFASkn_Crone", "CMagicFASkn_Crone", "HFA$h_Crone" },
    { 52, "MagicFASkn_Nymph", "BMagicFASkn_Nymph", "CMagicFASkn_Nymph", "CMagicFASkn_Nymph", "HUA$h_Nymph" },
    { 53, "MagicMCChd_Goblin", "MagicMCChd_Goblin", "CMagicMCChd_Goblin", "CMagicMCChd_Goblin", "HUC$h_Goblin" },
    { 54, "MagicFCChd_WizardGirl", "MagicFCChd_WizardGirl", "CMagicFC_WizardGirl", "CMagicFC_WizardGirl", "HFC$h_WizardGirl" },
    // 55, 56: the mummy (below); 57: the donkey's head on their own body
    { 57, nullptr, nullptr, "CMagicMAFat_Donkey", "CMagicMAFat_Donkey", nullptr },
    { 58, "MagicMASkn_Vampire", "MagicMASkn_Vampire", "CMagicMASkn_Vampire", "CMagicMASkn_Vampire", "HMA$h_Vampire" },
    { 59, "MagicMAFit_PrinceCharming", "MagicMAFitlgt_PrinceCharming", nullptr, nullptr, nullptr },
    { 60, "MagicMCChd_Skeleton", "MagicMCChd_Skeleton", "CMagicMCChd_Skeleton", "CMagicMCChd_Skeleton", "GUA$h_SkeletonChild" },
};

// House Party's costume trunk (outfits 8-16): "ct-<kind>-$gAFit-<nn>" with the
// texture "ct-<kind>-$gAFit$c-<nn>", children "-$gC-"; nn is person data 21 + 1.
const char *const kCostumeKinds[9] = { "toga", "cow", "luau", "rave", "cost", "nice", "swim", "pj", "disco" };

} // namespace

bool read_sim_look(Content &content, const ObjectInfo &person, SimLook &out, int outfit, const JobUniform *uniform,
                   int variant)
{
    // A bodystring changed in play (clothes bought) comes first; a Sim made while playing
    // carries its own; the rest have STR# 200.
    std::vector<std::string> own;
    if (!content.body_strings(person.guid, own))
        own = person.body_strings;
    StringTable t;
    if (own.empty()) {
        const LoadedIff *f = content.load(person.ref);
        const IffChunk *c = f ? f->iff.find("STR#", 200) : nullptr;
        std::string err;
        if (!c || !parse_str(f->body(*c), c->size, t, err))
            return false;
    }
    auto get = [&](size_t i) -> const std::string * {
        if (!own.empty())
            return i < own.size() ? &own[i] : nullptr;
        return t.get(i);
    };
    const std::string *skeleton = get(0), *body = get(1), *head = get(2);
    if (!skeleton || !body || skeleton->empty() || body->empty())
        return false;
    out = SimLook();
    out.skeleton = lower(*skeleton);
    out.child = out.skeleton == "child";
    out.parts.push_back(parse_entry(content, *body));
    if (head && !head->empty())
        out.parts.push_back(parse_entry(content, *head));

    // Body suit names are like b004mafit_01 / b009fcchd_01: gender after the number.
    const std::string suit = lower(out.parts[0].suit);
    if (suit.size() > 4 && (suit[4] == 'm' || suit[4] == 'f'))
        out.gender = suit[4];
    // The skin tone is part of the body texture's name.
    for (const auto &tex : out.parts[0].textures) {
        const std::string name = lower(tex.second);
        for (const char *tone : { "lgt", "med", "drk" })
            if (name.find(tone) != std::string::npos)
                out.tone = tone;
    }
    // Other outfits replace the body: their place in the bodystring (base-game
    // Sims swim and sleep in their underwear). Clothes bought at Hot Date's racks sit in
    // entries 30-34 (formal, swimwear, pyjamas, winter, high fashion) and are worn first
    // (the exe's, whose entries count from 1: its 0x20 is our 31); 17 and 18 are
    // winter and high fashion (the clothing booths). Formal wear without bought clothes (27)
    // brings its own hands, 28 and 29 (the bride's gloves); children always wear 27.
    auto bought = [&](size_t i) {
        const std::string *s = get(i);
        return s && !s->empty() && s->front() != ',';
    };
    static const bool outfits_old = TS_ENV("TS_OUTFITS_OLD") != nullptr;   // debug: FreeSO's 13-15 (bought clothes)
    int index = 0;
    bool formal_hands = false;
    switch (outfit) {
    case 1: index = 15; break;   // naked
    case 2: index = bought(31) ? 31 : 16; break;   // swimwear
    case 5: index = bought(32) ? 32 : 16; break;   // bedtime
    case 4:   // formal
        index = !out.child && bought(30) ? 30 : 27;
        formal_hands = index == 27 && !out.child && bought(28) && bought(29);
        break;
    case 13: if (outfits_old) index = 30; break;
    case 14: if (outfits_old) index = 31; break;
    case 15: if (outfits_old) index = 32; break;
    case 17: index = 33; break;
    case 18: index = 34; break;
    default: break;
    }
    // Bedtime: the pyjamas the original's program puts on everyone ("pajama$g$b" with
    // "pajama$g$c", children "pjs$gchd"): pajamaffit_01 with Pajamafmed_01 for a fit woman of
    // medium skin, the body type (fit, fat, skn) from her own body suit. Else the underwear.
    if (outfit == 5 && index != 32 && out.gender && !out.tone.empty()) {
        const std::string g(1, out.gender);
        const std::string type = suit.size() >= 9 ? suit.substr(6, 3) : std::string("fit");
        const std::string want = out.child ? "pjs" + g + "chd_01,BODY=PJs" + g + out.tone + "_01"
                                           : "pajama" + g + type + "_01,BODY=Pajama" + g + out.tone + "_01";
        const SimLook::Part part = parse_part(want);
        if (content.file(part.suit + ".cmx.bcf") || content.file(part.suit + ".cmx")) {
            out.parts[0] = part;
            index = 0;
        }
    }
    // Work: the career level's uniform (FreeSO GetPersonSuitTS1 JobOutfit; the same naming as the
    // pyjamas above): "military$g$b_01" with "military$g$c_01" is militarymfit_01 and
    // militarymlgt_01 for a fit man of light skin. A level with none: their own clothes.
    if (outfit == 3 && uniform && !uniform->male.empty() && out.gender && !out.tone.empty() && !out.child) {
        const std::string type = suit.size() >= 9 ? suit.substr(6, 3) : std::string("fit");
        auto fill = [&](std::string s) {
            for (size_t at; (at = s.find('$')) != std::string::npos && at + 1 < s.size();) {
                const char k = char(std::tolower(static_cast<unsigned char>(s[at + 1])));
                s.replace(at, 2, k == 'g' ? std::string(1, out.gender) : k == 'b' ? type : k == 'c' ? out.tone : std::string());
            }
            return s;
        };
        const std::string &mesh = out.gender == 'f' && !uniform->female.empty() ? uniform->female : uniform->male;
        const SimLook::Part part = parse_part(fill(mesh) + ",BODY=" + fill(uniform->skin));
        if (content.file(lower(part.suit) + ".cmx.bcf") || content.file(lower(part.suit) + ".cmx")) {
            out.parts[0] = part;
            index = 0;
        } else if (TS_ENV("TS_LOOK_LOG")) {
            std::printf("look %s: no uniform %s\n", person.label.c_str(), part.suit.c_str());
        }
    }
    if (index)
        if (const std::string *alt = get(size_t(index)); alt && !alt->empty() && alt->front() != ',') {
            SimLook::Part part = parse_entry(content, *alt);
            if (!part.suit.empty())
                out.parts[0] = part;
        }

    // The exe's outfits past the bodystring's: names with $g the gender, $c the skin
    // tone, $h the hand's gesture letter (O open, P pointing, C fist). A part whose suit isn't in the
    // install is left as it was; a texture that isn't keeps the mesh's own.
    const std::string body_type = suit.size() >= 9 ? suit.substr(6, 3) : std::string("fit");
    auto expand = [&](std::string s, char hand_letter) {
        for (size_t at; (at = s.find('$')) != std::string::npos && at + 1 < s.size();) {
            const char k = char(std::tolower(static_cast<unsigned char>(s[at + 1])));
            const std::string with = k == 'g' ? std::string(1, out.gender) : k == 'c' ? out.tone : k == 'b' ? body_type
                                     : k == 'h' ? std::string(1, hand_letter) : std::string();
            s.replace(at, 2, with);
        }
        return lower(s);
    };
    auto have_suit = [&](const std::string &name) {
        return content.file(name + ".cmx.bcf") != nullptr || content.file(name + ".cmx") != nullptr;
    };
    auto have_texture = [&](const std::string &name) { return content.file(name + ".bmp") != nullptr; };
    size_t head_at = head && !head->empty() ? 1 : 0;   // where the head is in parts (0: none)
    auto set_body = [&](const char *mesh, const char *tex) {
        if (!mesh)
            return;
        const std::string m = expand(mesh, 'o'), t = tex ? expand(tex, 'o') : std::string();
        if (!have_suit(m))
            return;
        SimLook::Part part;
        part.suit = m;
        if (!t.empty() && have_texture(t))
            part.textures["*"] = t;
        out.parts[0] = part;
    };
    auto set_head = [&](const char *mesh, const char *tex) {
        if (!mesh)
            return;
        SimLook::Part part;
        part.suit = expand(mesh, 'o');
        if (!have_suit(part.suit))
            return;
        if (const std::string t = tex ? expand(tex, 'o') : std::string(); !t.empty() && have_texture(t))
            part.textures["*"] = t;
        if (head_at)
            out.parts[head_at] = part;
        else {
            out.parts.insert(out.parts.begin() + 1, part);
            head_at = 1;
        }
    };
    std::string hand_texture;   // a costume's hands ($h for the gesture), else the bodystring's
    bool no_hands = false;
    if (outfit == 6 || outfit == 7) {
        // Electrocuted (as the exe; FreeSO SkeletonPlus/Minus): the skeleton's body and skull, white
        // or the negative's, the hands' texture with them.
        const bool negative = outfit == 7;
        set_body(out.child ? "skeletonchd_01" : "skeleton_01", negative ? "skeleneg_01" : "skeleton_01");
        set_head(out.child ? "c_kidskull" : "c_skeleton", negative ? "c_skeleneg" : "c_skeleton");
        hand_texture = negative ? "_guao_sneg" : "_guao_skel";
    } else if (outfit >= 8 && outfit <= 16 && !outfits_old) {
        const std::string kind = kCostumeKinds[outfit - 8];
        const int n = std::clamp(variant, 0, 98) + 1;
        const std::string nn = (n < 10 ? "0" : "") + std::to_string(n);
        const std::string who = out.child ? std::string(1, out.gender) + "c" : std::string(1, out.gender) + "afit";
        const std::string mesh = "ct-" + kind + "-" + who + "-" + nn, tex = "ct-" + kind + "-" + who + out.tone + "-" + nn;
        set_body(mesh.c_str(), tex.c_str());
    } else if (outfit == 55 || outfit == 56) {
        // The mummy (Makin' Magic's spook show): its state in person data 21, 0 whole, 1 headless,
        // 2 a torso, headless, 3 the legs alone, with no hands; the hands kept open.
        set_body("MagicMAFit_MummyFull", "MagicMAFit_Mummy");
        set_head("CMagicMA_Mummy", "CMagicMA_Mummy");
        hand_texture = "HUA$h_Mummy";
        if (variant == 2)
            set_body("MagicMAFit_MummyTorso", "MagicMAFit_Mummy");
        if (variant == 3)
            set_body("MagicMAFit_MummyLegs", "MagicMAFit_Mummy");
        if (variant >= 1 && variant <= 3)
            set_head("CMagicMA_Headless", "CMagicMA_Headless");
        no_hands = variant == 3;
    } else {
        for (const ExeOutfit &o : kExeOutfits)
            if (o.outfit == outfit) {
                set_body(o.body, o.body_tex);
                set_head(o.head, o.head_tex);
                if (o.hands)
                    hand_texture = o.hands;
                break;
            }
    }

    if (TS_ENV("TS_LOOK_LOG")) {   // debug: the body strings and the outfit chosen
        std::printf("look %s outfit %d (index %d):\n", person.label.c_str(), outfit, index);
        for (size_t i = 0; i < 30; i++)
            if (const std::string *s = get(i); s && !s->empty())
                std::printf("  [%lu] %s\n", (unsigned long)(i), s->c_str());
        std::printf("  body part: %s", out.parts[0].suit.c_str());
        for (const auto &tex : out.parts[0].textures)
            std::printf(" %s=%s", tex.first.c_str(), tex.second.c_str());
        std::printf("\n");
    }
    // The hands, for each gesture (as the exe: entries 17-26 by person data 22/23, a pair to a
    // gesture, 3 none): the bodystring's, else (none written) the relaxed hands in the skin's tone,
    // adults' by gender, children's unisex. A costume's own texture goes on the same hands. Only on
    // a Sim's skeleton: the animals (Unleashed's skunk, the pets) have none (the 2026-11-01 report:
    // "the skunk has Sim hands"). TS_HANDS_OLD=1: the open pair always (as before 2026-11-06).
    if (out.skeleton == "adult" || out.skeleton == "child") {
        static const bool hands_old = TS_ENV("TS_HANDS_OLD") != nullptr;
        const std::string prefix = out.child ? "hu" : std::string("h") + out.gender;
        static const char kLetter[5] = { 'o', 'p', 'c', 'o', 'o' };
        for (int g = 0; g < 5; g++)
            for (int side = 0; side < 2; side++) {
                SimLook::Part &hand = out.hands[g][side];
                if (g == 3 || no_hands)
                    continue;   // none
                const std::string *entry = hands_old ? nullptr : get(size_t(17 + 2 * g + side));
                if (entry && !entry->empty() && entry->front() != ',') {
                    // (A hand is one mesh, and the pointing and fist ones aren't named "-HAND": the
                    // entry's texture goes on the whole suit.)
                    hand = parse_part(*entry);
                    if (!hand.textures.empty()) {
                        const std::string t = hand.textures.begin()->second;
                        hand.textures.clear();
                        hand.textures["*"] = t;
                    }
                }
                if (hand.suit.empty()) {
                    if (g == 4)
                        continue;   // (no fifth pair written: none, as the exe's empty entry)
                    hand.suit = prefix + (side ? "r" : "l") + kLetter[g];
                    hand.textures["*"] = std::string("hua") + kLetter[g] + out.tone;   // children use the adult skins too
                }
                if (!hand_texture.empty()) {
                    const std::string t = expand(hand_texture, kLetter[g]);
                    if (have_texture(t)) {
                        hand.textures.clear();
                        hand.textures["*"] = t;
                    }
                }
            }
        if (formal_hands && !hands_old) {   // formal wear's gloves, whatever the gesture
            auto whole = [](SimLook::Part p) {
                if (!p.textures.empty()) {
                    const std::string t = p.textures.begin()->second;
                    p.textures.clear();
                    p.textures["*"] = t;
                }
                return p;
            };
            const SimLook::Part left = whole(parse_part(*get(28))), right = whole(parse_part(*get(29)));
            for (int g = 0; g < 5; g++) {
                out.hands[g][0] = left;
                out.hands[g][1] = right;
            }
            out.hands_fixed = true;
        }
        out.parts.push_back(out.hands[0][0]);
        out.parts.push_back(out.hands[0][1]);
    }
    return true;
}

std::vector<std::string> sim_body_strings(Content &content, const ObjectInfo &person)
{
    std::vector<std::string> out;
    if (content.body_strings(person.guid, out))
        return out;
    if (!person.body_strings.empty())
        return person.body_strings;
    const LoadedIff *f = content.load(person.ref);
    const IffChunk *c = f ? f->iff.find("STR#", 200) : nullptr;
    StringTable t;
    std::string err;
    if (!c || !parse_str(f->body(*c), c->size, t, err))
        return out;
    for (size_t i = 0; i < 64; i++) {
        const std::string *s = t.get(i);
        if (!s)
            break;
        out.push_back(*s);
    }
    return out;
}

} // namespace ts
