# The Sims for Wii U (unofficial port)

A port of [The Sims for PS Vita](https://github.com/marcocatena/TheSimsVita-release) by
[marcocatena](https://github.com/marcocatena) to the **Nintendo Wii U**. It plays **The Sims**
(2000) with all seven expansion packs from **your own copy of the game's files**. It isn't an
emulator: it is the Vita port's native C++ engine, which reads the original game's data and runs
the game's own scripts (SimAntics) for the Sims and their objects, built for the Wii U with a GX2
renderer, the GamePad's controls and the console's own system calls.

The download contains no game data: you copy the folders from your own install of
**The Sims Legacy Collection** or **The Sims Complete Collection** to the SD card.

## Screenshots (Cemu)

| | |
|---|---|
| ![The neighbourhood](docs/wiiu_cemu_hood.png) | ![The Goths' lot](docs/wiiu_cemu_lot.png) |
| ![Controls guide: buttons](docs/wiiu_guide_buttons.png) | ![Controls guide: touch screen](docs/wiiu_guide_touch.png) |

## What you need

- A Wii U with the [Aroma](https://aroma.foryour.cafe/) homebrew environment.
- An SD card with about 3.5 GB free.
- Your own copy of The Sims: the Legacy Collection (EA app or Steam) or the Complete Collection,
  installed on a PC.

## Installing

1. Put `thesims.wuhb` in `SD:/wiiu/apps/`.
2. From your PC's install of the game, copy every folder (`GameData`, `SoundData`, `Music`,
   `Deluxe`, `Downloads`, `ExpansionPack` to `ExpansionPack7`, `ExpansionShared`, the
   `Template...` folders, `UIGraphics`, `UserData` to `UserData8`) to `SD:/wiiu/data/TheSims/`.
   The files beside them (`Sims.exe`, the `.dll`s, the uninstaller) aren't needed.
3. Check that `SD:/wiiu/data/TheSims/GameData/UIText.iff` exists.

```
SD:/wiiu/apps/thesims.wuhb       the port
SD:/wiiu/data/TheSims/           the game's folders
SD:/wiiu/data/TheSimsWiiU/       made by the game: saves, options, log.txt
```

Start it from the Wii U Menu. The first start asks for the language, then indexes the game's files,
which takes a while on the SD card.

## Controls

The GamePad or a Pro Controller (a Wii Remote too: below). Options > Controls > Controls guide shows them on a drawing of the
GamePad.

| | |
|---|---|
| Left stick | Move the cursor |
| Right stick | Move the view |
| A | Interact (hold on the portrait: follow the Sim) |
| B | Speed |
| X | Cancel (twice: walls) |
| Y | Select mode |
| L / R | Rotate |
| D-pad | Up / down: floor; left / right: zoom |
| + | Options |
| - | Next Sim |

The GamePad's screen takes one finger: tap to interact, drag to move. Zoom and rotate are on the
buttons.

### Wii Remote and Nunchuk

A Wii Remote works too, alone or with a Nunchuk: point it at the TV (the sensor bar on) and it moves
the game's own pointer, as a mouse does in the PC game. Held upright, pointing:

| | |
|---|---|
| Point | Move the pointer |
| A | Click: interact, select, buy |
| B (trigger) | Held and moved: drag the view; pressed: back |
| D-pad | Up / down: floor; left / right: zoom (in a list: step through it, A then picks the lit line) |
| + | Options |
| - | Next Sim |
| 1 / 2 | Rotate |
| Nunchuk stick | Move the view |
| Nunchuk C | Cancel |
| Nunchuk Z | Select mode |

The GamePad and the Wii Remote can be used together: whichever was used last drives the cursor.

## Building

Needs:

- [devkitPro](https://devkitpro.org/) with devkitPPC, wut, wut-tools and the Wii U's SDL2
  (`wiiu-sdl2`).
- [CafeGLSL](https://github.com/Exzap/CafeGLSL), the GLSL compiler for GX2, as a static library:
  build it with its `cafecompiler/compile_for_cafe.sh`, then put `libcafeglsl.a` in
  `$DEVKITPRO/portlibs/wiiu/lib` and its headers (`CafeGLSLCompiler.h`, `cafe_gx2.h`, `gfd.h`) in
  `$DEVKITPRO/portlibs/wiiu/include/cafeglsl/`.
- CMake 3.20 or later and Ninja.

Then:

```
cmake -S engine -B build/wiiu -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/WiiU.cmake
ninja -C build/wiiu                 build/wiiu/thesims.wuhb (and thesims.rpx)
```

The home menu's icon and splash screens are made from your own game, as they are EA's art (never
committed): `python tools/make_wiiu_art.py <game folder> build/wiiu-art` (or
`--picture <file>` for a picture of your own), then add `-DTS_WIIU_ART=build/wiiu-art` to the
cmake line. Without it the WUHB has the default icon.

The same source still builds for Windows and the PS Vita: see the
[Vita port's source README](https://github.com/marcocatena/TheSimsVita-release/tree/source#building-on-windows-pc).

## How the port works

What the Wii U needed, on top of the Vita's engine (details in [docs/WIIU_PORT.md](docs/WIIU_PORT.md)):

| Path | What |
|---|---|
| `engine/src/gfx/gx2gl.cpp` | The OpenGL ES 2 subset the renderer uses, on GX2; the shaders compiled at start by CafeGLSL |
| `engine/src/core/endian.h` | Little-endian reads and writes: the game's files and the saves on the big-endian PowerPC |
| `engine/src/core/tls.h`, `atomic64_wiiu.cpp` | Thread-local storage and 64-bit atomics, which an RPX lacks |
| `engine/src/core/card_paths.h`, `console.h` | The SD card's folders; the console's ways shared with the Vita |
| `engine/apps/viewer/wiiu_platform.cpp` | Start-up, the log, ProcUI (HOME menu, quitting to the Wii U Menu), the TV and GamePad screens |
| `engine/src/ui/buttons.cpp`, `apps/viewer/controls_guide.cpp` | The GamePad's buttons in the prompts and the controls guide |
| `assets/ui_remaster/wiiu_layout.bmp` | The GamePad's drawing for the controls guide |

The rest of the engine is the Vita port's:

| Path | What |
|---|---|
| `engine/src/files` | The game's file formats: FAR archives, IFF chunks, objects, characters, lots |
| `engine/src/vm` | The SimAntics virtual machine: primitives, queues, routing, buy and build mode, saves |
| `engine/src/world` | Lots, rooms, roofs, neighbourhoods, families, Create-A-Sim |
| `engine/src/render`, `engine/src/gfx` | Drawing the lot: sprites, walls, floors, the Sims |
| `engine/src/audio` | The HIT sound engine, sound and music |
| `engine/src/ui` | Text, fonts, languages, interface art |
| `engine/apps/viewer` | The game itself: the interface, input, the main loop |
| `engine/tools` | Command-line tools: `run_vm` (the simulation with no drawing), file dumps, tests |

## Updating from the Vita port

The engine's fixes come from the Vita port's `source` branch, which this branch grew from:

```
git remote add upstream https://github.com/marcocatena/TheSimsVita-release
git fetch upstream source
git merge upstream/source
```

## Reporting a problem

Open an issue on this repository with what you did and `SD:/wiiu/data/TheSimsWiiU/log.txt`, which
says where the game stopped. Problems that also happen on the Vita belong to the
[Vita port's issues](https://github.com/marcocatena/TheSimsVita-release/issues).

## Licence

Mozilla Public License 2.0: see [LICENSE](LICENSE). The files ported from
[FreeSims](https://github.com/francot514/FreeSims) and [FreeSO](https://github.com/riperiperi/FreeSO)
carry their own MPL 2.0 header. Every other file is under the same licence, through the LICENSE
file. Third-party code and the libraries the builds link: [NOTICES.md](NOTICES.md). The Wii U build
also links [wut](https://github.com/devkitPro/wut), [SDL2 for the Wii U](https://github.com/devkitPro/SDL)
and [CafeGLSL](https://github.com/Exzap/CafeGLSL), each under its own licence.

The engine is [marcocatena](https://github.com/marcocatena)'s
[The Sims for PS Vita](https://github.com/marcocatena/TheSimsVita-release); this repository adds the
Wii U port.

The Sims, its data and art belong to Electronic Arts. This project is not affiliated with or
endorsed by Electronic Arts, Maxis or Nintendo. No game files are included or distributed: you need
your own legal copy of the game.
