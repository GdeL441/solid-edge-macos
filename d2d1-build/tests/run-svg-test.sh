#!/usr/bin/env bash
# Draws a small SVG icon strip with out/d2d1.dll and checks pictures, clip paths and gradients (patch 0009).
#   ./d2d1-build/build.sh && ./d2d1-build/tests/run-svg-test.sh
# Uses the prefix from env.sh; does not touch Solid Edge (separate process, separate test directory).
set -euo pipefail
HERE="$(cd "$(dirname "$0")/.." && pwd)"
source "$HERE/../env.sh"
TEST_DIR="$HERE/out/test"
mkdir -p "$TEST_DIR"
cp "$HERE/out/d2d1.dll" "$TEST_DIR/"
x86_64-w64-mingw32-gcc -O2 -o "$TEST_DIR/svg_pictures.exe" "$HERE/tests/svg_pictures.c" -ld2d1 -lole32 -luuid
cd "$TEST_DIR"
WINEDLLOVERRIDES="d2d1=n,b" WINEDEBUG=-all "$WINE" svg_pictures.exe </dev/null
