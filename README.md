# Neo Geo Launcher

Play Neo Geo cartridge and CD games on Linux and Windows. The launcher translates each game's 68000 main
program to C and compiles it for your CPU. Every instruction of the Z80 sound program is found ahead of time
and linked to precompiled native code. The hardware around them is still emulated: the video and sound chips,
the CD drive and the timing. The BIOS is replaced by the launcher's own code.

You bring your own cartridge sets and disc images. No game data or BIOS files are included, and everything
the launcher builds stays on your computer.

![Library](docs/screenshots/library.png)

[Download](../../releases/latest) · [Manual](docs/MANUAL.md) · [Changelog](CHANGELOG.md)

## Support

If you want to support the project, you can buy me a döner:

<p align="center">
  <a href="https://www.buymeacoffee.com/vornoff"><img src="https://img.buymeacoffee.com/button-api/?text=Buy%20me%20a%20d%C3%B6ner&amp;emoji=%F0%9F%A5%99&amp;slug=vornoff&amp;button_colour=941F29&amp;font_colour=FFF3D6&amp;font_family=Cookie&amp;outline_colour=000000&amp;coffee_colour=ffffff" alt="Buy me a döner" /></a>
</p>

## Features

| System | Formats | Notes |
|---|---|---|
| **AES / MVS** | MAME/FBNeo sets (ZIP or 7z) and `.neo` files | [Home or arcade mode](#home-and-arcade-mode) |
| **Neo Geo CD** | CHD, CUE (BIN, ISO, MP3, WAV) and ISO images, also packed in a ZIP | CD audio and memory card |

- A library you can use with a gamepad, with filters and play time per game.
- Key and button mapping for all games or for individual games, a chosen gamepad per player.
- 10 save slots per game, optionally loading the latest one when a game starts.
- Run-ahead for lower input lag and rewind.
- CRT shaders, a 304- or 320-pixel picture width before shaders and an integer scale limit for fullscreen.
- Borderless or exclusive fullscreen. On VRR displays games can run at their original refresh rate
  (59.60 Hz at home, 59.19 Hz in the arcade), otherwise at 60 Hz with vsync.
- Region, soft DIPs and CPU speed per game.
- Online play with rollback for two players, up to four on the four-player board, by address or by
  code (experimental).
- Updates from inside the launcher, optionally checked automatically at startup.
- Game titles from a DAT file in the ROM folder.

### What's new in 0.20

- No game instruction runs from RAM any more: jump stubs that a few games build there now lead straight to
  compiled code. Save states of these games (the World Heroes series) made with earlier versions cannot be
  loaded.
- Interrupts are taken at the same instruction as on the 68000, and the raster timer follows the hardware more
  closely. The interrupt delay added in 0.19 is gone. Every game is translated again once, see
  [Why games are translated again](#why-games-are-translated-again).
- Cleaner sound: the sound chip is resampled with a proper filter, so high tones keep their level and no longer
  turn into noise. The mix follows the MiSTer core, so the overall volume is about 6 dB lower than before.
- A new CD music track no longer starts with a short remainder of the previous one.
- With *Frame rate* set to 60 Hz, games no longer run too fast when vsync does not wait for the display.
- Online play (experimental): host or join a game under *Play Online* in the game options, by address or, for
  two players over the internet without port forwarding, by exchanging codes. See the
  [manual](docs/MANUAL.md#playing-online). It has not been tested widely yet; please
  [open an issue](https://github.com/vornoff/neogeo-launcher/issues) if something goes wrong.
- Run-ahead (1 or 2 frames) makes games react earlier to your input; rewind goes back in time while you hold R
  or the right stick button. Both are off by default. See the
  [manual](docs/MANUAL.md#run-ahead-and-rewind).
- Each player can be given a particular gamepad, and the gamepad buttons for the in-game menu can be chosen.
- Screenshots (F12 or the in-game menu) are saved as PNG in a `screenshots` folder.
- A portable AppImage keeps its translations and saves in its `.home` folder even when `XDG_CACHE_HOME` or
  `XDG_DATA_HOME` is set.

All earlier changes are in the [changelog](CHANGELOG.md).

![In-game menu](docs/screenshots/ingame-menu.png)
![Display settings](docs/screenshots/display-menu.png)

### How a game becomes native

Before you play a game for the first time, the launcher translates its 68000 main program to C, finds every
instruction of its Z80 sound program and compiles both for your CPU. This takes a few minutes per game. Press *Play* and the
game starts as soon as its translation is ready, or prepare everything in advance with *Translate all
games* in the main menu. A failed translation shows its reason under *Game Options → Info → Error*.

Everything is found and translated from your game files before you play. If a game reaches code the
translation missed, it stops, returns to the library and logs the address. Please report such cases.

#### What is compiled and what is emulated

An emulator reads each game instruction while you play and works out what it does. The launcher does this once,
before you play: both programs of the game, the 68000 main program and the Z80 sound program, become native code
for your CPU. No game instruction is interpreted while the game runs, and none is read from RAM: code that a
game copies or decodes into RAM, and the small jump stubs a few games build there, are found in the game files
and lead to code compiled in advance.

The hardware those programs talk to is still emulated: the video chip, the YM2610 sound chip, timers and
interrupts, the CD drive and the memory card. The BIOS is replaced by the launcher's own code. These models
follow the original timing closely, because many games depend on it. The original slowdown in busy scenes is
kept as well; to play without it, raise *CPU speed* in the game's settings.

Most of the computing time goes into these hardware models, not into the compiled game code. The translation
therefore does not make the launcher much faster than a good emulator. What it changes is how the game's own
code runs: as compiled code instead of being interpreted.

Not every jump can be resolved before playing: many games jump through addresses they compute or keep in RAM.
For these the launcher looks up the target among the routines compiled in advance while the game runs, and the
Z80 sound program steps from one compiled instruction to the next the same way. A lookup only selects compiled
code. An address without compiled code stops the game, as described above.

#### Why games are translated again

A translation records for every instruction how the 68000 handles interrupts, and since 0.20 how the jump
stubs in RAM lead to compiled code. Both changed in 0.20, so every game needs a new translation once. Up to
0.18 the launcher also contained CPU interpreters for code the translation had missed; since 0.19 they are
gone.

The launcher does not start these translations on its own. Games with an old translation show *Outdated*
in the library. Press *Play* to translate and start a game, choose *Translate all games*, or turn on
*Settings → Auto-retranslate old games* to rebuild them in the background.

### Home and arcade mode

Cartridges start in home mode (AES). For the arcade attract loop and credits (MVS), choose
*Settings → Cartridge system*, or set *Game Settings → System* for a single game.

Free play is on by default. To play with credits, turn it off under *Settings → Free play (arcade)* and
insert coins with *Select* on a gamepad or the *Coin* key (5 and 6 by default). High scores and other
arcade backup data are saved per game.

Games with a four-player arcade version show up twice in the library, once for each version.

### Your own shader presets

crt-guest-advanced, crt-royale, crt-aperture and other presets are included. Your own RetroArch slang presets
can be added with *Settings → My presets folder*, see the [manual](docs/MANUAL.md#your-own-shader-presets).

## Installation

Download the latest version from the [releases](../../releases). On first start, add your ROM folders under
*Start → Settings → Add folder*.

### Windows

Windows 10 or 11, 64-bit, with an OpenGL 3.3 graphics driver.

1. Unpack `NeoGeoLauncher-<version>-windows-x64.zip` to a folder with a short path, for example
   `C:\Games\NeoGeoLauncher`.
2. Start `neogeo-launcher.exe`. If SmartScreen warns about an unknown publisher, choose *More info → Run
   anyway*.

Everything needed for translating games is included. Settings, saves and translations are kept in the
`user\` folder next to the EXE.

### Linux

64-bit x86 Linux with glibc 2.34 or newer and OpenGL 3.3.

1. Make the AppImage executable: `chmod +x NeoGeoLauncher-<version>-x86_64.AppImage`
2. Start it.

Translating games needs Python 3 and a C compiler from your distribution. `ccache` is optional and makes
translating a game again faster.

| Distribution | Translation tools | Only if the AppImage doesn't start |
|---|---|---|
| Debian / Ubuntu | `sudo apt install python3 gcc libc6-dev` | `sudo apt install libfuse2` (Ubuntu 24.04: `libfuse2t64`) |
| Fedora | `sudo dnf install python3 gcc` | `sudo dnf install fuse-libs` |
| Arch | `sudo pacman -S --needed python gcc` | `sudo pacman -S --needed fuse2` |

### SteamOS and Steam Deck

SteamOS ships without the C library headers, so translating fails with `stdint.h: No such file or
directory` until you install them. The C library is already installed, so it has to be reinstalled to bring
its headers back. In Desktop Mode, open Konsole and run:

```sh
sudo steamos-readonly disable
sudo pacman -S gcc glibc linux-api-headers
sudo steamos-readonly enable
```

A SteamOS update can remove these packages again. If games stop translating after an update, run the
commands once more. To start games from Gaming Mode, see [Steam and other frontends](docs/MANUAL.md#steam-and-other-frontends)
in the manual.

### BIOS files

BIOS files are optional. The launcher reads data from them, such as the cartridge BIOS logo, but never runs
BIOS code. CD games look for them next to the disc image. The [manual](docs/MANUAL.md#bios-file-optional)
lists the file names and where the launcher looks.

### Updates

Use *Main menu → Updates*. To update by hand, replace the AppImage or unpack the new Windows ZIP over the
old one. Your settings and saves stay in place. The [manual](docs/MANUAL.md#files-and-folders) lists where
the launcher stores its files.

## Known issues

- **Long paths on Windows:** translating can fail if the launcher's folder path is longer than about
  185 characters. Use a short folder such as `C:\Games\NeoGeoLauncher`.
- **Virus scanners on Windows:** a scanner may block or delete a compiled game. Check its history, then
  choose *Translate again*.
- Some arcade sticks and other controllers need an SDL gamepad mapping.
- **Online play is experimental** and has not been tested widely. Connections by code do not work behind
  some routers (for example many mobile networks); port forwarding on one side helps there.
- Some games pick attract mode scenes based on timing, so their demos can play out differently than on
  the original hardware.
- **macOS:** there is no package, but the launcher can be built from source (contributed, Intel Macs).
- **Not supported:** Windows on ARM, 32-bit systems and Android.

### Reporting a problem

Please open an issue and include:

- your system (Windows or Linux) and the launcher version from the library's title line
- the game, its status and the *Error* line from its options
- `launcher.log` from the cache folder: `user\cache\neogeo-launcher` on Windows,
  `~/.cache/neogeo-launcher` on Linux
- if a translation failed, `recomp\<id>\recomp.log` from the same folder
- for online play: how you connected (address or code), the number of players and the message the launcher
  or the game window showed
- on Windows, the full path of the launcher folder (you can replace your user name)

## License

The launcher's own code is released under the MIT License (`LICENSE`). Neo Geo is a trademark of SNK. This
project is not affiliated with or endorsed by SNK.

Third-party components keep their own licences:

- [neogeorecomp](https://github.com/sp00nznet/neogeorecomp) (68000 to C translator, adapted): MIT
- [Musashi](https://github.com/kstenerud/Musashi) (68000 instruction timings): MIT
- [chips](https://github.com/floooh/chips) (Z80 instruction model): zlib
- [ymfm](https://github.com/aaronsgiles/ymfm) (YM2610): BSD-3-Clause
- [libchdr](https://github.com/rtissera/libchdr) (CHD reader): BSD-3-Clause
- [dr_mp3](https://github.com/mackron/dr_libs) (MP3 audio tracks): public domain or MIT No Attribution
- [miniz](https://github.com/richgel999/miniz) (ZIP reader, shipped with libchdr): MIT
- [LZMA SDK](https://www.7-zip.org/sdk.html) (7z reader, `third_party/lzma`): public domain
- [GekkoNet](https://github.com/HeatXD/GekkoNet) (rollback for online play): BSD-2-Clause, with
  [zpp_bits](https://github.com/eyalz800/zpp_bits): MIT
- [libjuice](https://github.com/paullouisageneau/libjuice) (connections by code for online play): MPL-2.0
- [Dear ImGui](https://github.com/ocornut/imgui): MIT
- [librashader](https://github.com/SnowflakePowered/librashader) (loaded at run time): MPL-2.0
- [SDL](https://github.com/libsdl-org/SDL) (window, input, sound): zlib
- [Press Start 2P](https://github.com/google/fonts/tree/main/ofl/pressstart2p) (menu font): SIL OFL 1.1
- MAME (cartridge protection algorithms, load layouts, game metadata): BSD-3-Clause
- Shader presets and passes from [libretro/slang-shaders](https://github.com/libretro/slang-shaders) and
  others, each under its authors' licence, listed in `third_party/shaders/LICENSES.md`
- Hardware references, not included: interrupt sampling points measured with
  [fx68k](https://github.com/ijor/fx68k) in simulation, sound mix and timer behaviour checked against
  [jt10](https://github.com/jotego/jt12) and the [NeoGeo MiSTer core](https://github.com/MiSTer-devel/NeoGeo_MiSTer)
- Windows package only: [Python](https://www.python.org) embeddable package (PSF License) and
  [TinyCC](https://repo.or.cz/tinycc.git) (LGPL-2.1). All licence texts are in the package's `licenses\`
  folder.

<br>

<p align="center">
  <a href="https://www.buymeacoffee.com/vornoff"><img src="https://img.buymeacoffee.com/button-api/?text=Buy%20me%20a%20d%C3%B6ner&amp;emoji=%F0%9F%A5%99&amp;slug=vornoff&amp;button_colour=941F29&amp;font_colour=FFF3D6&amp;font_family=Cookie&amp;outline_colour=000000&amp;coffee_colour=ffffff" alt="Buy me a döner" /></a>
</p>

## Trimui Brick (NextUI)

[platforms/trimui-brick](platforms/trimui-brick/README.md) builds the launcher for the Trimui Brick handheld running
NextUI, as a NextUI pak (`NEOGEOR.pak`, "Neo Geo Recomp") drawn by the Brick's GPU. Each game is precompiled on
the PC from your own ROM set.
