// The last session's log kept when a new one starts: the console's log.txt is written afresh at every start, so
// what the session before left in it (a crash's cause is in it) is moved into logs/ first, under the next number.
#pragma once

#include <string>
#include <vector>

namespace ts {

// Moves `log`, if it has anything in it, to `dir`/log_NNN.txt, NNN one more than the highest number there, and
// then drops the lowest-numbered logs of `dir` until `cap` are left: the newest log is always the one kept.
//
// Until 2026-12-02 the cap worked the other way round: a log was moved in only while the next number was no
// more than the cap, and with the folder full the last session's log was simply written over, without a word.
// On a card with fifty logs the newest was the one lost (a measurement went that way, and every session at a
// console took to copying log.txt off before each start). `old_rule`: that, as before (TS_LOG_CAP_OLD=1).
//
// Nothing goes without a line: what is returned is to be printed at the head of the new log, and says what the
// last log was kept as, which logs were dropped for it, and anything that could not be done.
//
// Someone may be copying the logs off the card while the game starts. Two things keep a log from going from
// under them: a file named "pulling" in `dir` (made by whoever copies, removed when done) and none is dropped
// at that start (up to twice the cap: past that the file is taken as left behind, and said); and a log that
// cannot be removed (in use) is left, said, and tried again at the next start.
std::vector<std::string> keep_last_log(const std::string &log, const std::string &dir, int cap, bool old_rule);

} // namespace ts
