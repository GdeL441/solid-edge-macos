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
  # If $A/wine was signed (e.g. MetalSharp Wine), adding Info.plist invalidates its embedded signature unless
  # re-signed ad-hoc with its original entitlements preserved.
  if [ -f "$A/wine" ] && codesign -dv "$A/wine" >/dev/null 2>&1; then
    ENT_TMP="$(mktemp /tmp/wine-ent.XXXXXX)"
    if codesign -d --entitlements :- "$A/wine" > "$ENT_TMP" 2>/dev/null && [ -s "$ENT_TMP" ]; then
      codesign --force --sign - --entitlements "$ENT_TMP" "$A/wine" >/dev/null 2>&1
    else
      codesign --force --sign - "$A/wine" >/dev/null 2>&1
    fi
    rm -f "$ENT_TMP"
  fi
