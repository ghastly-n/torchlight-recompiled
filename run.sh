#!/bin/bash
# Starts the recompiled Torchlight. It reads the game data from your copy of TorchlightMac.app (the
# Steam Mac version, also on Linux). Set TORCHLIGHT_APP to use a copy somewhere else, e.g.
#   TORCHLIGHT_APP=/path/to/TorchlightMac.app ./run.sh
# On Linux, ./run.sh vulkan draws through Vulkan instead of OpenGL.
cd "$(dirname "$0")"
APP="$TORCHLIGHT_APP"
if [ -z "$APP" ]; then
  for c in "$PWD/game/TorchlightMac.app" "$PWD/../mac-full/TorchlightMac.app" "$HOME/Downloads/torchlight/mac/TorchlightMac.app" "$HOME/torchlight/mac/TorchlightMac.app" \
           "$HOME/Library/Application Support/Steam/steamapps/common/Torchlight/TorchlightMac.app" \
           "$HOME/.local/share/Steam/steamapps/common/Torchlight/TorchlightMac.app" \
           "$HOME/Steam/steamapps/common/Torchlight/TorchlightMac.app" "$HOME/torchlight/TorchlightMac.app"; do
    [ -f "$c/Contents/Resources/Pak.zip" ] && { APP="$c"; break; }
  done
fi
if [ ! -f "$APP/Contents/Resources/Pak.zip" ]; then echo "Can't find the game data (TorchlightMac.app). Set TORCHLIGHT_APP=/path/to/TorchlightMac.app"; exit 1; fi
[ -x ./torchlight ] || { echo "Build the game first with ./build.sh"; exit 1; }
mkdir -p res
for f in "$APP/Contents/Resources/"*; do
  n="res/$(basename "$f")"; [ -d "$n" ] && [ ! -L "$n" ] && rmdir "$n" 2>/dev/null   # an empty stand-in from an earlier, incomplete copy
  ln -sfn "$f" "$n"
done
mkdir -p res/music res/programs
export TL_ROOT="$PWD/res" TL_SHOTDIR="${TL_SHOTDIR:-$PWD}"
# frames that took too long, and why, with a summary every minute: see torchlight-perf.log
export TL_PERFLOG="${TL_PERFLOG-$PWD/torchlight-perf.log}"
if [ "$(uname -s)" = Darwin ]; then
  export TL_HOME="$HOME"
else
  # the game expects a Mac home folder (/Users/name); behind it, saves and settings are kept in
  #   ~/.local/share/runic games/torchlight/   (or under $XDG_DATA_HOME)
  DATA="${XDG_DATA_HOME:-$HOME/.local/share}"
  export TL_GAME_HOME="/Users/${USER:-player}" TL_APPSUPPORT="$DATA" TL_HOME="$DATA/torchlight-recompiled/home"
  mkdir -p "$TL_HOME" "$DATA/runic games/torchlight"
  # ./run.sh vulkan (or TL_RENDERER=vulkan): draw through the Vulkan driver, using Mesa's Zink
  if [ "$1" = vulkan ] || [ "$TL_RENDERER" = vulkan ]; then export MESA_LOADER_DRIVER_OVERRIDE=zink; [ -n "$TL_THREADS" ] || TL_THREADS=2; fi
  # TL_THREADS: 0 everything on one processor core; 1 (the default) sound on another; 2 the graphics driver's work
  # too. 2 is the default for Vulkan only: with OpenGL on an Apple M1 (Aurora's driver) the game stopped with an X error.
  export TL_THREADS="${TL_THREADS:-1}"
  if [ "$TL_THREADS" = 2 ]; then export mesa_glthread=true; else export mesa_glthread=false; fi
fi
LOG="${TL_LOG:-torchlight.log}"
"${TL_PROGRAM:-./torchlight}" image.bin 2>&1 | tee "$LOG"; r=${PIPESTATUS[0]}
if [ "$r" != 0 ] && [ "$r" != 130 ] && [ "$r" != 143 ]; then   # keep the log of a crash (the last 10): the next start overwrites torchlight.log
  mkdir -p crashes; C="crashes/$(date +%Y-%m-%d_%H-%M-%S)_$$.log"; cp "$LOG" "$C"; echo "Torchlight stopped unexpectedly (code $r). The log is $PWD/$C"
  ls -t crashes/*.log | tail -n +11 | while read -r f; do rm -f "$f"; done
fi
exit "$r"
