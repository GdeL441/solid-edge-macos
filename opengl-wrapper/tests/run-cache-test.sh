#!/usr/bin/env bash
# Checks the wrapper's depth read-back cache and fast glDrawPixels against the expected result.
#   ./build.sh && ./tests/run-cache-test.sh
# Uses the prefix from env.sh; does not touch Solid Edge (separate process, separate test directory).
set -uo pipefail
HERE="$(cd "$(dirname "$0")/.." && pwd)"
source "$HERE/../env.sh"
TEST_DIR="$HERE/out/cache"
mkdir -p "$TEST_DIR"
cp "$HERE/out/opengl32.dll" "$HERE/out/wmgl_opengl32.dll" "$TEST_DIR/"
x86_64-w64-mingw32-gcc -O2 -Wall -o "$TEST_DIR/cache_test.exe" "$HERE/tests/cache_test.c" -lopengl32 -lgdi32 || exit 1
cd "$TEST_DIR"
WINEDLLOVERRIDES="opengl32=n,b;winemetalgl=b" WINEDEBUG=-all "$WINE" cache_test.exe </dev/null
