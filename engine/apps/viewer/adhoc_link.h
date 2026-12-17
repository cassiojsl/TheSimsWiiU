// Ad hoc Share's link (docs/ROADMAP.md, stage 3): two Vitas joined with no router, and a package
// (world/share.h) sent whole from one to the other. What the experiment found to work
// (adhoc_test.cpp, 2026-11-11): the PSP-style ad hoc libraries joined through the system's network
// check dialog (the user's rule: asked for only when the share feature is used, and left when it
// is done), then PDP datagrams with our own numbering, acknowledging and sending again. Only
// non-blocking calls (a blocking receive never comes back) and no PTP stream (wrong bytes).
//
// A Vita in ad hoc mode has left its Wi-Fi, and didn't go back by itself after the libraries were
// ended (2026-11-11): the player picked the network again in Settings > Network > Wi-Fi. Nothing
// at the system's level is done about it (the user's rule): the screens say so, and say when the
// Vita does come back by itself (internet_state).
//
// On the PC the link is a stand-in (files beside TS_SHARE_FILE, a second or two each step), for
// trying the screens: adhoc_link.cpp's other half.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace adhoc {

// What the caller's callback says each time it is asked (often: every frame of the dialog, every
// turn of a wait or a transfer; it is the place to keep the game's watchdog fed and draw progress):
// carry on, call it off (the other Vita is told), or stop dead without a word (tests: as a
// connection lost).
enum class Step { Go, Cancel, Drop };
using Progress = std::function<Step(size_t done, size_t total)>;

// Ad hoc switched on: the system asks ("If you connect in ad hoc mode, the internet connection
// will be terminated. Do you want to continue?") and joins. Its dialog is drawn over our frame:
// `draw` draws one (not shown: the link shows it, with the dialog), black when there is none.
// False with `error` when the player says No, it fails or takes longer than `limit_s`.
bool join(double limit_s, const std::function<void()> &draw, const Progress &tick, std::string &error);
// And off again (always, once join was called).
void leave();
// The internet connection's state (netctl's: 0 disconnected, 1 connecting, 2 finalizing, 3
// connected; -1 unknown): whether the Vita went back to its Wi-Fi after `leave`.
int internet_state();
// After `leave`, while the Vita is not back on its Wi-Fi: the network asked for from the game (a
// connection begun to the Vita's own router), which is what sends a Vita back to it. Called every
// couple of seconds until internet_state says connected. False: nothing to try.
bool ask_for_internet();
// The two find each other: the receiver calls, the sender answers. Each learns the other's build.
bool find(bool sender, uint32_t build, double limit_s, const Progress &tick, uint32_t &other_build, std::string &error);
// A package to the Vita found, whole or not at all: true once the other has it and its hash is right.
bool send(const std::vector<uint8_t> &package, const Progress &progress, std::string &error);
// And from it: waits for the sender's offer (`wait_s`), then takes the package.
bool receive(std::vector<uint8_t> &package, double wait_s, const Progress &progress, std::string &error);
// The receiver's answer to what it was offered (the warning's Yes or No), and the sender waiting
// for it. `token` names the offer (both have its bytes: their hash), so an earlier share's answer
// is never taken for this one's. False from `answer`: none came (`error`).
// `extra` goes with a Yes: the packs of added content the receiver wants sent too (a mask).
void tell(bool yes, uint32_t token, uint32_t extra = 0);
bool answer(double limit_s, const Progress &tick, uint32_t token, bool &yes, std::string &error, uint32_t *extra = nullptr);


}   // namespace adhoc
