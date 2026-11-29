#!/usr/bin/env bash
# Installs the WineMetalGL 4.1.0 Wine module (OpenGL 1.0–4.6 -> Apple Metal) into Wine Staging
# without replacing any existing Wine binaries.
# Downloads and verifies SHA256 into downloads/ and extracts into runtime/winemetalgl-4.1.0/.
set -euo pipefail
SE_ROOT="$(cd "$(dirname "$0")" && pwd)"
source "$SE_ROOT/env.sh"

WMGL_VER="${SE_WMGL_VER:-4.1.0}"
WMGL_URL="https://github.com/metalsharp/WineMetalGL/releases/download/winemetalgl-${WMGL_VER}"
WMGL_NAME="winemetalgl-${WMGL_VER}-x86_64"
TAR="$SE_ROOT/downloads/${WMGL_NAME}.tar.gz"
SUM="$SE_ROOT/downloads/winemetalgl-${WMGL_VER}-SHA256SUMS.txt"
EXT="$SE_ROOT/runtime/winemetalgl-${WMGL_VER}"
MOD="$EXT/$WMGL_NAME/module"
WINE_LIB="$(cd "$WINE_BIN/.." && pwd)/lib/wine"

if [ ! -f "$MOD/x86_64-unix/libwinemetalgl.dylib" ]; then
  mkdir -p "$SE_ROOT/downloads" "$EXT"
  [ -s "$SUM" ] || curl -fsSL -o "$SUM" "$WMGL_URL/SHA256SUMS.txt"
  [ -s "$TAR" ] || curl -fL --retry 3 -o "$TAR.part" "$WMGL_URL/${WMGL_NAME}.tar.gz" && [ -f "$TAR.part" ] && mv "$TAR.part" "$TAR" || true
  expected="$(awk -v f="${WMGL_NAME}.tar.gz" '$2 == f { print $1 }' "$SUM")"
  actual="$(shasum -a 256 "$TAR" | awk '{ print $1 }')"
  [ -n "$expected" ] && [ "$expected" = "$actual" ] || { echo "Checksum mismatch for $TAR" >&2; exit 1; }
  tar -xzf "$TAR" -C "$EXT"
fi

[ -d "$WINE_LIB/x86_64-unix" ] || { echo "Unexpected Wine lib directory: $WINE_LIB" >&2; exit 1; }

cp -f "$MOD/x86_64-windows/winemetalgl.dll" "$WINE_LIB/x86_64-windows/winemetalgl.dll"
[ -d "$WINE_LIB/i386-windows" ] && [ -f "$MOD/i386-windows/winemetalgl.dll" ] && \
  cp -f "$MOD/i386-windows/winemetalgl.dll" "$WINE_LIB/i386-windows/winemetalgl.dll" || true
cp -f "$MOD/x86_64-unix/winemetalgl.so" "$WINE_LIB/x86_64-unix/winemetalgl.so"
cp -f "$MOD/x86_64-unix/libwinemetalgl.dylib" "$WINE_LIB/x86_64-unix/libwinemetalgl.dylib"
[ -f "$MOD/x86_64-unix/x87sidecar" ] && cp -f "$MOD/x86_64-unix/x87sidecar" "$WINE_LIB/x86_64-unix/x87sidecar" || true

for f in "$WINE_LIB/x86_64-unix/winemetalgl.so" "$WINE_LIB/x86_64-unix/libwinemetalgl.dylib" "$WINE_LIB/x86_64-unix/x87sidecar"; do
  [ -e "$f" ] || continue
  xattr -d com.apple.quarantine "$f" 2>/dev/null || true
  codesign --verify "$f" 2>/dev/null || codesign -f -s - "$f" >/dev/null
done

# Ensure the builtin winemetalgl.dll is also present in system32 if an alternate loader does not search Wine's lib dir directly
cp -f "$MOD/x86_64-windows/winemetalgl.dll" "$WINEPREFIX/drive_c/windows/system32/winemetalgl.dll"

echo "WineMetalGL $WMGL_VER installed into Wine Staging ($WINE_LIB)."
