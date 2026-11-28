#!/usr/bin/env bash
# Sets up window capture and input: builds (if needed) secapture-v2.dll + secapture-inject.exe and copies both to
# C:\secapture in the prefix. With "--inject", the DLL is immediately loaded into the running Edge.exe.
#
# Wine Staging 11.18 does not evaluate AppInit_DLLs (kernel32 only has the stub LoadAppInitDlls, user32 never reads
# the registry value). Therefore secapture-inject.exe loads the DLL via CreateRemoteThread + LoadLibraryW - without
# restart, once per Solid Edge session. The MCP tool "fenster_bild" does this automatically if the DLL does not respond yet.
set -euo pipefail
HIER="$(cd "$(dirname "$0")" && pwd)"
source "$HIER/../../env.sh"
DLL=secapture-v2.dll   # protocol version as in secapture.c
if [ ! -f "$HIER/$DLL" ] || [ "$HIER/secapture.c" -nt "$HIER/$DLL" ] || [ "$HIER/secapture-inject.c" -nt "$HIER/secapture-inject.exe" ]; then
  "$HIER/build.sh"
fi
ZIEL="$WINEPREFIX/drive_c/secapture"
mkdir -p "$ZIEL"
cp "$HIER/secapture-inject.exe" "$ZIEL/"
# The DLL is locked while loaded in Edge.exe - keep the existing one in that case.
cp "$HIER/$DLL" "$ZIEL/" 2>/dev/null || echo "Note: $DLL in use, keeping existing copy."
echo "installed to $ZIEL"
if [ "${1:-}" = "--inject" ]; then
  "$WINE" 'C:\secapture\secapture-inject.exe' </dev/null 2>/dev/null
fi
