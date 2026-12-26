#!/bin/bash
# Measures how fast the game runs on this computer, in different ways, for about a minute each (Linux).
#   ./bench.sh                         as when playing, and flat out
#   ./bench.sh previous opengl         any of: play vsync previous onecore opengl twocore vulkan wayland
# It continues your last character on a COPY of your saves; your own files are not touched. Leave the mouse
# and keyboard alone and the window visible while it runs. Results are also written to bench-results.txt.
cd "$(dirname "$0")"
DATA="${XDG_DATA_HOME:-$HOME/.local/share}"; SAVES="$DATA/runic games/torchlight"
[ -n "$(ls "$SAVES/save/"*.SVT 2>/dev/null)" ] || { echo "No saved character found in $SAVES/save"; exit 1; }
if pgrep -f "torchlight image.bin" >/dev/null; then echo "Quit Torchlight first."; exit 1; fi
TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT
FROM=${FROM:-35}; TO=${TO:-60}
OUT=bench-results.txt
{ echo; echo "== $(date '+%Y-%m-%d %H:%M')  $(uname -r)  $(nproc) processors  power: $(cat /sys/class/power_supply/*/status 2>/dev/null | head -1)"; } | tee -a $OUT
one() {   # name, then settings
  name=$1; shift; rm -rf "$TMP/d"; mkdir -p "$TMP/d/runic games/torchlight"
  cp -r "$SAVES/save" "$TMP/d/runic games/torchlight/"; cp "$SAVES"/*.txt "$SAVES"/*.dat "$TMP/d/runic games/torchlight/" 2>/dev/null
  python3 - "$TMP/d/runic games/torchlight/local_settings.txt" <<'P'
import sys, re
p = sys.argv[1]; s = open(p, encoding='utf-16').read()
for k, v in (('RES_WIDTH', 1440), ('RES_HEIGHT', 900), ('FULLSCREEN', 0)): s = re.sub(r'(?m)^(\s*%s :).*?(\r?)$' % k, r'\g<1>%d\2' % v, s)
open(p, 'w', encoding='utf-16', newline='').write(s)
P
  printf '%-10s ' "$name" | tee -a $OUT
  env XDG_DATA_HOME="$TMP/d" vblank_mode=0 TL_BENCH=$FROM,$TO TL_PERFLOG="$TMP/perf" TL_LOG="$TMP/log" TL_INPUT="200:click:1157,761" "$@" timeout $((TO + 20)) ./run.sh > "$TMP/screen" 2>&1
  if grep -q '^END' "$TMP/perf" 2>/dev/null; then grep '^END' "$TMP/perf" | tail -1 | sed -E 's/^END +[0-9.]+ s: //' | tee -a $OUT
  else   # the previous version has no slowdown log: work it out from its frame counts
    python3 - "$TMP/screen" $FROM <<'P' | tee -a $OUT
import re, sys
f = [(int(a), float(b)) for a, b in re.findall(r'\[tl\] frame (\d+) \(([\d.]+) s', open(sys.argv[1], errors='replace').read())]
g = [x for x in f if x[1] >= float(sys.argv[2])]
print('%.1f fps average' % ((g[-1][0] - g[0][0]) / (g[-1][1] - g[0][1])) if len(g) > 1 else 'no result: ' + ''.join(open(sys.argv[1], errors='replace').readlines()[-2:]).strip())
P
  fi
  grep -haE "processor:|pacing|window (out|in)|X error|GL error|^X Error|request|error code" "$TMP/screen" | head -12 | sed 's/^/             /' >> $OUT
  grep -h '^PROFILE' "$TMP/perf" 2>/dev/null | head -45 >> $OUT
  grep -hE "GL renderer|SDL video driver" "$TMP/log" "$TMP/screen" 2>/dev/null | sort -u | sed 's/^\[tl\] /             /' >> $OUT; rm -f "$TMP/perf"
}
T=("$@"); [ ${#T[@]} = 0 ] && T=(play opengl)
echo "About $(( ${#T[@]} * (TO + 5) / 60 + 1 )) minutes; the game will start and stop by itself."
for t in "${T[@]}"; do case $t in
  previous) [ -x torchlight.previous ] && one previous TL_PROGRAM=./torchlight.previous SDL_VIDEODRIVER=x11 TL_THREADS=0 ;;
  opengl)   one opengl SDL_VIDEODRIVER=x11 TL_PROF=1 ;;   # also lists the busiest functions, in the results file
  onecore)  one onecore SDL_VIDEODRIVER=x11 TL_THREADS=0 ;;
  play)     one play SDL_VIDEODRIVER=x11 TL_BENCHPACED=1 vblank_mode=1 ;;      # at the display's own pace, as when playing: should be 60
  vsync)    one vsync SDL_VIDEODRIVER=x11 TL_BENCHPACED=1 TL_PACE=vsync vblank_mode=1 ;;   # waiting in the driver
  twocore)  one twocore SDL_VIDEODRIVER=x11 TL_THREADS=2 ;;   # OpenGL with the driver on another core
  vulkan)   one vulkan SDL_VIDEODRIVER=x11 TL_RENDERER=vulkan ;;
  wayland)  one wayland SDL_VIDEODRIVER=wayland ;;
esac; done
echo; echo "Saved in $PWD/$OUT"
