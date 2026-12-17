// The ad hoc experiment (docs/ROADMAP.md, "Ad hoc Share", stage 1): can our own program join two
// Vitas with no router and send a lot's worth of bytes whole? Vita only, never in public builds.
//
// Run from env.txt, at the start, with nobody at the console: while a Vita is in ad hoc mode it
// has left the Wi-Fi the PC reaches it by, so the experiment drives itself, says everything in
// the log, leaves ad hoc again and lets the game start as usual.
//
//   TS_ADHOC=probe   the system's dialog alone, then the peers it sees for ten seconds
//   TS_ADHOC=host    waits for a guest, sends it datagrams (counted), then a file as a parcel (our own
//                    numbering and resending over the datagrams), then the same over PTP
//   TS_ADHOC=guest   finds the host, counts the datagrams, receives and checks the files
//   TS_ADHOC_MODE=5|6|7   the dialog's mode: PSP ad hoc connect (default), create, join
//   TS_ADHOC_GROUP=<name> the group's name (up to 8 characters; default none, as vitaQuake)
//   TS_ADHOC_ID=<9 chars> the ad hoc id (default SIMS00001)
//   TS_ADHOC_KB=<n>       the file's size (default 600)
//   TS_ADHOC_WAIT=<s>     how long the dialog and the search for the other Vita may take (default 60)
//   TS_ADHOC_AFTER=<s>    how long the internet connection's state is watched afterwards (default 30)
//   TS_ADHOC_EXIT=1       the program ends after the experiment (nothing loaded, no save touched)
//   TS_ADHOC_WINDOW=<n>   the parcel's datagrams in the air (default 16)
//
// The system asks "If you connect in ad hoc mode, the internet connection will be terminated. Do
// you want to continue?": Yes can be tapped from the PC (touch 655 445) while the Vita is still on
// Wi-Fi. Afterwards the user has to pick the network again in Settings > Network > Wi-Fi.
#pragma once

namespace adhoc_test {

#if defined(__vita__) && !defined(TS_PUBLIC)
void run();   // (after the GL context is made: the dialog is drawn over our frames)
#else
inline void run() {}
#endif

}   // namespace adhoc_test
