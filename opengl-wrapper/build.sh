#!/usr/bin/env bash
# Builds the opengl32 wrapper (PFD_DRAW_TO_BITMAP emulation + Solid Edge fixes) with mingw-w64
# against MetalSharp Wine's WineMetalGL opengl32.dll (saved alongside as wmgl_opengl32.dll).
#   ./build.sh [<winemetalgl-opengl32.dll>]
# Prerequisite: brew install mingw-w64   (provides x86_64-w64-mingw32-gcc)
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
WMGL_OPENGL="${1:-$HERE/../runtime/MetalSharp-Wine-x86_64.app/Contents/lib/winemetalgl/x86_64-windows/opengl32.dll}"
OUT="$HERE/out"
CC="${CC:-x86_64-w64-mingw32-gcc}"

command -v "$CC" >/dev/null || { echo "$CC missing - first run: brew install mingw-w64" >&2; exit 1; }
[ -f "$WMGL_OPENGL" ] || { echo "WineMetalGL opengl32.dll missing: $WMGL_OPENGL" >&2; exit 1; }

mkdir -p "$OUT"
python3 -I "$HERE/gen-def.py" "$WMGL_OPENGL" "$OUT/opengl32.def"
"$CC" -O2 -Wall -Wextra -Wno-unused-parameter -Wno-cast-function-type -Wno-missing-field-initializers -shared \
  -o "$OUT/opengl32.dll" "$HERE/memdc_gl.c" "$OUT/opengl32.def" -I"$HERE" \
  -lgdi32 -luser32 -static-libgcc
cp -f "$WMGL_OPENGL" "$OUT/wmgl_opengl32.dll"
# Test program (tests/run-memdc-test.sh)
"$CC" -O2 -Wall -Wno-missing-field-initializers -o "$OUT/memdc_test.exe" "$HERE/tests/memdc_test.c" \
  -lopengl32 -lgdi32 -static-libgcc
# Speed test (tests/run-memdc-speed.sh); linked against the wrapper, whose wgl*PixelFormat exports it uses
"$CC" -O2 -Wall -Wno-missing-field-initializers -o "$OUT/memdc_speed.exe" "$HERE/tests/memdc_speed.c" \
  -lopengl32 -lgdi32 -static-libgcc

echo "Done: $OUT/opengl32.dll + $OUT/wmgl_opengl32.dll"
