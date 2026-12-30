#!/usr/bin/env bash
# Builds "Solid Edge 2026.app" from MetalSharp Wine 17.0 + the installed prefix and packages it into a DMG.
#   ./build-dmg.sh         build DMG in dist/ (for your other Macs - do not redistribute publicly)
#   ./build-dmg.sh --app   place the app in /Applications (or ~/Applications) only, without DMG
#
# The app bundle is shipped small (launcher, wait window, icon, uninstaller app) so macOS Gatekeeper
# verifies it quickly on first open. MetalSharp Wine and the Windows prefix are stored alongside as
# "content" (in ~/Library/Application Support/SolidEdge2026/new for --app, or .solidedge-content in the
# DMG). The launcher adopts it on first launch with a progress window.
# Env: SE_APP_DIR (target folder for --app), SE_DATA_DIR (working folder).
set -euo pipefail
source "$(dirname "$0")/env.sh"

step() { printf '\n==> %s\n' "$*"; }

APP_NAME="Solid Edge 2026"
DIST="$SE_ROOT/dist"
STAGE="$SE_ROOT/build/dmg-root"
APP="$STAGE/$APP_NAME.app"
DMG="$DIST/SolidEdge2026-macOS.dmg"
APP_ONLY=0; [ "${1:-}" = "--app" ] && APP_ONLY=1
DATA="${SE_DATA_DIR:-$HOME/Library/Application Support/SolidEdge2026}"
if [ "$APP_ONLY" = 1 ]; then CONTENT="$DATA/new"; else CONTENT="$STAGE/.solidedge-content"; fi
BUILD_ID="$(date +%Y%m%d-%H%M%S)-$RANDOM"
FORMAT="${DMG_FORMAT:-ULFO}"

[ -f "$SE_EXE" ] || { echo "Edge.exe missing - run ./setup.sh or ./install.sh first." >&2; exit 1; }
[ -d "$MS_APP" ] || { echo "MetalSharp Wine 17.0 missing: $MS_APP" >&2; exit 1; }
if pgrep -qf 'Program[/\\]Edge\.exe' || pgrep -qf 'KeyShot Studio[/\\]bin[/\\]keyshot\.exe'; then
  echo "Solid Edge or KeyShot is running - save your work and close it first." >&2
  exit 1
fi

step "Ensure latest patches, custom DLLs, fonts, and Retina config are applied to prefix"
"$WINESERVER" -k 2>/dev/null || true
"$WINESERVER" -w 2>/dev/null || true
# KeyShot's GPU mode stays out: it needs files made from KeyShot on each Mac (docs/keyshot-gpu.md). ./start.sh switches it on again here.
SE_KEYSHOT_GPU=0 "$SE_ROOT/apply-config.sh"

step "Stop Wine so the prefix is idle"
"$WINESERVER" -k 2>/dev/null || true
"$WINESERVER" -w 2>/dev/null || true

step "Create bundle skeleton ($APP)"
rm -rf "$SE_ROOT/build" "$CONTENT"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources" "$CONTENT"
cp "$SE_ROOT/app/launcher.sh" "$APP/Contents/MacOS/launcher.sh"
chmod +x "$APP/Contents/MacOS/launcher.sh"
if command -v clang >/dev/null 2>&1 && [ -f "$SE_ROOT/app/SolidEdge2026.m" ]; then
  clang -arch x86_64 -O2 -fobjc-arc -framework Cocoa "$SE_ROOT/app/SolidEdge2026.m" -o "$APP/Contents/MacOS/SolidEdge2026"
else
  cp "$SE_ROOT/app/launcher.sh" "$APP/Contents/MacOS/SolidEdge2026"
fi
chmod +x "$APP/Contents/MacOS/SolidEdge2026"
cp "$SE_ROOT/app/Info.plist" "$APP/Contents/Info.plist"
cp "$SE_ROOT/app/wait-window.js" "$APP/Contents/Resources/wait-window.js"
cp "$SE_ROOT/config.conf" "$APP/Contents/Resources/config.conf.default"
python3 -I - "$APP/Contents/Resources/config.conf.default" <<'PY'
import re, sys
p = sys.argv[1]
text = open(p, encoding="utf-8").read()
text = re.sub(r'^SE_USER_NAME=.*$', 'SE_USER_NAME=""', text, flags=re.M)
text = re.sub(r'^SE_ORGANIZATION=.*$', 'SE_ORGANIZATION=""', text, flags=re.M)
open(p, "w", encoding="utf-8").write(text)
PY
cp "$SE_ROOT/apply-config.sh" "$APP/Contents/Resources/apply-config.sh"
chmod +x "$APP/Contents/Resources/apply-config.sh"
mkdir -p "$APP/Contents/Resources/dlls"
[ -f "$SE_ROOT/opengl-wrapper/out/opengl32.dll" ] && cp "$SE_ROOT/opengl-wrapper/out/opengl32.dll" "$APP/Contents/Resources/dlls/opengl32.dll"
[ -f "$SE_ROOT/d2d1-build/out/d2d1.dll" ] && cp "$SE_ROOT/d2d1-build/out/d2d1.dll" "$APP/Contents/Resources/dlls/d2d1.dll"
[ -f "$SE_ROOT/keyshot-fonts/out/dwrite.dll" ] && cp "$SE_ROOT/keyshot-fonts/out/dwrite.dll" "$APP/Contents/Resources/dlls/dwrite.dll"
[ -f "$SE_ROOT/tools/init-se-printer.exe" ] && cp "$SE_ROOT/tools/init-se-printer.exe" "$APP/Contents/Resources/init-se-printer.exe"
"$SE_ROOT/app/build-dock-name.sh" || echo "Warning: app/build-dock-name.sh failed - the Dock may show \"wine\"." >&2
[ -f "$SE_ROOT/app/out/dock-name.dylib" ] && cp "$SE_ROOT/app/out/dock-name.dylib" "$APP/Contents/Resources/dock-name.dylib"
cp "$SE_ROOT/app/loader-names.sh" "$APP/Contents/Resources/loader-names.sh"
if [ ! -f "$WINEPREFIX/drive_c/windows/system32/gecko/2.47.4/wine_gecko/xul.dll" ] && [ -f "$SE_ROOT/runtime/gecko/wine-gecko-2.47.4-x86_64.msi" ]; then
  cp "$SE_ROOT/runtime/gecko/wine-gecko-2.47.4-x86_64.msi" "$APP/Contents/Resources/wine-gecko-2.47.4-x86_64.msi"
fi
# "Uninstall Solid Edge.app" - placed next to the app by the launcher in "installed" mode.
UAPP="$APP/Contents/Resources/Uninstall Solid Edge.app"
mkdir -p "$UAPP/Contents/MacOS" "$UAPP/Contents/Resources"
cp "$SE_ROOT/app/uninstall.sh" "$UAPP/Contents/MacOS/uninstall"
chmod +x "$UAPP/Contents/MacOS/uninstall"
cp "$SE_ROOT/app/Uninstall-Info.plist" "$UAPP/Contents/Info.plist"
# App icon extracted from the installed Edge.exe (Siemens icon is not committed to the repo).
"$SE_ROOT/app/create-icon.sh" "$SE_EXE" "$APP/Contents/Resources/AppIcon.icns" \
  || echo "Note: no app icon created (icon extraction failed?) - the app will use the default icon."

step "Copy MetalSharp Wine 17.0 runtime (APFS clone)"
cp -cR "$MS_APP" "$CONTENT/MetalSharp-Wine-x86_64.app"

step "Copy prefix as template (APFS clone) and clean up"
cp -cR "$WINEPREFIX" "$CONTENT/prefix"
P="$CONTENT/prefix"
if [ -n "${USER:-}" ] && [ -d "$P/drive_c/users/$USER" ] && [ ! -L "$P/drive_c/users/$USER" ]; then
  U="$USER"
else
  U="$(basename "$(find "$P/drive_c/users" -mindepth 1 -maxdepth 1 -type d ! -name Public ! -name Default ! -name 'All Users' | head -1)")"
fi
echo "${SE_EXE#$WINEPREFIX/drive_c/}" > "$APP/Contents/Resources/edge-path.txt"
rm -f "$P/.se-ready" "$P/.se-config-state" "$P/winetricks.log"
rm -f "$P/drive_c/users/$U/AppData/Roaming/Siemens/Solid Edge/Version 226/Customization/"*/*-LayoutCustom.xml \
      "$P/drive_c/users/$U/AppData/Roaming/Siemens/Solid Edge/Version 226/KeyshotProcesses.txt" 2>/dev/null || true
rm -rf "$P/drive_c/users/$U/AppData/Local/Temp/"* \
       "$P/drive_c/users/$U/Temp/"* \
       "$P/drive_c/windows/temp/"* \
       "$P/drive_c/windows/Installer/"*.tmp \
       "$P/drive_c/windows/Logs/"* \
       "$P/drive_c/ProgramData/Package Cache" \
       "$P/drive_c/users/$U/AppData/Local/CrashDumps/Luxion" \
       "$P/drive_c/users/$U/AppData/Roaming/Siemens/Solid Edge/Version 226/SEPDFScratch" \
       "$P/dosdevices" \
       "$P/drive_c/shaders" "$P/drive_c/secapture" "$P/drive_c/setrace"
find "$P/drive_c/users" -mindepth 1 -maxdepth 2 -type l -delete
find "$P/drive_c" -iname '*.log' -path '*Temp*' -delete 2>/dev/null || true

step "Strip personal data (username, hostname, recent files lists, Mac paths, browser profiles)"
python3 -I "$SE_ROOT/app/anonymize-prefix.py" "$P" "$U" user \
  || { echo "Aborted: personal data in prefix (see above) - extend app/anonymize-prefix.py." >&2; exit 1; }
echo "user" > "$APP/Contents/Resources/prefix-user.txt"

# Write size sidecars (avoids full source traversal on mounted DMGs during first launch) and build ID last.
du -sk "$CONTENT/MetalSharp-Wine-x86_64.app" | cut -f1 > "$CONTENT/MetalSharp-Wine-x86_64.app.size-kb"
du -sk "$CONTENT/prefix" | cut -f1 > "$CONTENT/prefix.size-kb"
echo "$BUILD_ID" > "$APP/Contents/Resources/build-id.txt"
echo "$BUILD_ID" > "$CONTENT/build-id.txt"

if [ "$APP_ONLY" = 1 ]; then
  TARGET="${SE_APP_DIR:-/Applications}"; [ -w "$TARGET" ] || { TARGET="$HOME/Applications"; mkdir -p "$TARGET"; }
  step "Move app to $TARGET"
  if [ -f "$TARGET/$APP_NAME.app/Contents/Resources/content/prefix/.se-ready" ]; then
    BACKUP="$TARGET/$APP_NAME.backup-$(date +%Y%m%d-%H%M%S).app"
    mv "$TARGET/$APP_NAME.app" "$BACKUP"
    echo "    Note: preserved previous Portable app (and its Windows drive) at: $BACKUP"
  else
    rm -rf "$TARGET/$APP_NAME.app"
  fi
  mv "$APP" "$TARGET/"
  rm -rf "$SE_ROOT/build"
  step "Done: $TARGET/$APP_NAME.app (content in $CONTENT - first launch will adopt it)"
  exit 0
fi

step "Symlink to /Applications"
ln -s /Applications "$STAGE/Applications"
cat > "$STAGE/Read Me - Keep DMG Mounted on First Launch.txt" <<'TXT'
Solid Edge 2026 for Mac

1. Drag "Solid Edge 2026" into the "Applications" folder.
2. KEEP THIS DMG MOUNTED and launch Solid Edge from "Applications"
   (on the very first launch: right-click the app -> "Open").
3. On first launch, choose "Installed" or "Portable". Solid Edge will then copy
   the Windows environment (~17 GB) and MetalSharp Wine 17.0 (~4.7 GB) from this
   DMG - this takes a few minutes, and a window will show progress.
4. Once Solid Edge is running, you can eject the DMG.

Prerequisite: Rosetta 2 (in Terminal: softwareupdate --install-rosetta).
TXT

step "Build DMG ($FORMAT) - takes a while"
mkdir -p "$DIST"
rm -f "$DMG"
hdiutil create -volname "$APP_NAME" -srcfolder "$STAGE" -fs APFS -format "$FORMAT" -ov "$DMG"
rm -rf "$SE_ROOT/build"

step "Done: $DMG ($(du -h "$DMG" | cut -f1))"
