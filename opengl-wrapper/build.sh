#!/usr/bin/env bash
# Builds the opengl32 wrapper (PFD_DRAW_TO_BITMAP emulation) with mingw-w64 and places it together with the
# renamed Mesa opengl32 (mesaogl32.dll) into an output directory.
#   ./build.sh [<mesa-dir>]         Default: ../runtime/mesa-22.0.3-p
# Prerequisite: brew install mingw-w64   (provides x86_64-w64-mingw32-gcc)
set -euo pipefail

HIER="$(cd "$(dirname "$0")" && pwd)"
if [ -n "${1:-}" ]; then
  MESA="$1"
elif [ -d "$HIER/../runtime/mesa-22.0.3-p" ]; then
  MESA="$HIER/../runtime/mesa-22.0.3-p"
else
  MESA="$HIER/../runtime/mesa-22.0.3"
fi
AUS="$HIER/out"
CC="${CC:-x86_64-w64-mingw32-gcc}"
NIEDRIG="$HOME/.claude/tools/niedrig.sh"
[ -x "$NIEDRIG" ] || NIEDRIG=""

command -v "$CC" >/dev/null || { echo "$CC missing – first run: brew install mingw-w64" >&2; exit 1; }
[ -f "$MESA/x64/opengl32.dll" ] || { echo "Mesa-opengl32 missing: $MESA/x64/opengl32.dll" >&2; exit 1; }

mkdir -p "$AUS"
ALT_GL=""
for cand in \
  "$HIER/../runtime/MetalSharp-Wine-x86_64.app/Contents/lib/winemetalgl/x86_64-windows/opengl32.dll" \
  "$HIER/../runtime/winemetalgl-${SE_WMGL_VER:-4.9.1}/winemetalgl-${SE_WMGL_VER:-4.9.1}-x86_64/module/x86_64-windows/opengl32.dll" \
  "$HIER"/../runtime/winemetalgl-*/winemetalgl-*-x86_64/module/x86_64-windows/opengl32.dll; do
  [ -f "$cand" ] && { ALT_GL="$cand"; break; }
done
python3 -I "$HIER/gen-def.py" "$MESA/x64/opengl32.dll" "$AUS/opengl32.def" "$ALT_GL"
$NIEDRIG "$CC" -O2 -Wall -Wextra -Wno-unused-parameter -Wno-cast-function-type -Wno-missing-field-initializers -shared \
  -o "$AUS/opengl32.dll" "$HIER/memdc_gl.c" "$AUS/opengl32.def" -I"$HIER" \
  -lgdi32 -luser32 -static-libgcc
cp "$MESA/x64/opengl32.dll" "$AUS/mesaogl32.dll"
# Test program (tests/run-memdc-test.sh)
$NIEDRIG "$CC" -O2 -Wall -Wno-missing-field-initializers -o "$AUS/memdc_test.exe" "$HIER/tests/memdc_test.c" \
  -lopengl32 -lgdi32 -static-libgcc

echo "Done: $AUS/opengl32.dll + $AUS/mesaogl32.dll"
echo "Deploy (next to Edge.exe, in addition to libgallium_wgl.dll/libglapi.dll):"
echo "  cp \"$AUS/opengl32.dll\" \"$AUS/mesaogl32.dll\" \"<Program-dir>/\""
