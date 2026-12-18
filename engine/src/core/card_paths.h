// Where the console builds keep things: the game's files, the app's own (saves, options, logs,
// caches) and the files that came with the app. String literals, so they can be joined to others
// ("..." TS_CARD_APP "/log.txt").
#pragma once

#if defined(__WIIU__)
// The SD card, under wut's devoptab. The app's files beside the .wuhb, as Aroma lays them out.
#define TS_CARD_GAME "fs:/vol/external01/wiiu/data/TheSims"
#define TS_CARD_APP "fs:/vol/external01/wiiu/data/TheSimsWiiU"
#define TS_CARD_BUNDLE "fs:/vol/external01/wiiu/data/TheSimsWiiU/ui"
#else
// The Vita's memory card (ux0:) and the VPK (app0:).
#define TS_CARD_GAME "ux0:data/TheSims"
#define TS_CARD_APP "ux0:data/TheSimsVita"
#define TS_CARD_BUNDLE "app0:ui"
#endif
