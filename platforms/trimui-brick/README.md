# Trimui Brick (NextUI) port

Port of **Neo Geo Launcher** ([vornoff/neogeo-launcher](https://github.com/vornoff/neogeo-launcher) 0.20.1) for the
**Trimui Brick** handheld running **NextUI**, packaged as a NextUI emulator pak, `NEOGEOR.pak`
("Neo Geo Recomp"). Each game is statically recompiled on the PC into an ARM64 `game.so`, and the launcher runs
it natively, drawn by the Brick's GPU.

**No game data is included.** You build the launcher from this source and make each game's `game.so` from your own
ROM set.

## Target

| | |
| --- | --- |
| Device | Trimui Brick (Allwinner A133P, 4x Cortex-A53, PowerVR GE8300 GPU) |
| Firmware | NextUI (platform `tg5040`) |
| System | Tina Linux, aarch64, glibc 2.33 |
| Display | Linux framebuffer `/dev/fb0`, 1024x768, 32 bpp; no X11, Wayland or KMS |

## How it works

- The launcher uses the SDL2 API. It is linked with **sdl2-compat** (`libSDL2-2.0.so.0` in the pak), which turns
  SDL2 calls into SDL3 calls and loads `libSDL3.so.0` at run time.
- SDL3 is 3.4.16 with the same small change to its `offscreen` video driver as in the
  [CPS-2 Recomp Brick port](https://github.com/SuperRPG/cps2recomp/tree/main/platforms/trimui-brick): with
  `SDL_OFFSCREEN_FBDEV=/dev/fb0` it draws with OpenGL ES on the screen through EGL (PowerVR NULL window system).
  `sdl3-offscreen-fbdev.txt` is that change.
- The Brick has no desktop OpenGL, so the launcher is built with `-DNGL_GLES3=ON` (new CMake option, off by
  default): an **OpenGL ES 3.0** context, `GL_RGBA` textures, and no librashader presets.
- Performance changes for the Brick, all only in the `NGL_GLES3` build (desktop builds are unchanged):
  - the YM2610 runs at its lowest ymfm fidelity and at its native rate, without the 241-tap decimation filter
    (that filter alone took about half of the CPU on heavy games);
  - the Z80/YM board timing advances several ticks at once when nothing happens in between (same result);
  - faster sprite rendering, and a fast path when no VRAM write needs the mid-line history;
  - the picture is converted straight to RGBA, so it is uploaded without a colour swap;
  - the menu (ImGui) is only drawn on frames where the menu, a status line or a message is visible.
- `launch.sh` sets the CPU to performance mode (2.0 GHz) while a game runs and back to `auto` when it ends.
- **In-game menu** (save states, settings, quit): the **Menu** button, or **Select+Start**.

## Files

| File | What |
| --- | --- |
| `sdl3-offscreen-fbdev.txt` | the SDL 3.4.16 offscreen driver change (a unified diff) |
| `brick.cmake` | CMake toolchain file: zig cc/c++ targeting `aarch64-linux-gnu.2.33`, `-mcpu=cortex_a53` |
| `toolchain/` | wrappers `cc`, `c++`, `ar`, `ranlib` that call `zig` (or `$ZIG`) |
| `gles-inc/` | Khronos OpenGL ES 3 headers (MIT), for the cross build |
| `gles-stub/` | link-time stand-in for the Brick's `libGLESv2.so.2` (not installed on the Brick) |
| `setup_libs.sh` | builds the patched shared SDL3 and shared sdl2-compat with zig |
| `build_brick.sh` | builds `neogeo-launcher` for the Brick and puts it, with the SDL libraries and the font, into `NEOGEOR.pak/` |
| `recomp_game.sh` | precompiles one game from your ROM set into `NEOGEOR.pak/recomp/<game-id>/game.so` and writes its menu entry |
| `NEOGEOR.pak/` | the NextUI pak: `launch.sh`, `pak.json`, and empty folders |
| `Roms/Neo Geo Recomp (NEOGEOR)/` | the menu entry files (`.ngl`), written by `recomp_game.sh` |

## Building

### Prerequisites (Linux x86_64 host)

- CMake (3.16 or newer), Ninja, a C/C++ compiler, `patch`, `git`, Python 3, `pkg-config`;
- [Zig](https://ziglang.org/) (0.17 tested), which brings its own cross C/C++ compiler and glibc 2.33 headers;
- the source of SDL 3.4.16;
- your own Neo Geo cartridge sets (MAME/FBNeo ZIP). BIOS files are optional, as on the desktop.

### 1. Libraries

```sh
git clone https://github.com/SuperRPG/neogeo-launcher && cd neogeo-launcher
# ZIG=/path/to/zig if zig is not on PATH
platforms/trimui-brick/setup_libs.sh /path/to/SDL3-3.4.16
```

This installs the patched `libSDL3.so` and `libSDL2-2.0.so.0` (sdl2-compat) into `platforms/trimui-brick/prefix`.

### 2. The launcher

```sh
platforms/trimui-brick/build_brick.sh
```

The result is `NEOGEOR.pak/bin/neogeo-launcher` (with `bin/fonts/PressStart2P-Regular.ttf`),
`NEOGEOR.pak/lib/libSDL2-2.0.so.0` and `NEOGEOR.pak/lib/libSDL3.so.0`. The script also prints the libraries
needed and the newest glibc version used (2.33 or older).

### 3. The games, from your ROM sets

Build the host tools with this project's normal CMake build, then precompile each game:

```sh
cmake -S . -B build-host -DCMAKE_BUILD_TYPE=Release && cmake --build build-host
platforms/trimui-brick/recomp_game.sh build-host /path/to/mslug.zip "Metal Slug"
```

For each game this puts the ROM set in `NEOGEOR.pak/roms/`, the ARM64 `game.so` in
`NEOGEOR.pak/recomp/<game-id>/`, and writes `Roms/Neo Geo Recomp (NEOGEOR)/<Menu name>.ngl`.
The game id is the launcher's own id for the set (`neogeo-launcher <set> --print-id`).
Big games take a while and need a few GB of memory. The generated C and `game.so` are game code: they stay on
your computer, and Git ignores them.

A `.ngl` file is a text file with one line: the ROM zip's file name and the game id, for example
`mslug.zip 312feacd`.

## Installing on NextUI

1. Copy `platforms/trimui-brick/NEOGEOR.pak/` to `Emus/tg5040/NEOGEOR.pak/` on the SD card.
2. Copy `platforms/trimui-brick/Roms/Neo Geo Recomp (NEOGEOR)/` to `Roms/`.
3. Optionally put flyer images in `Roms/Neo Geo Recomp (NEOGEOR)/.media/` with the same name as the `.ngl` file
   (`Metal Slug.png`).
4. Restart NextUI (or rescan). The games appear under **Neo Geo Recomp (NEOGEOR)**.

Pak layout on the SD card:

```
Emus/tg5040/NEOGEOR.pak/
  launch.sh, pak.json
  bin/        neogeo-launcher, fonts/PressStart2P-Regular.ttf
  lib/        libSDL2-2.0.so.0 (sdl2-compat), libSDL3.so.0 (patched SDL3)
  roms/       your ROM sets (zip), and optionally neogeo.zip (BIOS data)
  recomp/<game-id>/game.so    the precompiled game
Roms/Neo Geo Recomp (NEOGEOR)/
  <Game name>.ngl             "<rom.zip> <game-id>"
Saves/NEOGEOR/                settings, save states, memory cards
```

On the first start, `launch.sh` writes default settings: MVS arcade mode with free play, sharp pixels
(`smooth=0`), 4:3, no rewind. Its log is `Logs/NEOGEOR.txt`.

## Controls

The Brick's pad plays as a Neo Geo pad (d-pad, A B X Y = A B C D). **Menu**, or **Select+Start**, opens the
in-game menu; choose *Quit* there to go back to the NextUI menu.

Tested on a Trimui Brick (NextUI) with 29 games, including KOF 2002, Garou, SVC Chaos and Metal Slug 3/4/5:
full speed.
