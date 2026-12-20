#!/usr/bin/env bash
# Sets up window capture and input: builds (if needed) secapture-v2.dll + secapture-inject.exe
# and copies both to C:\secapture in the prefix. With "--inject", loads the DLL into running Edge.exe.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
source "$HERE/../../env.sh"
DLL=secapture-v2.dll
if [ ! -f "$HERE/$DLL" ] || [ "$HERE/secapture.c" -nt "$HERE/$DLL" ] || [ "$HERE/secapture-inject.c" -nt "$HERE/secapture-inject.exe" ]; then
  "$HERE/build.sh"
fi
DEST="$WINEPREFIX/drive_c/secapture"
mkdir -p "$DEST"
cp "$HERE/secapture-inject.exe" "$DEST/"
cp "$HERE/$DLL" "$DEST/" 2>/dev/null || echo "Note: $DLL in use, keeping existing copy."
echo "installed to $DEST"
if [ "${1:-}" = "--inject" ]; then
  "$WINE" 'C:\secapture\secapture-inject.exe' </dev/null 2>/dev/null
fi
