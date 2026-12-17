#include "ui/lang.h"

#include "files/chunks.h"
#include "files/iff.h"
#include "files/install.h"
#include "ui/codepage_data.h"
#include "ui/lang_data.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string_view>
#include <unordered_map>

namespace ts {

namespace {

struct Language {
    uint8_t code;
    const char *name;
};

// In their own words, in their own code pages (drawn with their own fonts: ui_font_for): Windows-1252
// for the Western ones (\xe7 c cedilla, \xf1 n tilde, \xea e circumflex), and "Japanese" in Shift-JIS,
// "Simplified Chinese" in GBK, "Traditional Chinese" in Big5, "Korean" in 949, "Thai" in 874.
constexpr Language kLanguages[] = {
    { 1, "English (US)" }, { 2, "English (UK)" }, { 3, "Fran\xe7" "ais" }, { 4, "Deutsch" },
    { 5, "Italiano" },     { 6, "Espa\xf1ol" },   { 7, "Nederlands" },     { 8, "Dansk" },
    { 9, "Svenska" },      { 10, "Norsk" },       { 11, "Suomi" },         { 14, "Portugu\xeas" },
    { 16, "Polski" },
    { 15, "\x93\xfa\x96\x7b\x8c\xea" },
    { 17, "\xbc\xf2\xcc\xe5\xd6\xd0\xce\xc4" },
    { 18, "\xc1\x63\xc5\xe9\xa4\xa4\xa4\xe5" },
    { 20, "\xc7\xd1\xb1\xb9\xbe\xee" },
    { 19, "\xe4\xb7\xc2" },
};

std::mutex g_lock;
uint8_t g_code = 1;
int g_column = -1;   // the language's column in lang_data (-1: none, English)
// English -> the shown language: the game's own (UIText.iff), then what tr() was asked for.
std::unordered_map<std::string, std::string> g_game;
std::unordered_map<std::string_view, const char *> g_own;

// Every string table of UIText.iff: English's index-th string to the language's index-th. Not STR#
// 166 "Help": each language lists its topics in its own order (alphabetical), nothing lines up
// ("Hunger" there is French "Murs - Piece"). Where tables give an English string different
// translations, the one most of them give (the first of those, a tie).
void learn_game_text(const std::string &game_dir, uint8_t code)
{
    std::vector<uint8_t> bytes;
    IffFile iff;
    std::string err;
    if (!read_file(game_dir + "/GameData/UIText.iff", bytes) || !parse_iff(bytes.data(), bytes.size(), iff, err))
        return;
    struct Votes {
        std::vector<std::pair<std::string, int>> each;   // each translation and how many tables give it, first seen first
    };
    std::unordered_map<std::string, Votes> seen;
    for (const IffChunk &c : iff.chunks) {
        if (std::strcmp(c.type, "STR#") != 0 || c.id == 166)
            continue;
        StringTable t;
        if (!parse_str(bytes.data() + c.offset, c.size, t, err))
            continue;
        std::vector<const std::string *> english, own;
        for (const StringItem &it : t.items) {
            if (it.language == 1)
                english.push_back(&it.value);
            else if (it.language == code)
                own.push_back(&it.value);
        }
        for (size_t i = 0; i < english.size() && i < own.size(); i++) {
            if (english[i]->empty() || own[i]->empty() || *english[i] == *own[i])
                continue;
            auto &each = seen[*english[i]].each;
            auto it = std::find_if(each.begin(), each.end(), [&](const auto &v) { return v.first == *own[i]; });
            if (it == each.end())
                each.emplace_back(*own[i], 1);
            else
                it->second++;
        }
    }
    for (auto &[english, votes] : seen) {
        const auto *best = &votes.each.front();
        for (const auto &v : votes.each)
            if (v.second > best->second)
                best = &v;
        g_game.emplace(english, best->first);
    }
}

} // namespace

const std::vector<uint8_t> &offered_languages()
{
    static const std::vector<uint8_t> codes = [] {
        std::vector<uint8_t> v;
        for (const Language &l : kLanguages)
            v.push_back(l.code);
        return v;
    }();
    return codes;
}

const char *language_name(uint8_t code)
{
    for (const Language &l : kLanguages)
        if (l.code == code)
            return l.name;
    return "English (US)";
}

uint8_t language_in_options(const std::string &options_file)
{
    std::ifstream in(options_file);
    std::string key;
    int value = 0;
    while (in >> key >> value)
        if (key == "language")
            for (const Language &l : kLanguages)
                if (l.code == value)
                    return l.code;
    return 0;
}

void start_language(uint8_t code, const std::string &game_dir)
{
    std::lock_guard<std::mutex> hold(g_lock);
    g_code = code;
    set_text_language(code);
    g_game.clear();
    g_own.clear();
    g_column = -1;
    if (code == 1)
        return;
    for (int i = 0; i < lang_data::kColumns; i++)
        if (lang_data::kCodes[i] == code)
            g_column = i;
    if (g_column >= 0)
        for (const lang_data::Entry &e : lang_data::kEntries)
            if (e.text[g_column] && *e.text[g_column])
                g_own.emplace(e.english, e.text[g_column]);
    learn_game_text(game_dir, code);
}

const char *tr(const char *english)
{
    if (!english || g_code == 1)
        return english;
    std::lock_guard<std::mutex> hold(g_lock);
    if (auto it = g_own.find(english); it != g_own.end())
        return it->second;
    if (auto it = g_game.find(english); it != g_game.end())
        return it->second.c_str();
    return english;   // (none: as given)
}

const char *tr_in(uint8_t code, const char *english)
{
    if (code == g_code)
        return tr(english);
    for (int i = 0; i < lang_data::kColumns; i++)
        if (lang_data::kCodes[i] == code)
            for (const lang_data::Entry &e : lang_data::kEntries)
                if (std::strcmp(e.english, english) == 0 && e.text[i] && *e.text[i])
                    return e.text[i];
    return english;
}

void each_own_text(const std::function<void(uint8_t code, const char *english, const char *text)> &f)
{
    for (const lang_data::Entry &e : lang_data::kEntries)
        for (int i = 0; i < lang_data::kColumns; i++)
            if (e.text[i] && *e.text[i])
                f(lang_data::kCodes[i], e.english, e.text[i]);
}

const char *money_sign()
{
    const uint8_t l = text_language();
    return l >= 15 && l != 16 ? "$" : "\xA7";
}

const char *middle_dot()
{
    switch (text_language()) {
    case 15: return "\x81\x45";   // Shift-JIS
    case 17: return "\xa1\xa4";   // GBK
    case 18: return "\xa1\x50";   // Big5
    case 19:
    case 20: return "-";   // (the Korean font has the hangul rows alone; Thai none)
    default: return "\xb7";
    }
}

std::string from_utf8(const char *utf8)
{
    std::string out;
    const uint8_t lang = text_language();
    const codepage_data::Page *page = nullptr;
    for (const codepage_data::Page &p : codepage_data::kPages)
        if (p.language == lang)
            page = &p;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(utf8); p && *p;) {
        uint32_t cp = '?';
        if (*p < 0x80) {
            cp = *p++;
        } else {
            const int n = (*p & 0xe0) == 0xc0 ? 2 : (*p & 0xf0) == 0xe0 ? 3 : (*p & 0xf8) == 0xf0 ? 4 : 1;
            cp = n == 2 ? *p & 0x1fu : n == 3 ? *p & 0x0fu : *p & 0x07u;
            p++;
            for (int k = 1; k < n && (*p & 0xc0) == 0x80; k++)
                cp = cp << 6 | (*p++ & 0x3fu);
            while ((*p & 0xc0) == 0x80)
                p++;
            if (n == 1)
                cp = '?';
        }
        if (cp < 0x80) {
            out += char(cp);
        } else if (!page) {   // Windows-1252 / Latin-1: the first 256 as they are
            out += cp < 256 ? char(cp) : '?';
        } else {
            const auto *end = page->pairs + page->count;
            const auto *it = std::lower_bound(page->pairs, end, cp, [](const codepage_data::Pair &a, uint32_t u) { return a.unicode < u; });
            if (it == end || it->unicode != cp) {
                out += '?';
            } else if (it->code > 0xff) {
                out += char(it->code >> 8);
                out += char(it->code & 0xff);
            } else {
                out += char(it->code);
            }
        }
    }
    return out;
}

std::string trf(const char *english_format, ...)
{
    const char *format = tr(english_format);
    char buf[1024];
    va_list args;
    va_start(args, english_format);
    std::vsnprintf(buf, sizeof buf, format, args);
    va_end(args);
    return buf;
}

} // namespace ts
