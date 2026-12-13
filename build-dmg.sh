#!/usr/bin/env bash
# Builds a "Solid Edge 2026.app" from the Wine runtime + installed prefix and packages it into a DMG.
#   ./build-dmg.sh         DMG in dist/ (for your other Macs – do not redistribute publicly)
#   ./build-dmg.sh --app   place the app in /Applications (or ~/Applications) only, without DMG
# The app is built small (launcher, wait window, icon, uninstaller app): macOS scans every byte in the
# bundle on first open; at 14 GB that takes over a minute with no feedback. Wine and the Windows environment
# are therefore placed alongside as "inhalt" – for --app in the working folder (…/SolidEdge2026/neu, APFS clone),
# and in the DMG inside the hidden folder .solidedge-inhalt. The launcher copies it on first launch (with a
# progress window): Wine into the app, and the Windows environment into the working folder (installed) or
# also into the app (portable) depending on the chosen mode.
# Env: SE_APP_ZIEL (target folder for --app), SE_DATA_DIR (working folder) – for testing.
# Prerequisite: ./install.sh has completed and Solid Edge launches with ./start.sh.
# The installer folder and ZIP are NOT included.
set -euo pipefail
source "$(dirname "$0")/env.sh"

step() { printf '\n==> %s\n' "$*"; }

APP_NAME="Solid Edge 2026"
DIST="$SE_ROOT/dist"
STAGE="$SE_ROOT/build/dmg-root"
APP="$STAGE/$APP_NAME.app"
DMG="$DIST/SolidEdge2026-macOS.dmg"
NUR_APP=0; [ "${1:-}" = "--app" ] && NUR_APP=1
DATA="${SE_DATA_DIR:-$HOME/Library/Application Support/SolidEdge2026}"
if [ "$NUR_APP" = 1 ]; then INHALT="$DATA/neu"; else INHALT="$STAGE/.solidedge-inhalt"; fi
STAND="$(date +%Y%m%d-%H%M%S)-$RANDOM"   # Build ID: links app and content
FORMAT="${DMG_FORMAT:-ULFO}"   # ULFO = LZFSE (fast, good), ULMO = LZMA (smaller, much slower), UDZO = zlib

[ -f "$SE_EXE" ] || { echo "Edge.exe missing – run ./install.sh first." >&2; exit 1; }

step "Ensure latest patches, custom DLLs, fonts, and Retina config are applied to prefix"
"$WINESERVER" -k 2>/dev/null || true
"$WINESERVER" -w 2>/dev/null || true
"$SE_ROOT/apply-config.sh"

step "Stop Wine so the prefix is idle"
"$WINESERVER" -k 2>/dev/null || true
"$WINESERVER" -w 2>/dev/null || true

step "Create bundle skeleton ($APP)"
rm -rf "$SE_ROOT/build" "$INHALT"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources" "$INHALT"
cp "$SE_ROOT/app/launcher.sh" "$APP/Contents/MacOS/launcher.sh"
chmod +x "$APP/Contents/MacOS/launcher.sh"
if command -v clang >/dev/null 2>&1 && [ -f "$SE_ROOT/app/SolidEdge2026.m" ]; then
  clang -arch x86_64 -O2 -fobjc-arc -framework Cocoa "$SE_ROOT/app/SolidEdge2026.m" -o "$APP/Contents/MacOS/SolidEdge2026"
else
  cp "$SE_ROOT/app/launcher.sh" "$APP/Contents/MacOS/SolidEdge2026"
fi
chmod +x "$APP/Contents/MacOS/SolidEdge2026"
cp "$SE_ROOT/app/Info.plist" "$APP/Contents/Info.plist"
cp "$SE_ROOT/app/warten.js" "$APP/Contents/Resources/warten.js"   # Progress window on startup
cp "$SE_ROOT/config.conf" "$APP/Contents/Resources/config.conf.default"
cp "$SE_ROOT/dxvk.conf" "$APP/Contents/Resources/dxvk.conf"
cp "$SE_ROOT/apply-config.sh" "$APP/Contents/Resources/apply-config.sh"
chmod +x "$APP/Contents/Resources/apply-config.sh"
mkdir -p "$APP/Contents/Resources/dlls"
[ -f "$SE_ROOT/opengl-wrapper/out/opengl32.dll" ] && cp "$SE_ROOT/opengl-wrapper/out/opengl32.dll" "$APP/Contents/Resources/dlls/opengl32.dll"
[ -f "$SE_ROOT/d2d1-build/out/d2d1.dll" ] && cp "$SE_ROOT/d2d1-build/out/d2d1.dll" "$APP/Contents/Resources/dlls/d2d1.dll"
[ -f "$SE_ROOT/tools/init-se-printer.exe" ] && cp "$SE_ROOT/tools/init-se-printer.exe" "$APP/Contents/Resources/init-se-printer.exe"
if [ ! -f "$WINEPREFIX/drive_c/windows/system32/gecko/2.47.4/wine_gecko/xul.dll" ] && [ -f "$SE_ROOT/runtime/gecko/wine-gecko-2.47.4-x86_64.msi" ]; then
  cp "$SE_ROOT/runtime/gecko/wine-gecko-2.47.4-x86_64.msi" "$APP/Contents/Resources/wine-gecko-2.47.4-x86_64.msi"
fi
# "Solid Edge deinstallieren.app" – placed next to the app by the launcher in "installed" mode.
D="$APP/Contents/Resources/Solid Edge deinstallieren.app"
mkdir -p "$D/Contents/MacOS" "$D/Contents/Resources"
cp "$SE_ROOT/app/deinstallieren.sh" "$D/Contents/MacOS/deinstallieren"
chmod +x "$D/Contents/MacOS/deinstallieren"
cp "$SE_ROOT/app/Deinstallieren-Info.plist" "$D/Contents/Info.plist"
# App icon extracted from the installed Edge.exe (the Siemens icon is intentionally not in the repo).
"$SE_ROOT/app/icon-erzeugen.sh" "$SE_EXE" "$APP/Contents/Resources/AppIcon.icns" \
  || echo "Note: no app icon created (7z missing?) – the app will use the default icon."

step "Copy Wine runtime (APFS clone)"
if [ "$SE_RUNTIME" = "metalsharp-x64" ] && [ -d "$SE_ROOT/runtime/MetalSharp-Wine-x86_64.app" ]; then
  cp -cR "$SE_ROOT/runtime/MetalSharp-Wine-x86_64.app" "$INHALT/MetalSharp-Wine-x86_64.app"
  cp "$SE_ROOT/app/Wine-Info.plist" "$SE_ROOT/app/wine-umbenennen.sh" "$APP/Contents/Resources/"
  "$SE_ROOT/app/wine-umbenennen.sh" "$INHALT/MetalSharp-Wine-x86_64.app/Contents" "$SE_ROOT/app/Wine-Info.plist" "$APP/Contents/Resources/AppIcon.icns"
else
  cp -cR "$SE_ROOT/runtime/Wine Staging.app/Contents/Resources/wine" "$INHALT/wine"
  # Dock name "Solid Edge 2026" instead of "wine" (rationale in app/wine-umbenennen.sh). Script and template are
  # also bundled in the app so the launcher can update Wine from older content packages.
  cp "$SE_ROOT/app/Wine-Info.plist" "$SE_ROOT/app/wine-umbenennen.sh" "$APP/Contents/Resources/"
  "$SE_ROOT/app/wine-umbenennen.sh" "$INHALT/wine" "$SE_ROOT/app/Wine-Info.plist" "$APP/Contents/Resources/AppIcon.icns"
fi

step "Copy prefix as template (APFS clone) and clean up"
cp -cR "$WINEPREFIX" "$INHALT/prefix"
P="$INHALT/prefix"
if [ -n "${USER:-}" ] && [ -d "$P/drive_c/users/$USER" ]; then
  U="$USER"
else
  U="$(basename "$(find "$P/drive_c/users" -mindepth 1 -maxdepth 1 -type d ! -name Public ! -name Default ! -name 'All Users' | head -1)")"
fi
echo "${SE_EXE#$WINEPREFIX/drive_c/}" > "$APP/Contents/Resources/edge-path.txt"
rm -f "$P/.se-ready" "$P/.se-msync-cap" "$P/.se-config-state" "$P/winetricks.log"
rm -f "$P/drive_c/users/$U/AppData/Roaming/Siemens/Solid Edge/Version 226/Customization/"*/*-LayoutCustom.xml 2>/dev/null || true
# Remove temp files, logs, caches, installer cache, and drive links (which point to this machine).
rm -rf "$P/drive_c/users/$U/AppData/Local/Temp/"* \
       "$P/drive_c/users/$U/Temp/"* \
       "$P/drive_c/windows/temp/"* \
       "$P/drive_c/windows/Installer/"*.tmp \
       "$P/drive_c/windows/Logs/"* \
       "$P/drive_c/ProgramData/Package Cache" \
       "$P/drive_c/users/$U/AppData/Roaming/Siemens/Solid Edge/Version 226/SEPDFScratch" \
       "$P/dosdevices" \
       "$P/drive_c/shaders" "$P/drive_c/secapture" "$P/drive_c/setrace" "$P/drive_c/skizze-test.par"   # Diagnostics (Mesa shader capture) / MCP image tool
find "$P/drive_c/users" -mindepth 2 -maxdepth 2 -type l -delete
find "$P/drive_c" -iname '*.log' -path '*Temp*' -delete 2>/dev/null || true

step "Strip personal data (username, hostname, recent files lists, Mac paths, browser profiles)"
# Exit code != 0 = personal data still in prefix (files listed in output) → do not build DMG.
$NIEDRIG python3 -I "$SE_ROOT/app/prefix-anonymisieren.py" "$P" "$U" user \
  || { echo "Aborted: personal data in prefix (see above) – extend app/prefix-anonymisieren.py." >&2; exit 1; }
echo "user" > "$APP/Contents/Resources/prefix-user.txt"

# Write build ID last – only then is the content considered complete.
echo "$STAND" > "$APP/Contents/Resources/stand.txt"
echo "$STAND" > "$INHALT/stand.txt"

if [ "$NUR_APP" = 1 ]; then
  ZIEL="${SE_APP_ZIEL:-/Applications}"; [ -w "$ZIEL" ] || { ZIEL="$HOME/Applications"; mkdir -p "$ZIEL"; }
  step "Move app to $ZIEL"
  rm -rf "$ZIEL/$APP_NAME.app"
  mv "$APP" "$ZIEL/"
  rm -rf "$SE_ROOT/build"
  step "Done: $ZIEL/$APP_NAME.app (content in $INHALT – first launch will adopt it)"
  exit 0
fi

step "Symlink to /Applications"
ln -s /Applications "$STAGE/Applications"
# Note in the DMG window: first launch copies content from the DMG – it must stay mounted.
cat > "$STAGE/Bitte lesen – DMG beim ersten Start geöffnet lassen.txt" <<'TXT'
Solid Edge 2026 for Mac

1. Drag "Solid Edge 2026" into the "Applications" folder.
2. KEEP THIS DMG MOUNTED and launch Solid Edge from "Applications"
   (on the very first launch: right-click the app → "Open").
3. On first launch, choose "Installed" or "Portable". Solid Edge will then copy
   the Windows environment (~13 GB) from this DMG – this takes a few minutes,
   and a window will show progress.
4. Once Solid Edge is running, you can eject the DMG.

Prerequisite: Rosetta 2 (in Terminal: softwareupdate --install-rosetta).
TXT

step "Build DMG ($FORMAT) – takes a while"
mkdir -p "$DIST"
rm -f "$DMG"
$NIEDRIG hdiutil create -volname "$APP_NAME" -srcfolder "$STAGE" -fs APFS -format "$FORMAT" -ov "$DMG"
rm -rf "$SE_ROOT/build"

step "Done: $DMG ($(du -h "$DMG" | cut -f1))"
