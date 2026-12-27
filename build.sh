#!/bin/bash
# Builds the recompiled Torchlight, on a Mac (Apple Silicon or Intel) or on Linux (arm64 or x86-64).
#   Mac:   needs the Xcode command line tools:  xcode-select --install
#   Linux: needs clang (or gcc) and the zlib headers, e.g.  sudo apt install clang zlib1g-dev
#          (Fedora: sudo dnf install clang zlib-devel   Arch: sudo pacman -S clang zlib)
# Safe to run again: units that are already built are skipped. Set JOBS=n to change parallel jobs.
# OPT sets how hard the compiler optimises the game code. Left out, the engine and the busiest parts of the
# game get -O2 and the rest -O1: measured in a dungeon, -O2 gains only about 3%, and takes longer to build.
# OPT=-O1 or OPT=-O2 uses that for everything. Changing it rebuilds everything once.
set -e
cd "$(dirname "$0")"
OS=$(uname -s)
if [ "$OS" = Darwin ]; then
  if ! xcrun --find clang >/dev/null 2>&1; then
    echo "The Xcode command line tools are missing. Run:  xcode-select --install   then run this script again."
    exit 1
  fi
  CC=clang
  CPUS=$(sysctl -n hw.ncpu); MEMGB=$(( $(sysctl -n hw.memsize) / 1073741824 ))
  PLATFLAGS=""
else
  if [ -z "$CC" ]; then CC=$(command -v clang || command -v gcc || true); fi
  if [ -z "$CC" ]; then echo "No C compiler found. Install clang:  sudo apt install clang zlib1g-dev  (or your distribution's equivalent)"; exit 1; fi
  if ! echo '#include <zlib.h>' | "$CC" -E -x c - >/dev/null 2>&1; then
    echo "The zlib headers are missing. Install them:  sudo apt install zlib1g-dev   (Fedora: zlib-devel, Arch: zlib)"; exit 1
  fi
  CPUS=$(nproc); MEMGB=$(( $(awk '/MemTotal/ {print $2}' /proc/meminfo) / 1048576 ))
  # match the Mac build's arithmetic: plain char is signed there, and fused multiply-add only within
  # an expression (gcc would otherwise fuse more freely)
  PLATFLAGS="-fsigned-char -ffp-contract=on"
fi
export CC
if [ ! -d src/units ]; then
  echo "src/units is missing: generate the game code first with  tools/regenerate.sh /path/to/TorchlightMac.app"; exit 1
fi
JOBS=${JOBS:-$(( MEMGB / 2 < CPUS ? MEMGB / 2 : CPUS ))}; [ "$JOBS" -lt 1 ] && JOBS=1
OPT=${OPT:-auto}
CFLAGS="-w $PLATFLAGS -fno-strict-aliasing -Wno-error=implicit-function-declaration -Wno-error=int-conversion -Wno-error=incompatible-pointer-types -Wno-error=incompatible-function-pointer-types"
mkdir -p obj
[ -f obj/.opt ] || [ -z "$(ls obj/*.o 2>/dev/null)" ] || echo "-O1" > obj/.opt   # builds made before this option were -O1
if [ "$(cat obj/.opt 2>/dev/null)" != "$OPT" ]; then
  [ -n "$(ls obj/*.o 2>/dev/null)" ] && echo "Optimisation level changed to $OPT: rebuilding everything."
  rm -f obj/*.o; echo "$OPT" > obj/.opt
fi
export CFLAGS OPT
if [ ! -f src/bridge/stubs.h ] || [ src/bridge/imports_linked.c -nt src/bridge/stubs.h ]; then python3 src/gen_stubs.py; fi
python3 src/gen_weak.py      # a new native version in the bridge: only the unit it's from is built again
find src/units -name '*.c' | sort > obj/units.txt
TOTAL=$(wc -l < obj/units.txt | tr -d ' ')
echo "Compiling $TOTAL game units with $JOBS jobs (the first build takes a while: roughly 20-60 minutes)..."
compile_unit() {
  c="$1"; rel="${c#src/units/}"; o="obj/$(echo "${rel%.c}" | tr '/' '_').o"; w="src/weak/${rel%.c}.h"
  if [ -f "$o" ] && [ "$o" -nt "$c" ] && [ "$o" -nt "$(dirname "$c")/rt.h" ] && { [ ! -f "$w" ] || [ "$o" -nt "$w" ]; }; then exit 0; fi
  opt="$OPT"; if [ "$OPT" = auto ]; then case "$rel" in
    TorchlightMac/*_00[8][6adef]0000.c|TorchlightMac/*_00890000.c|TorchlightMac/*_00920000.c|TorchlightMac/*_00990000.c|TorchlightMac/*_00a70000.c|TorchlightMac/*_00b00000.c) opt=-O2 ;;
    TorchlightMac/*) opt=-O1 ;; *) opt=-O2 ;; esac; fi
  inc=""; [ -f "$w" ] && inc="-include $w"
  # The code saves the processor's flags around every call, but by the i386 calling rules nothing may rely on
  # them after a call or a return: leaving that out also spares working them out. (They are kept where a
  # function runs on into the next one.)
  if sed -E -e '/WR4\(CPU\+.*( fl_20[0-9a-f] = CPU\[|\(void\)0; return; \}$)/ { s/ CPU\[0x20[02467b]\] = fl_20[02467b];//g; s/ fl_20[02467b] = CPU\[0x20[02467b]\];//g }' "$c" |
     $CC $opt $CFLAGS $inc -I"$(dirname "$c")" -x c -c - -o "$o.tmp" 2> "$o.log"; then mv "$o.tmp" "$o"; rm -f "$o.log"; echo "  built $rel"
  else echo "  FAILED $rel (see $o.log)"; exit 1; fi
}
export -f compile_unit
xargs -P "$JOBS" -I{} bash -c 'compile_unit "$@"' _ {} < obj/units.txt
echo "Compiling the bridge..."
BRIDGE="src/bridge/*.c"; [ "$OS" != Darwin ] && BRIDGE="$BRIDGE src/bridge/linux/*.c"
for f in $BRIDGE; do
  o="obj/bridge_$(basename "${f%.c}").o"
  [ -f "$o" ] && [ "$o" -nt "$f" ] && [ "$o" -nt src/bridge/plat.h ] && [ "$o" -nt src/bridge/rt_bridge.h ] && [ "$o" -nt src/bridge/gl_filter.inc ] && [ "$o" -nt src/bridge/gl_gen.inc ] && [ "$o" -nt src/bridge/entry.h ] && continue
  $CC -O2 -w $PLATFLAGS -Wno-error=implicit-function-declaration -Isrc/bridge -c "$f" -o "$o"
done
[ "$OS" = Darwin ] && clang -O1 -w -Isrc/bridge -c src/bridge/plat_mac.m -o obj/bridge_plat_mac.o
echo "Linking..."
[ -f torchlight ] && cp -p torchlight torchlight.previous   # to compare with (./bench.sh) or go back to
# drop objects of game units that no longer exist (after regenerating the code)
sed -e 's#^src/units/##' -e 's#\.c$##' -e 's#/#_#g' -e 's#^#obj/#' -e 's#$#.o#' obj/units.txt > obj/units_o.txt
for o in obj/*.o; do case "$o" in obj/bridge_*) ;; *) grep -qxF "$o" obj/units_o.txt || rm -f "$o";; esac; done
if [ "$OS" = Darwin ]; then
  clang -o torchlight obj/*.o -framework Cocoa -framework OpenGL -framework AudioToolbox -framework CoreAudio -lz -Wl,-stack_size,0x4000000
  echo "Done. Start the game with:  ./run.sh    (or run ./make_app.sh to get a double-clickable app)"
else
  rm -f obj/bridge_plat_mac.o; chmod +x run.sh make_app.sh bench.sh install_linux.sh 2>/dev/null || true
  $CC -o torchlight obj/*.o -lz -ldl -lm -lpthread
  echo "Done. Start the game with:  ./run.sh    (or bash install_linux.sh to add it to your applications menu)"
fi
