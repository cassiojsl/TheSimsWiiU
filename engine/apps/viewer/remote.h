#pragma once
// Remote testing on the Vita (env.txt TS_REMOTE=1): the game listens on port 1339 for a line
// at a time from the PC (tools/vita.py), and answers with one:
//   ping            -> pong <frames drawn>
//   state           -> what the game is doing (remote::set_state's report)
//   shot [name]     -> the next frame saved to ux0:data/TheSimsVita/test/<name>.png, its path
//   dim <percent>   -> the screen's backlight at that share of its most (0 = lowest)
//   undim           -> the backlight back as the Vita's settings have it
//   crash           -> a crash on purpose (rehearsing the recovery: tools/vita.py recover)
// TS_DIM=<percent> dims from the start. With VitaCompanion (ports 1337/1338: files, launching,
// pressing the buttons) this lets the game be tested on the console without anyone at it.
#include <functional>
#include <string>

namespace remote {

#if defined(__vita__)
void start();                                        // if TS_REMOTE is set
void set_state(std::function<std::string()> report);
// Commands of the game's own (look, speed, ...): a line remote.cpp doesn't know is handed to this
// on the main thread at the next frame, and its answer sent back.
void set_handler(std::function<std::string(const std::string &line)> on_main);
void frame(int w, int h);                            // each frame, drawn and not yet shown
// The same in its two halves, for a frame drawn on another thread than the game's: the PC's commands for the
// game (the game's thread), and the screenshot asked for (the drawing's thread, the frame drawn and not yet shown).
void commands();
void shot(int w, int h);
void stop();                                         // the backlight put back
#else
inline void start() {}
inline void set_state(std::function<std::string()>) {}
inline void set_handler(std::function<std::string(const std::string &)>) {}
inline void frame(int, int) {}
inline void stop() {}
#endif

} // namespace remote
