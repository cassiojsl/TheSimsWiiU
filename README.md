# The Sims for Wii U (unofficial port)

This branch is a work-in-progress port of the game to the **Nintendo Wii U**. It is based on
[The Sims for PS Vita](https://github.com/marcocatena/TheSimsVita-release) by
[marcocatena](https://github.com/marcocatena), whose engine source this branch builds on: the
same engine, with a GX2 renderer, the GamePad's controls and the Wii U's paths and system
calls added. It builds an RPX and a WUHB with devkitPro and wut, starts and draws in Cemu,
but has not yet been played with the game's files. As on the Vita, you need your own copy of
the game. Build steps and status: [docs/WIIU_PORT.md](docs/WIIU_PORT.md).

The original README follows.

---

# The Sims for PS Vita: source code

The source of [The Sims for PS Vita](https://github.com/marcocatena/TheSimsVita-release), an
unofficial port of The Sims (2000) with its expansion packs. It is a native C++ engine, written
for the PS Vita, that reads and plays the game's original data files. The same program also
builds for Windows, where it is used for development.

The game's objects, Sims and interactions are scripts (SimAntics) inside the game's own data
files. The engine runs those scripts, and draws, plays sound and handles input. This repository
holds the engine only. It has none of the game's data, art, sound or code.

**To play, you need your own copy of the game:** The Sims Legacy Collection or The Sims Complete
Collection. Players don't need this branch: get the VPK from the
[releases](https://github.com/marcocatena/TheSimsVita-release/releases) and follow the
[README](https://github.com/marcocatena/TheSimsVita-release#installing).

## Layout

| Path | What |
|---|---|
| `engine/src/files` | The game's file formats: FAR archives, IFF chunks, objects, characters, lots |
| `engine/src/vm` | The SimAntics virtual machine: primitives, queues, routing, buy and build mode, saves |
| `engine/src/world` | Lots, rooms, roofs, neighbourhoods, families, Create-A-Sim |
| `engine/src/render`, `engine/src/gfx` | Drawing the lot: sprites, walls, floors, the Sims; OpenGL / vitaGL |
| `engine/src/audio` | The HIT sound engine, sound and music |
| `engine/src/ui` | Text, fonts, languages, interface art |
| `engine/apps/viewer` | The game itself (one program for the PC and the Vita): the interface, input, the main loop |
| `engine/tools` | Command-line tools: `run_vm` (the simulation with no drawing), file dumps, tests |
| `engine/lang` | The engine's own words and their translations (`tools/make_lang.py` makes `engine/src/ui/lang_data.h`) |
| `assets/ui_remaster` | The remastered mode buttons, the export button and the controls guide's pictures (in the VPK as `app0:ui`), and what they were made from |
| `tools` | Python helpers: IFF and HIT dumps, font and language generators, crash dump readers |

## Building on Windows (PC)

Needs:

- Visual Studio 2022 with "Desktop development with C++" (the build scripts call its
  `vcvarsall.bat` from the default install folder).
- CMake 3.20 or later and Ninja. The scripts put `tools\.venv\Scripts` on the path, so
  `python -m venv tools\.venv` then `tools\.venv\Scripts\pip install cmake ninja` is enough.
- In `third_party\` (git-ignored):
  - `SDL2-2.30.10\`: the SDL2 2.30.10 Visual C++ development package
    (`SDL2-devel-2.30.10-VC.zip` from the libsdl-org/SDL releases). Without it, only the
    command-line tools are built.
  - `minimp3\minimp3.h` from [lieff/minimp3](https://github.com/lieff/minimp3).
  - `stb\stb_image.h` from [nothings/stb](https://github.com/nothings/stb).

Then:

```
engine\build.cmd                    everything, into build\engine-pc
engine\build_target.cmd viewer      one target only
```

Running it:

```
build\engine-pc\viewer.exe "<game folder>"
build\engine-pc\viewer.exe "<game folder>" --house "<game folder>\UserData\Houses\House05.iff"
build\engine-pc\run_vm.exe "<game folder>" House05 30000      the simulation alone, no drawing
```

`<game folder>` is your install of the game (the folder with `GameData` in it). The game saves in
`saves\` beside the program, never in the install.

## Building for the PS Vita

Needs:

- The [VitaSDK](https://vitasdk.org/) in `third_party\vitasdk` (the Windows build from the
  vitasdk/autobuilds releases), then `vdpm install sdl2_vitagl vitaGL`, which brings vitaGL's own
  dependencies (vitaShaRK, math-neon).
- CMake and Ninja, as for the PC.

Then:

```
engine\build_vita.cmd               build\engine-vita\TheSimsVita.vpk
```

On the console you need the same things a player does: the shader compiler
(`ur0:data/libshacccg.suprx`, extracted with ShaRKF00D) and the game's files in `ux0:data/TheSims`.
The [player README](https://github.com/marcocatena/TheSimsVita-release#what-you-need) has the steps.

Two pieces of the released VPK aren't here, and the build works without them: the start-up
picture and the home screen art (made from the game's artwork, so not shareable). Without them
the VPK uses the game's own start-up picture and the default icon. `tools/make_livearea.py` makes
the home screen art from your own install (into `build\livearea`); a start-up picture of your own
goes in `private\splash\splash_people.bmp` (960 x 544, git-ignored).

## Reporting bugs

Please use the [issues](https://github.com/marcocatena/TheSimsVita-release/issues/new/choose) of
the release repository, with the version (Options shows it) and what you did.

## Licence

Mozilla Public License 2.0: see [LICENSE](LICENSE). The files ported from
[FreeSims](https://github.com/francot514/FreeSims) and [FreeSO](https://github.com/riperiperi/FreeSO)
carry their own MPL 2.0 header. Every other file is under the same licence, through the
LICENSE file. Third-party code and the libraries the builds link: [NOTICES.md](NOTICES.md).

The Sims, its data and art belong to Electronic Arts. This project is not affiliated with or
endorsed by Electronic Arts or Maxis.
