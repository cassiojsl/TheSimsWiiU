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
