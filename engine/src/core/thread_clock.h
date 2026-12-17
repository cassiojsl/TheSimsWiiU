// Each of the game's threads' own run time (the Vita's SceKernelThreadInfo run clocks): what a thread used of a core,
// not the wall-clock time that holds whatever pre-empted it. A thread registers itself as it starts; the report
// gives each one's run time since the last report. Nothing on other platforms.
#pragma once

#include <string>

namespace ts {

// The calling thread, under `name` (kept: give a literal).
void thread_clock_register(const char *name);
// Each registered thread's run time since the last call, in ms a frame over `frames`, and the period's wall-clock
// length: one line ("" where there's nothing to give).
std::string thread_clock_report(int frames);
// An experiment (TS_PIN=<scheme>, 2026-11-18): the registered threads, and those that register later, kept to
// cores. 0: none (the system places them, as shipped). 1: main on the first core, the game's thread on the
// second, the rest (the pose pool, sounds, reader, saver) on the third. 2: main and game as 1, the rest free.
void thread_clock_pin(int scheme);

} // namespace ts
