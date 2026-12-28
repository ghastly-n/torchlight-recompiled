#!/bin/bash
# Installs the built game on Linux as an ordinary application: everything it needs in one folder, an entry with an
# icon in the applications menu, and a "torchlight" command. Run it again after each ./build.sh to update.
#   ./install_linux.sh            install or update
#   ./install_linux.sh --remove   uninstall (saves and settings are kept)
# TORCHLIGHT_APP=/path/to/TorchlightMac.app  the game data, if it isn't in game/
# TORCHLIGHT_DEST=/some/folder               where to install, instead of ~/Games/Torchlight
set -e
cd "$(dirname "$0")"
SHARE="${XDG_DATA_HOME:-$HOME/.local/share}"
DEST="${TORCHLIGHT_DEST:-$HOME/Games/Torchlight}"
MENU="$SHARE/applications/torchlight-recompiled.desktop"
ICONS="$SHARE/icons/hicolor"
CMD="$HOME/.local/bin/torchlight"
MARK=".torchlight-recompiled"      # only a folder this script made is ever replaced or removed
if [ -e "$DEST" ] && [ ! -e "$DEST/$MARK" ] && [ -n "$(ls -A "$DEST" 2>/dev/null)" ]; then
  echo "$DEST already exists and wasn't made by this script. Set TORCHLIGHT_DEST to another folder."; exit 1; fi
if [ -e "$DEST/lock" ] && ! flock -n "$DEST/lock" true; then echo "Torchlight is running. Quit it first."; exit 1; fi

if [ "$1" = --remove ]; then
  [ -e "$DEST/$MARK" ] && rm -rf "$DEST"
  rm -f "$MENU" "$ICONS"/*/apps/torchlight-recompiled.png
  [ -L "$CMD" ] && [ "$(readlink "$CMD")" = "$DEST/Torchlight" ] && rm -f "$CMD"
  echo "Removed Torchlight. Your saves are still in $SHARE/runic games/torchlight/"; exit 0
fi

[ -x torchlight ] || { echo "Build the game first with: bash build.sh"; exit 1; }
APP=
for c in "$TORCHLIGHT_APP" "$PWD/game/TorchlightMac.app" "$PWD/../mac-full/TorchlightMac.app" "$HOME/Downloads/torchlight/mac/TorchlightMac.app"; do
  [ -n "$c" ] && [ -f "$c/Contents/Resources/Pak.zip" ] && { APP="$(cd "$c" && pwd)"; break; }; done
[ -n "$APP" ] || { echo "Can't find the game data. Set TORCHLIGHT_APP=/path/to/TorchlightMac.app"; exit 1; }
[ -n "$(ls -A "$APP/Contents/Resources/music" 2>/dev/null)" ] || echo "Note: this copy of the game has no music."

echo "Installing to $DEST (about 600 MB)..."
mkdir -p "$DEST/res" "$(dirname "$MENU")" "$(dirname "$CMD")"; touch "$DEST/$MARK"
cp -RLu --reflink=auto "$APP/Contents/Resources/." "$DEST/res/"; chmod -R u+w "$DEST/res"; mkdir -p "$DEST/res/music" "$DEST/res/programs"
cp --reflink=auto torchlight "$DEST/program.new"; chmod +x "$DEST/program.new"; mv -f "$DEST/program.new" "$DEST/program"
cp --reflink=auto image.bin "$DEST/image.new"; mv -f "$DEST/image.new" "$DEST/image.bin"

cat > "$DEST/Torchlight.new" <<'EOS'
#!/bin/bash
# Starts Torchlight. Saves and settings: ~/.local/share/runic games/torchlight/   Logs: ~/.local/share/torchlight-recompiled/
HERE="$(dirname "$(readlink -f "$0")")"; cd "$HERE" || exit 1
say() { echo "$1" >&2; if command -v zenity >/dev/null; then zenity --error --title=Torchlight --no-markup --text="$1" 2>/dev/null
  elif command -v kdialog >/dev/null; then kdialog --title Torchlight --error "$1"; elif command -v notify-send >/dev/null; then notify-send Torchlight "$1"; fi; }
exec 9>"$HERE/lock"
flock -n 9 || { say "Torchlight is already running."; exit 1; }
DATA="${XDG_DATA_HOME:-$HOME/.local/share}"; LOGS="$DATA/torchlight-recompiled"
export TL_ROOT="$HERE/res" TL_GAME_HOME="/Users/${USER:-player}" TL_APPSUPPORT="$DATA" TL_HOME="$LOGS/home" TL_SHOTDIR="$LOGS"
mkdir -p "$TL_HOME" "$DATA/runic games/torchlight"
export SDL_VIDEODRIVER="${SDL_VIDEODRIVER:-x11}" SDL_VIDEO_X11_WMCLASS=torchlight-recompiled TL_THREADS="${TL_THREADS:-1}"
export mesa_glthread=false; [ "$TL_THREADS" = 2 ] && export mesa_glthread=true
[ -f "$LOGS/torchlight-perf.log" ] && [ "$(stat -c %s "$LOGS/torchlight-perf.log")" -gt 5000000 ] && mv -f "$LOGS/torchlight-perf.log" "$LOGS/torchlight-perf.old.log"
export TL_PERFLOG="${TL_PERFLOG-$LOGS/torchlight-perf.log}"
[ -f "$LOGS/torchlight.log" ] && mv -f "$LOGS/torchlight.log" "$LOGS/torchlight.previous.log"
./program image.bin >"$LOGS/torchlight.log" 2>&1; r=$?
if [ $r != 0 ] && [ $r != 130 ] && [ $r != 143 ]; then   # keep the log of a crash: starting again doesn't overwrite it (the last 10 are kept)
  mkdir -p "$LOGS/crashes"; C="$LOGS/crashes/$(date +%Y-%m-%d_%H-%M-%S)_$$.log"; cp "$LOGS/torchlight.log" "$C"
  ls -t "$LOGS/crashes"/*.log | tail -n +11 | while read -r f; do rm -f "$f"; done
  say "Torchlight stopped unexpectedly (code $r). The log is $C"
fi
exit $r
EOS
chmod +x "$DEST/Torchlight.new"; mv -f "$DEST/Torchlight.new" "$DEST/Torchlight"
ln -sfn "$DEST/Torchlight" "$CMD"

# the game's own icon, out of its Mac icon file (128 pixels; 256 and 512 too if Python can read JPEG 2000)
mkdir -p "$ICONS/128x128/apps"
python3 - "$APP/Contents/Resources/Torchlight.icns" "$ICONS" <<'EOP' || echo "Note: couldn't make the icon; the game itself is fine."
import sys, struct, zlib, os, io
d = open(sys.argv[1], 'rb').read(); part = {}; p = 8
while p < len(d): n = struct.unpack('>I', d[p+4:p+8])[0]; part[d[p:p+4]] = d[p+8:p+n]; p += n
s = part[b'it32'][4:]; N = 128 * 128; out = bytearray(); i = 0      # three run-length coded planes: red, green, blue
while len(out) < 3 * N:
    c = s[i]
    if c & 0x80: out += bytes([s[i+1]]) * (c - 125); i += 2
    else: out += s[i+1:i+2+c]; i += 2 + c
mask = part[b't8mk']
rows = b''.join(b'\0' + b''.join(bytes((out[k], out[N+k], out[2*N+k], mask[k])) for k in range(y*128, y*128+128)) for y in range(128))
chunk = lambda t, b: struct.pack('>I', len(b)) + t + b + struct.pack('>I', zlib.crc32(t + b))
name = 'torchlight-recompiled.png'
open(f'{sys.argv[2]}/128x128/apps/{name}', 'wb').write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 128, 128, 8, 6, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(rows, 9)) + chunk(b'IEND', b''))
try:
    from PIL import Image
    for t, n in ((b'ic08', 256), (b'ic09', 512)):
        im = Image.open(io.BytesIO(part[t])).convert('RGBA'); f = f'{sys.argv[2]}/{n}x{n}/apps'; os.makedirs(f, exist_ok=True); im.save(f'{f}/{name}')
except Exception: pass
EOP

cat > "$MENU" <<EOD
[Desktop Entry]
Type=Application
Version=1.0
Name=Torchlight
Comment=Fight your way down through the mines below Torchlight
Exec="$DEST/Torchlight"
Path=$DEST
Icon=torchlight-recompiled
Terminal=false
Categories=Game;RolePlaying;
StartupWMClass=torchlight-recompiled
EOD
command -v update-desktop-database >/dev/null && update-desktop-database "$(dirname "$MENU")" 2>/dev/null || true
command -v gtk-update-icon-cache >/dev/null && gtk-update-icon-cache -qtf "$ICONS" 2>/dev/null || true
echo "Done. Torchlight is in your applications menu. Saves are where they were: $SHARE/runic games/torchlight/"
