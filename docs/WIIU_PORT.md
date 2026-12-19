# Wii U port: status and plan

The Wii U is a big-endian PowerPC (Espresso, 3 cores at 1.24 GHz, about 1 GB for a game). Its
GPU, GX2, has no OpenGL. The toolchain is devkitPPC with wut, which also has SDL2.

## Stage 1: the engine on a big-endian CPU (done)

- `src/core/endian.h`: little-endian loads and stores that work on any host.
- Every place that read or wrote a little-endian number with a plain `memcpy` now uses them:
  - the game's files: fonts (`TSFN`), FCNS, the family files' chunks, neighbourhoods;
  - the saves (`vm/save.cpp`), the Ad hoc share format (`world/share.cpp`), the content index
    (`files/content.cpp`) and the made-Sims cache (`world/hood_import.cpp`).
  On the PC and the Vita the bytes are unchanged, so old saves and indexes still load and stay
  compatible between the three machines.
- 32-bit PowerPC has no 64-bit atomics: `ts_engine` links libatomic there.
- `tools/endian_test.cpp` writes and reads the file formats with no game data needed. It prints
  the same hash on x86-64 and on 32-bit big-endian PowerPC (built with `powerpc-linux-gnu-g++`
  and run in `qemu-ppc`).
- `CMakeLists.txt`: `-DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/WiiU.cmake` builds `ts_engine`
  alone, with `TS_WIIU` defined.

Still to check:
- the engine built with devkitPPC/wut itself (the checks so far used a Linux PowerPC compiler);
- `run_vm` with real game data on big-endian, against the PC's results, saves included.

Left little-endian-only for now:
- the Vita-only Ad hoc packets (`apps/viewer/adhoc_*.cpp`), which are replaced on the Wii U;
- the catalogue text cache in `apps/viewer/main.cpp`: each machine makes its own.

## Stage 2: drawing (GX2)

`src/gfx/sprite_renderer.cpp` and `gl.cpp` use about 50 OpenGL ES 2 calls and a few GLSL
shaders. Either write a GX2 back end for that set, with the shaders compiled by CafeGLSL or
built in advance, or put the renderer behind an interface of its own. `vgl*` calls are Vita-only.

## Stage 3: the viewer on the Wii U

- `apps/viewer/main.cpp`: about 80 `__vita__` blocks. The `sce*` calls (clock, free memory,
  battery, brightness, directories) become wut or POSIX calls, or stubs.
- Paths: `ux0:data/...` becomes `fs:/vol/external01/wiiu/...` (SD card).
- Input: SDL2's controller layer covers the GamePad and Pro Controller. The GamePad's screen
  takes one resistive touch, so pinch and twist need buttons.
- Screens: lay out the 960 x 544 interface for the TV (720p/1080p) and the GamePad (854 x 480).
- NEON code already has a plain C++ path (`__ARM_NEON` checks).

## Stage 4: extras

LAN sharing in place of Ad hoc, and the GamePad as a second screen (the catalogues).

## Progress after stage 1

- The viewer builds on Linux with SDL2 + OpenGL (the same SDL2 code path as the Wii U).
- `src/core/card_paths.h`: the console paths (`TS_CARD_GAME`, `TS_CARD_APP`, `TS_CARD_BUNDLE`) in
  one place, with the Wii U's on the SD card (`fs:/vol/external01/wiiu/data/...`). Messages shown
  to the player that name `ux0:` are still the Vita's wording.
- Drawing: the Wii U's SDL2 has no OpenGL, only SDL_Renderer over GX2. The lot's depth
  compositing writes `gl_FragDepth` and discards pixels, which SDL_Renderer can't do, so the
  renderer needs a GX2 back end of its own (or `render/canvas.cpp`'s software drawing as a slow
  stand-in).
- The devkitPPC r51, wut 1.9.2, wut-tools and wiiu-sdl2 packages are on the
  wii.leseratte10.de mirror of devkitPro (pkg.devkitpro.org refuses this environment).
- `src/core/console.h`: `TS_CONSOLE` is 1 on the Vita, the Wii U and in a PC build with
  `-DTS_CONSOLE_SIM`. 52 of the viewer's `__vita__` blocks that call no Vita API (the
  interface for a controller and touch screen, the card's folders, options) now test it, so the
  Wii U gets the console's ways. The blocks left on `__vita__` call the Vita's own APIs (power,
  clocks, heap, threads, Ad hoc, vitaGL): each needs a Wii U version or a stub. The PC build and
  the console simulation (`-DTS_CONSOLE_SIM`) both compile; neither was run with game data here.

## On the SD card

```
SD:/wiiu/apps/thesims.wuhb       the port
SD:/wiiu/apps/thesims/           the game's folders (GameData, ExpansionPack..., UserData...)
SD:/wiiu/data/TheSimsWiiU/       made by the game: saves, options, log.txt, env.txt
```

## Status (tested in Cemu 2.6)

- `thesims.wuhb` boots in Cemu and draws through GX2: the first screen ("Choose your
  language") is right, colours included (`docs/wiiu_cemu_language.png`).
- CafeGLSL is linked in as a static library, so nothing but the game's own files has to be
  put on the SD card. Build it once with `cafecompiler/compile_for_cafe.sh` from
  github.com/Exzap/CafeGLSL and put `libcafeglsl.a` and its headers (`CafeGLSLCompiler.h`,
  `cafe_gx2.h`, `gfd.h` in `include/cafeglsl/`) in `portlibs/wiiu`.
- Colours: the engine's pixels and vertex colours are uint32_t 0xAABBGGRR words, so on the
  big-endian Espresso gx2gl reverses them on upload and in glReadPixels, and reads vertex
  colours with a W, Z, Y, X component map.
- Input (Cemu, GamePad mapped to the keyboard): the D-pad changes the language and A picks
  it; with no game files, the next screen names the SD card's folder and says A, and A quits.
- Quitting goes back the system's way: the GPU is shut down, the Wii U Menu asked for
  (SYSLaunchMenu) and ProcUI run until the title may end, from any way the program ends
  (atexit). Cemu keeps the last frame there; a console goes to the menu.
- Button pictures (ui/buttons.cpp): the GamePad's lettered A, B, X, Y for the Vita's Cross,
  Circle, Square and Triangle, + and - for Start and Select (`docs/wiiu_cemu_buttons.png`).
  SDL is told to read the buttons by their letters (SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS),
  so the picture and the button always agree.
- Words naming buttons: the two lines that named the Vita's ("(Square: the keyboard)",
  "Press Cross to quit") have Wii U lines of their own, in every language.
- The controls guide's first page draws the GamePad (assets/ui_remaster/wiiu_layout.bmp,
  from a drawing the owner gave) with each button's job lined out to it (WiiUParts in
  controls_guide.cpp; `docs/wiiu_guide_buttons.png`). Its second page, the touch screen, keeps
  tap and drag (the GamePad's screen takes one finger) and gives zoom and rotate to the D-pad
  and L/R, the Vita's button line cut off its picture (`docs/wiiu_guide_touch.png`).
  `TS_GUIDE_PREVIEW=1` or `2` in env.txt shows a page on the no-files screen, to see it
  without the game (L/R turn the page, A quits).
- With the game's files (Complete Collection) in Cemu: the game loads in about 6 s, the
  neighbourhood shows with its houses and the families' rollovers (`docs/wiiu_cemu_hood.png`),
  and the Goths' lot plays: the Sims are drawn and move, the game's own scripts run (the car
  pool and school bus messages), the clock runs and the pie menu opens
  (`docs/wiiu_cemu_lot.png`). Fixed on the way: drawing on the main thread (GX2's command
  buffer is the main core's; the render thread hung the first swap) and the houses' THMB
  numbers read as little-endian. Cemu here draws on a software GPU (llvmpipe), so its
  12-40 fps say nothing of a console's.
- The home menu's icon and splash screens (TV and GamePad) are made from the player's own
  game, like the Vita's LiveArea art: `python tools/make_wiiu_art.py <game dir> <out dir>`, then
  `cmake -DTS_WIIU_ART=<out dir>`. They are EA's art, so they are never committed.
- Not yet tested: input past these screens, and the game with real data (the
  game files are needed: see the README).
