#!/bin/bash
# Regenerates the recompiled game code (src/units, src/weak, the generated tables in src/bridge, and
# image.bin) from your own copy of Torchlight, then you build as usual with ./build.sh.
#
#   tools/regenerate.sh /path/to/TorchlightMac.app
#
# Needs Ghidra 12.2 with a Java 25 JDK, Python 3 and LLVM's objdump; tools/README.md says how to get them on
# Linux and on a Mac. Ghidra's own native programs aren't used, so the plain download also works on ARM Linux.
# Takes roughly 20-60 minutes and ~3 GB of scratch space in regen_work/ (delete it afterwards). Safe to re-run:
# finished steps are skipped. Extra options are passed to regen.py (see: tools/regen.py --help).
set -e
cd "$(dirname "$0")/.."
KIT="$PWD"
APP="$1"; shift || true
if [ -z "$APP" ] || [ ! -d "$APP" ]; then
  echo "usage: tools/regenerate.sh /path/to/TorchlightMac.app [regen.py options]"
  echo "  (Steam: right-click Torchlight > Manage > Browse local files, the app is in that folder)"
  exit 1
fi
PY=$(command -v python3 || true)
[ -z "$PY" ] && { echo "Python 3 is missing (Linux: sudo apt install python3; macOS: xcode-select --install)"; exit 1; }

# Ghidra: $GHIDRA_HOME, or the usual install places
if [ -z "$GHIDRA_HOME" ]; then
  for d in /opt/homebrew/Caskroom/ghidra/*/ghidra_*_PUBLIC /usr/local/Caskroom/ghidra/*/ghidra_*_PUBLIC \
           "$KIT"/ghidra_*_PUBLIC "$KIT"/../ghidra_*_PUBLIC "$HOME"/ghidra_*_PUBLIC "$HOME"/Downloads/ghidra_*_PUBLIC "$HOME"/Applications/ghidra_*_PUBLIC /Applications/ghidra_*_PUBLIC /opt/ghidra*; do
    [ -x "$d/support/analyzeHeadless" ] && GHIDRA_HOME="$d"
  done
fi
if [ -z "$GHIDRA_HOME" ] || [ ! -x "$GHIDRA_HOME/support/analyzeHeadless" ]; then
  echo "Ghidra not found. Unpack it next to this folder, or set GHIDRA_HOME to its folder. See tools/README.md."
  exit 1
fi
# Java for Ghidra: $JAVA_HOME, else a new enough one from the usual places
NEED=$(sed -n 's/^application.java.min=//p' "$GHIDRA_HOME/Ghidra/application.properties" 2>/dev/null); NEED=${NEED:-25}
jver() { "$1/bin/java" -version 2>&1 | sed -n 's/.* version "\([0-9]*\).*/\1/p' | head -1; }
ok() { [ -n "$1" ] && [ -x "$1/bin/javac" ] && [ "$(jver "$1")" -ge "$NEED" ] 2>/dev/null; }
if ! ok "$JAVA_HOME"; then
  JAVA_HOME=
  for d in "$(/usr/libexec/java_home -v "$NEED+" 2>/dev/null)" /usr/lib/jvm/* /opt/homebrew/opt/openjdk*; do ok "$d" && { JAVA_HOME="$d"; break; }; done
fi
[ -n "$JAVA_HOME" ] || { echo "This Ghidra needs a Java $NEED JDK (Linux: sudo apt install openjdk-$NEED-jdk-headless; macOS: brew install --cask temurin)"; exit 1; }
export JAVA_HOME PATH="$JAVA_HOME/bin:$PATH"

# Ghidra needs about 3 GB per instance; run two at once when there is room
MEMGB=$(( $( (sysctl -n hw.memsize 2>/dev/null || awk '/MemTotal/{print $2*1024}' /proc/meminfo) ) / 1073741824 ))
JOBS=1; [ "$MEMGB" -ge 12 ] && JOBS=2; [ "$MEMGB" -ge 24 ] && JOBS=4
echo "Ghidra: $GHIDRA_HOME   Java: $(jver "$JAVA_HOME")   parallel Ghidra jobs: $JOBS"
exec "$PY" -u tools/regen.py --app "$APP" --kit "$KIT" --ghidra "$GHIDRA_HOME" --jobs "$JOBS" "$@"
