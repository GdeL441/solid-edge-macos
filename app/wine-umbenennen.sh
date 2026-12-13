#!/usr/bin/env bash
# Dock name "Solid Edge 2026" instead of "wine" or "x86_64-unix":
#   app/wine-umbenennen.sh <wine-dir> <Wine-Info.plist> [<AppIcon.icns>]
# Wine's ntdll always restarts itself as <dir of ntdll.so>/wine (realpath). macOS names the process after the
# folder containing this loader: "wine" without Info.plist, or the folder name with Info.plist. Therefore the real
# lib/wine/x86_64-unix folder is now named "Solid Edge 2026.app" (flat app bundle with Info.plist and icon); a symlink
# remains under the old name. Because the folder no longer ends in /x86_64-unix, Wine searches everything one level
# deeper (ntdll/unix/loader.c, init_paths: dll_dir = ntdll_dir): hence the symlinks x86_64-unix (to itself),
# x86_64-windows, i386-windows inside the bundle as well as lib/bin and lib/share. Idempotent (safe to run repeatedly).
set -euo pipefail
W="$1"; PLIST="$2"; ICON="${3:-}"
L="$W/lib/wine"; NAME="Solid Edge 2026.app"; A="$L/$NAME"
  if [ -d "$L/x86_64-unix" ] && [ ! -L "$L/x86_64-unix" ]; then
    rm -f "$L/x86_64-unix/Info.plist" "$L/x86_64-unix/AppIcon.icns"   # intermediate state (Info.plist in old folder)
    mv "$L/x86_64-unix" "$A"
    ln -s "$NAME" "$L/x86_64-unix"
  fi
  [ -d "$A" ] || { echo "wine-umbenennen: $A missing" >&2; exit 1; }
  [ -e "$A/x86_64-unix" ]    || ln -s . "$A/x86_64-unix"
  [ -e "$A/x86_64-windows" ] || ln -s ../x86_64-windows "$A/x86_64-windows"
  [ -e "$A/i386-windows" ] || { [ -d "$L/i386-windows" ] && ln -s ../i386-windows "$A/i386-windows"; } || true
  [ -e "$W/lib/bin" ]   || ln -s ../bin "$W/lib/bin"
  [ -e "$W/lib/share" ] || ln -s ../share "$W/lib/share"
  cmp -s "$PLIST" "$A/Info.plist" || cp "$PLIST" "$A/Info.plist"
  if [ -n "$ICON" ] && [ -f "$ICON" ]; then cmp -s "$ICON" "$A/AppIcon.icns" || cp "$ICON" "$A/AppIcon.icns"; fi
  # If $W is inside a .app/Contents (MetalSharp-Wine-x86_64.app/Contents), also update its outer Info.plist & icon
  # so macOS Dock / Cmd-Tab / menu bar show "Solid Edge 2026" instead of "MetalSharp Wine" or "wine".
  if [ -f "$W/Info.plist" ] && [ -d "$W/MacOS" ]; then
    rm -rf "$W/_CodeSignature"
    [ -e "$W/bin" ] || ln -s MacOS "$W/bin"
    if [ -n "$ICON" ] && [ -f "$ICON" ]; then
      mkdir -p "$W/Resources"
      cmp -s "$ICON" "$W/Resources/AppIcon.icns" || cp "$ICON" "$W/Resources/AppIcon.icns"
    fi
    /usr/libexec/PlistBuddy -c "Set :CFBundleName Solid Edge 2026" "$W/Info.plist" 2>/dev/null || true
    /usr/libexec/PlistBuddy -c "Set :CFBundleDisplayName Solid Edge 2026" "$W/Info.plist" 2>/dev/null || true
    /usr/libexec/PlistBuddy -c "Set :CFBundleIconFile AppIcon" "$W/Info.plist" 2>/dev/null || true
    /usr/libexec/PlistBuddy -c "Delete :CFBundleIconName" "$W/Info.plist" 2>/dev/null || true
    /usr/libexec/PlistBuddy -c "Set :LSUIElement 1" "$W/Info.plist" 2>/dev/null || \
      /usr/libexec/PlistBuddy -c "Add :LSUIElement string 1" "$W/Info.plist" 2>/dev/null || true
  fi
