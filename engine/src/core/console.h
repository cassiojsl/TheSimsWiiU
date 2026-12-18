// TS_CONSOLE: 1 on the consoles (the Vita, the Wii U), 0 on the PC. It picks the console's way of
// doing things that need no console API: the card's folders, the interface laid out for a
// controller and a touch screen, the options file. Code that calls a console's own API keeps
// testing __vita__ or __WIIU__.
//
// TS_CONSOLE_SIM (a PC build option) sets it on the PC too, to try the console's ways there.
#pragma once

#if defined(__vita__) || defined(__WIIU__) || defined(TS_CONSOLE_SIM)
#define TS_CONSOLE 1
#else
#define TS_CONSOLE 0
#endif
