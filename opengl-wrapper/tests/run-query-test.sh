#!/usr/bin/env bash
# Checks and times the wrapper's own answer for the bound vertex buffer (MEMDC_GL_QUERY_CACHE), with it and without.
#   ./build.sh && ./tests/run-query-test.sh
# Uses the prefix from env.sh; does not touch Solid Edge (separate process, separate test directory).
set -uo pipefail
HERE="$(cd "$(dirname "$0")/.." && pwd)"
source "$HERE/../env.sh"
TEST_DIR="$HERE/out/query"
mkdir -p "$TEST_DIR"
cp "$HERE/out/opengl32.dll" "$HERE/out/wmgl_opengl32.dll" "$TEST_DIR/"
x86_64-w64-mingw32-gcc -O2 -Wall -o "$TEST_DIR/query_test.exe" "$HERE/tests/query_test.c" -lgdi32 -luser32 || exit 1
cd "$TEST_DIR"
rc=0
for on in 1 0; do
  echo "MEMDC_GL_QUERY_CACHE=$on"
  MEMDC_GL_QUERY_CACHE=$on WINEDLLOVERRIDES="opengl32=n,b;winemetalgl=b" WINEDEBUG=-all "$WINE" query_test.exe </dev/null || rc=1
done
exit $rc
