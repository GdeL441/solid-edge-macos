#!/usr/bin/env bash
# Speed of OpenGL drawing into a Draft-sized bitmap, with the wrapper's two fast transfers on and off.
#   ./build.sh && ./tests/run-memdc-speed.sh
# Uses the prefix from env.sh; does not touch Solid Edge (separate process, separate test directory).
set -uo pipefail
HERE="$(cd "$(dirname "$0")/.." && pwd)"
source "$HERE/../env.sh"
TEST_DIR="$HERE/out/speed"
mkdir -p "$TEST_DIR"
cp "$HERE/out/memdc_speed.exe" "$HERE/out/opengl32.dll" "$HERE/out/wmgl_opengl32.dll" "$TEST_DIR/"

run() { # label, MEMDC_GL_TEX_SEED, MEMDC_GL_PBO_READ
  printf '%-34s ' "$1"
  ( cd "$TEST_DIR" && MEMDC_GL_DEBUG=0 MEMDC_GL_TEX_SEED="$2" MEMDC_GL_PBO_READ="$3" \
      WINEDLLOVERRIDES="opengl32=n,b;winemetalgl=b" WINEDEBUG=-all "$WINE" memdc_speed.exe </dev/null 2>&1 )
}
run "old upload, old readback"      0 0
run "texture upload, old readback"  1 0
run "old upload, buffer readback"   0 1
run "both (default)"                1 1
