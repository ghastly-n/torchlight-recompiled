#!/bin/bash
# On a Mac: wraps the built game into Torchlight.app, laid out like the original: double-click it, keep it in
# Applications or the Dock. On Linux: installs it with a menu entry (see install_linux.sh). Run ./build.sh first.
# The game data is linked from your Steam copy of TorchlightMac.app rather than copied; set
# TORCHLIGHT_APP before running this script if that copy is somewhere else.
# Saves, settings and Ogre.log go where the original puts them:
#   ~/Library/Application Support/runic games/torchlight/
set -e
cd "$(dirname "$0")"
if [ "$(uname -s)" != Darwin ]; then exec bash ./install_linux.sh "$@"; fi
[ -x torchlight ] || { echo "Build the game first with ./build.sh"; exit 1; }
DATA="$TORCHLIGHT_APP"; for c in "$PWD/game/TorchlightMac.app" "$HOME/Downloads/torchlight/mac/TorchlightMac.app"; do [ -z "$DATA" ] && [ -d "$c" ] && DATA="$c"; done
[ -f "$DATA/Contents/Resources/Pak.zip" ] || { echo "Can't find the game data at $DATA (set TORCHLIGHT_APP)"; exit 1; }
DATA="$(cd "$DATA" && pwd)"
APP="Torchlight.app"
rm -rf "$APP" "Torchlight Recompiled.app"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
cp torchlight "$APP/Contents/MacOS/torchlight"
cp image.bin "$APP/Contents/MacOS/image.bin"
# the original's Resources (Pak.zip, frameworks, icons, music, ...), linked
for f in "$DATA/Contents/Resources/"*; do ln -s "$f" "$APP/Contents/Resources/$(basename "$f")"; done

cat > "$APP/Contents/MacOS/TorchlightMac" <<'EOF'
#!/bin/bash
HERE="$(cd "$(dirname "$0")/.." && pwd)"
if [ ! -f "$HERE/Resources/Pak.zip" ]; then
  osascript -e 'display alert "Torchlight" message "The Steam copy of Torchlight that this app uses has moved. Run make_app.sh again."' >/dev/null 2>&1
  exit 1
fi
LOGDIR="$HOME/Library/Application Support/runic games/torchlight"
mkdir -p "$LOGDIR"
cd "$HERE/Resources"
export TL_ROOT="$HERE/Resources" TL_HOME="$HOME"
exec "$HERE/MacOS/torchlight" "$HERE/MacOS/image.bin" > "$LOGDIR/console.log" 2>&1
EOF
chmod +x "$APP/Contents/MacOS/TorchlightMac"

# the original Info.plist, pointed at our launcher
cat > "$APP/Contents/Info.plist" <<'EOF'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>CFBundleDevelopmentRegion</key><string>English</string>
	<key>CFBundleExecutable</key><string>TorchlightMac</string>
	<key>CFBundleIconFile</key><string>Torchlight.icns</string>
	<key>CFBundleIdentifier</key><string>com.runicgames.TorchlightMac</string>
	<key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
	<key>CFBundleName</key><string>Torchlight</string>
	<key>CFBundlePackageType</key><string>APPL</string>
	<key>CFBundleSignature</key><string>TRCH</string>
	<key>CFBundleVersion</key><string>1.0</string>
	<key>NSHighResolutionCapable</key><true/>
</dict>
</plist>
EOF
codesign --force --deep -s - "$APP" >/dev/null 2>&1 || true
echo "Made $APP. Double-click it to play; move it to Applications or the Dock if you like."
echo "Saves and logs: ~/Library/Application Support/runic games/torchlight/"
