#!/usr/bin/env bash
# Builds the opengl32 wrapper (PFD_DRAW_TO_BITMAP emulation + Solid Edge fixes) with mingw-w64
# against MetalSharp Wine's WineMetalGL opengl32.dll (saved alongside as wmgl_opengl32.dll).
#   ./build.sh [<winemetalgl-opengl32.dll>]
# Prerequisite: brew install mingw-w64   (provides x86_64-w64-mingw32-gcc)
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
WMGL_OPENGL="${1:-$HERE/../runtime/MetalSharp-Wine-x86_64.app/Contents/lib/winemetalgl/x86_64-windows/opengl32.dll}"
OUT="$HERE/out"
CC_BIN="${CC:-x86_64-w64-mingw32-gcc}"
CC_CMD=("$CC_BIN")
if [ "${SE_NO_CCACHE:-0}" != "1" ] && command -v ccache >/dev/null 2>&1; then
  CC_CMD=(ccache "$CC_BIN")
fi

command -v "$CC_BIN" >/dev/null 2>&1 || { echo "$CC_BIN missing - first run: brew install mingw-w64" >&2; exit 1; }
[ -f "$WMGL_OPENGL" ] || { echo "WineMetalGL opengl32.dll missing: $WMGL_OPENGL" >&2; exit 1; }

mkdir -p "$OUT"
python3 -I "$HERE/gen-def.py" "$WMGL_OPENGL" "$OUT/opengl32.def"
cp -f "$WMGL_OPENGL" "$OUT/wmgl_opengl32.dll"

"${CC_CMD[@]}" -O2 -Wall -Wextra -Wno-unused-parameter -Wno-cast-function-type -Wno-missing-field-initializers -shared \
  -o "$OUT/opengl32.dll" "$HERE/memdc_gl.c" "$HERE/ui_pad_mac.c" "$OUT/opengl32.def" -I"$HERE" \
  -lgdi32 -luser32 -static-libgcc &
pid_dll=$!
# Test program (tests/run-memdc-test.sh)
"${CC_CMD[@]}" -O2 -Wall -Wno-missing-field-initializers -o "$OUT/memdc_test.exe" "$HERE/tests/memdc_test.c" \
  -lopengl32 -lgdi32 -static-libgcc &
pid_test=$!
# Speed test (tests/run-memdc-speed.sh); linked against the wrapper, whose wgl*PixelFormat exports it uses
"${CC_CMD[@]}" -O2 -Wall -Wno-missing-field-initializers -o "$OUT/memdc_speed.exe" "$HERE/tests/memdc_speed.c" \
  -lopengl32 -lgdi32 -static-libgcc &
pid_speed=$!

rc=0
wait "$pid_dll" || rc=1
wait "$pid_test" || rc=1
wait "$pid_speed" || rc=1
[ "$rc" = 0 ] || exit 1

echo "Done: $OUT/opengl32.dll + $OUT/wmgl_opengl32.dll"
