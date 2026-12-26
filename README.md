# Torchlight, recompiled for ARM Linux and Apple silicon

Tools and a compatibility layer that turn **your own copy** of Torchlight (2009, the Steam Mac version) into a
native program for 64-bit ARM Linux, x86-64 Linux or an Apple silicon Mac. There is no emulator: the original 32-bit
Intel program is translated into C ("static recompilation") on your computer and compiled there. A hand-written
layer, the "bridge", stands in for the old Mac system libraries, sound engine and C++ runtime the game expects.

> **This is an unofficial fan project.** It is not affiliated with, endorsed by or supported by Runic Games,
> the game's current rights holders, Valve or Apple. Torchlight and its characters, art, music and trademarks belong to their owners.
>
> **There is no game in this repository**, and no code translated from it: you need to own Torchlight on Steam.
> Please don't ask for, or post, the generated code, `image.bin`, a built program or game files.

## Does it work?

| System | State |
|---|---|
| Linux on ARM (tested: M1 MacBook, Ubuntu 26.04 on Aurora Silicon) | Played: about 60 frames per second in dungeons, levels load in about 3 seconds. Saving, sound, mouse and keyboard work |
| Linux on x86-64 | Runs; used for testing with software graphics |
| macOS on Apple silicon | An earlier version was played on an M1. The latest changes haven't been tried there |

Not working: Steam Cloud and achievements (the game runs offline), and controllers. Anti-aliasing
only works with full screen turned on in Settings (see [Notes on behaviour](#notes-on-behaviour)).

## What you need

- **Torchlight on Steam**, and about 8 GB of free disk space while building (about 600 MB once installed).
- 8 GB of memory, and between one and two hours in which the computer works by itself.
- A graphics driver with OpenGL 2.1 in "compatibility" mode. `glxinfo -B` should say "compatibility profile
  version: 2.1" or higher.

## Set it up on Linux

The commands are for Ubuntu and Debian; other distributions have the same packages under similar names.

**1. Install the tools**

```
sudo apt install git curl unzip python3 clang llvm zlib1g-dev libsdl2-2.0-0 mesa-utils openjdk-25-jdk-headless
git clone https://github.com/ghastly-n/torchlight-recompiled && cd torchlight-recompiled
```

**2. Get Ghidra 12.2**, which reads the original program. Its native parts aren't needed, so this download works on ARM too:

```
curl -fLO https://github.com/NationalSecurityAgency/ghidra/releases/download/Ghidra_12.2_build/ghidra_12.2_PUBLIC_20261016.zip
unzip -q ghidra_12.2_PUBLIC_*.zip
```

**3. Get the Mac version of the game.** Steam on Linux only offers other versions, so use
[DepotDownloader](https://github.com/SteamRE/DepotDownloader), which downloads games your account owns. On ARM:

```
mkdir dd && cd dd
curl -fLO https://github.com/SteamRE/DepotDownloader/releases/download/DepotDownloader_3.4.0/DepotDownloader-linux-arm64.zip
unzip -q DepotDownloader-linux-arm64.zip && chmod +x DepotDownloader && cd ..
dd/DepotDownloader -app 41500 -os macos -qr -dir game
```

It shows a QR code for the Steam mobile app; `-username NAME` in place of `-qr` asks for your password instead. On an
Intel or AMD computer, take `DepotDownloader-linux-x64.zip`. Afterwards `game/TorchlightMac.app` should exist.

**4. Translate, build and install**

```
tools/regenerate.sh game/TorchlightMac.app
./build.sh
bash install_linux.sh
```

On an M1 MacBook, translating took about 17 minutes and building about 36. Both can be stopped and started again; they carry on where they were.
Torchlight is then in your applications menu. `bash install_linux.sh --remove` uninstalls it and keeps your saves.
To try it without installing, use `./run.sh`.

## Set it up on a Mac

```
xcode-select --install
brew install --cask temurin
```

Unpack [Ghidra 12.2](https://github.com/NationalSecurityAgency/ghidra/releases) in this folder and get the game with
DepotDownloader's macOS build as above, or from Steam (right-click the game, Manage, Browse local files). Then:

```
tools/regenerate.sh game/TorchlightMac.app
./build.sh
./make_app.sh
```

This makes `Torchlight.app`.

## Where things are kept

| | Linux | Mac |
|---|---|---|
| Saves and settings | `~/.local/share/runic games/torchlight/` | `~/Library/Application Support/runic games/torchlight/` |
| Mods | `mods/<ModName>/` in that folder | the same |
| Logs, installed copy | `~/.local/share/torchlight-recompiled/` | `console.log` next to the saves |
| Logs with `./run.sh` | `torchlight.log`, `torchlight-perf.log` in this folder | the same |

## Notes on behaviour

- **Full game or demo:** with the unchanged full version from Steam, the game runs as the full version. With any
  other files it runs as the demo.
- **Resolution:** changing resolution in a window applies immediately. Switching full screen on or off,
  or changing resolution in full screen, makes the game restart itself, as the original does. The list
  includes your screen's native Retina sizes (for example 2560×1600 or 2880×1800) for the sharpest
  picture. At those sizes the menus scale up, so they stay readable.
- **Vsync:** on a Mac it follows the game's setting. On Linux that setting has no effect: the game paces its own frames to
  the display's rate (see `TL_PACE` below).
- **Anti-aliasing:** the FSAA setting itself has no effect. With full screen turned on in Settings, the game always
  asks for 2x anti-aliasing. In a window it asks for none, and going full screen with Alt-Enter doesn't change that.
- **Keyboard:** accented Latin letters work in names and chat (é, ü, ñ, ß; Option-key accents too).
  Scripts outside Latin-1 cannot be typed, because the game only accepts single-byte characters.
- **Linux:** Alt-Enter switches full screen, Ctrl-Q quits.
- **Mac shortcuts:**

  | Shortcut | Action |
  |---|---|
  | Cmd-Q | Quit |
  | Cmd-H | Hide |
  | Option-Cmd-H | Hide others |
  | Cmd-M | Minimise |
  | Ctrl-Cmd-F | Full screen |

- **Background behaviour:** when the window is hidden or minimised, the game slows to about 20 updates a
  second to save battery. Sound keeps playing.
- **Clipboard:** text the game copies goes to the system clipboard.

## Speed (Linux)

- `torchlight-perf.log` lists every frame that took too long and what the game was doing, with a summary each
  minute. `TL_PERFLOG= ./run.sh` turns it off.
- `./bench.sh` measures the game at the display's pace, as when playing, and flat out, for about a minute each, on
  a copy of your saves. Results are added to `bench-results.txt`. It can also compare: `./bench.sh previous opengl vulkan`.
- The game paces its own frames by the clock, and asks for the fast processor cores at full speed. `TL_PACE=vsync`
  waits for the display in the driver instead; `./bench.sh play vsync` compares them. `TL_NOBOOST=1` leaves the processor's
  speed to the system.
- To find the cause of short hitches: `TL_PROF=1 TL_PROFSLOW=40 ./run.sh` profiles only the frames that take 40 ms or more of
  processor time, and names the files they ask for, in `torchlight-perf.log`.
- `./run.sh vulkan` draws through the Vulkan driver, using Mesa's Zink.
- `TL_THREADS=0` keeps everything on one processor core, `1` (the default) mixes sound on another, and `2` moves
  the graphics driver's work to another as well (the default with Vulkan; with OpenGL it isn't reliable yet).
- To go back to the build before the last one: `TL_PROGRAM=./torchlight.previous ./run.sh`.
- For finding faults: `TL_NOFILTER=1` sends every OpenGL call on instead of only changes, `TL_ORIGSCENE=1` uses
  the game's own timers and visibility tests, `TL_ORIGLOAD=1` its own archive lookups and collision sorting (slow loading), `TL_CHECKFILTER=1 TL_CHECKSCENE=1 TL_CHECKLOAD=1` compares both and reports, `TL_RAWTIME=1` uses the game's original frame timing, `TL_ORIGSKIN=1` its original
  character animation code, and `TL_PROF=500` lists the busiest functions from frame 500 on.

## Troubleshooting

- **"these files differ from the Steam build":** the tools and the bridge are made for one exact build of the game
  (`tools/tl/modules.py` has the checksums). Download it again with the command above.
- **`regenerate.sh` stops with a Ghidra message:** the log it names is in `regen_work/logs/`. Too little free memory is the usual
  reason; close other programs and run it again.
- **The build stops with "FAILED":** the matching `obj/*.log` has the compiler's message. Run `./build.sh` again first:
  running out of memory clears up that way. `JOBS=2 ./build.sh` uses less memory.
- **The game closes or misbehaves:** look in the log for lines starting with `[tl]`.
- **Clicks land in the wrong place, or no input on Wayland:** use X11, which `install_linux.sh` does by itself:
  `SDL_VIDEODRIVER=x11 ./run.sh`.
- **Reporting a problem:** include your system, `glxinfo -B` and the logs. Don't attach generated code or game files.

Diagnostic switches, for chasing problems (set them before `./run.sh`):

| Switch | What it does |
|---|---|
| `TL_GLCHECK=1` | Checks every OpenGL call for errors |
| `TL_STATS=1` | Prints call counts at exit |
| `TL_SHOT=300,900` | Saves screenshots at those frames (to `TL_SHOTDIR`) |
| `TL_TRACE=1` | Logs every system call (very verbose) |
| `TL_HEAPPROF=1` with `TL_HEAPPROF_AT=frame,frame` | Writes memory allocations by caller to `/tmp/heapprof.txt`, for finding leaks |

## How it works

1. `tools/regenerate.sh` has Ghidra take the game's 16 program files apart, finds every function and `switch`
   statement in them, and writes each function as C. The game's 4 GB of memory becomes one large array and the
   processor's registers become variables. [tools/README.md](tools/README.md) has the details.
2. `build.sh` compiles that with the bridge.
3. When the game starts, the bridge lays out its memory the way the Mac's loader did. Calls to system libraries
   go to the bridge, and a few busy engine functions go to faster native versions.

| Path | What it is |
|---|---|
| `tools/` | The translator |
| `src/bridge/` | The bridge |
| `rt.c`, `main.c`, `eh.c` | Start-up, calls, memory, C++ exceptions |
| `linux/plat_sdl.c`, `plat_mac.m` | Window, input and sound output on Linux (SDL2) and the Mac |
| `gl_real.c`, `gl_gen.inc`, `gl_filter.inc` | OpenGL, leaving out calls that change nothing |
| `carbon.c`, `input.c`, `macos.c`, `cf_more.c`, `cursor.c` | The Mac system libraries |
| `libsystem*.c`, `cxx*.c`, `streams.c` | The C and C++ libraries |
| `fmod.c`, `vorbis.c` | The sound engine and an Ogg Vorbis decoder |
| `steam_fmod.c` | Offline stand-in for Steam |
| `fast.c`, `scene.c`, `skin.c`, `load.c`, `gear.c` | Native versions of busy functions; most can check themselves against the originals |
| `perf.c` | The log of slow frames, and a profiler |
| `src/gen_stubs.py` | Turns calls whose target is fixed into direct calls |
| `build.sh`, `run.sh`, `bench.sh`, `install_linux.sh`, `make_app.sh` | Build, run, measure, install |

Not in the repository, because they come from the game: `src/units/`, `src/weak/`, `image.bin`, and `dispatch.c`,
`imports_linked.c`, `eh_tables.c`, `stubs.h` and `entry.h` in `src/bridge/`. `.gitignore` keeps them out.
**Before you push a change, run `tools/check_public.sh`**, which makes sure of it.

## Licence and credits

The code in this repository is under the [MIT licence](LICENSE), except for `fast.c`, `scene.c`, `skin.c` and `load.c` in
`src/bridge/`, which follow OGRE and zziplib code and are under the [LGPL 2.1 or later](LICENSE.LGPL). That covers only this project's own code. It gives no
rights to Torchlight, or to anything the tools make from it, which is for your own use. See [CREDITS.md](CREDITS.md).
