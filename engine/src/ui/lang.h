// The language the game is shown in (Options > Game > Language), and the engine's own words in it.
//
// The game's strings come from its files in the chosen language (files/chunks.h: text_language(),
// set at start-up). The engine's own words (the menus and messages the original doesn't have, or
// has as code) go through tr(): the game's own translation where UIText.iff has the same English
// string, else ours (lang_data.h, made by tools/make_lang.py from engine/lang/menu_text.tsv), else
// the English as written.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ts {

// The languages offered (the original's codes, Res_Languages.h): English (US) and (UK), French,
// German, Italian, Spanish, Dutch, Danish, Swedish, Norwegian, Finnish, Portuguese, Polish,
// Japanese, Chinese (simplified and traditional), Korean and Thai (not Hebrew or Russian: the
// install has no font for them).
const std::vector<uint8_t> &offered_languages();
// A language's name in its own words (Windows-1252, as the game's text).
const char *language_name(uint8_t code);
// The language kept in the options file (its "language N" line), 0 when there is none (the first
// start: the Vita asks).
uint8_t language_in_options(const std::string &options_file);

// The language shown (files/chunks.h set_text_language) and the game's own translations taken
// from its UIText.iff (every string table's English with the language's string of that index).
void start_language(uint8_t code, const std::string &game_dir);

// The engine's words in the shown language: a translation lives as long as the program; with none
// the pointer given comes back.
const char *tr(const char *english);
inline std::string tr(const std::string &english) { return tr(english.c_str()); }
// Our own translation (lang_data.h) into a language other than the one shown (the restart notice
// in the language just picked); English where there is none.
const char *tr_in(uint8_t code, const char *english);
// Every translation of ours, each language's (the checks: TS_LANG_CHECK).
void each_own_text(const std::function<void(uint8_t code, const char *english, const char *text)> &f);
// What the console's keyboard sent (UTF-8) in the shown language's code page (ui/text.h), a
// character it has no letter for as '?'.
std::string from_utf8(const char *utf8);
// The simoleon sign in the shown language's letters: the Western fonts' 0xA7 (§, Polish's too); the
// Asian ones draw it at '$' (their 0xA7 is another letter: in GBK and Big5 a lead byte that took the
// money's first digit with it).
const char *money_sign();
// The dot between the status line's parts in the shown language's letters (0xB7 in Windows-1252 and
// 1250; a lead byte in GBK and Big5): the language's own middle dot, else a dash.
const char *middle_dot();
// A format string translated, then filled (printf's).
std::string trf(const char *english_format, ...);

} // namespace ts
