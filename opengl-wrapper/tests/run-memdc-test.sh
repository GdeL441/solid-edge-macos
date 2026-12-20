#!/usr/bin/env bash
# Runs memdc_test.exe under MetalSharp Wine 17.0 / WineMetalGL 4.9.1:
# once with the opengl32 wrapper, once (as a control) with raw WineMetalGL opengl32.dll.
#   ./run-memdc-test.sh
# Uses the prefix from env.sh; does not touch Solid Edge (separate process, separate test directory).
set -uo pipefail
HERE="$(cd "$(dirname "$0")/.." && pwd)"
source "$HERE/../env.sh"
WMGL_OPENGL="$SE_ROOT/runtime/MetalSharp-Wine-x86_64.app/Contents/lib/winemetalgl/x86_64-windows/opengl32.dll"
TEST_DIR="$HERE/out/test"

for variant in with-wrapper raw-winemetalgl; do
  rm -rf "$TEST_DIR" && mkdir -p "$TEST_DIR"
  cp "$HERE/out/memdc_test.exe" "$TEST_DIR/"
  if [ "$variant" = "with-wrapper" ]; then
    cp "$HERE/out/opengl32.dll" "$HERE/out/wmgl_opengl32.dll" "$TEST_DIR/"
  else
    cp "$WMGL_OPENGL" "$TEST_DIR/opengl32.dll"
  fi
  echo "===== $variant (winemetalgl) ====="
  ( cd "$TEST_DIR" && MEMDC_GL_DEBUG=1 WINEDLLOVERRIDES="opengl32=n,b;winemetalgl=b" \
      WINEDEBUG="-all,err+module" "$WINE" memdc_test.exe </dev/null 2>&1 )
done
