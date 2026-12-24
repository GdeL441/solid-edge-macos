#!/usr/bin/env bash
# Checks the OpenGL thread (MEMDC_GL_THREAD, gl_thread.h): the same pictures with it and without, windows, contexts, exit.
#   ./build.sh && ./tests/run-gl-thread-test.sh
# Uses the prefix from env.sh; does not touch Solid Edge (separate process, separate test directory). Opens small windows.
set -uo pipefail
HERE="$(cd "$(dirname "$0")/.." && pwd)"
source "$HERE/../env.sh"
TEST_DIR="$HERE/out/gl-thread"
mkdir -p "$TEST_DIR"
cp "$HERE/out/opengl32.dll" "$HERE/out/wmgl_opengl32.dll" "$TEST_DIR/"
for t in gl_thread_test gl_thread_life_test; do
  x86_64-w64-mingw32-gcc -O2 -Wall -o "$TEST_DIR/$t.exe" "$HERE/tests/$t.c" -lgdi32 -luser32 || exit 1
done
cd "$TEST_DIR"
export WINEDLLOVERRIDES="opengl32=n,b;winemetalgl=b" WINEDEBUG=-all
rc=0
for on in 0 1; do
  MEMDC_GL_THREAD=$on "$WINE" gl_thread_test.exe opengl32.dll 300 2500 </dev/null >pictures$on.txt || rc=1
  grep "per frame" pictures$on.txt | sed "s/^/MEMDC_GL_THREAD=$on: /"
done
if diff <(grep -E '^[0-9]+ ' pictures0.txt | tr -d '\r') <(grep -E '^[0-9]+ ' pictures1.txt | tr -d '\r') >different.txt; then
  echo "300 pictures the same"
else
  echo "different pictures: $(grep -c '^>' different.txt)"; rc=1
fi
for part in windows threads memory names exit exit-busy exit-kept; do
  echo "$part"
  MEMDC_GL_THREAD=1 "$WINE" gl_thread_life_test.exe $part </dev/null || rc=1
done
echo "probe"
MEMDC_GL_THREAD=1 MEMDC_GL_THREAD_LOG=1 "$WINE" gl_thread_life_test.exe probe </dev/null >probe.txt 2>&1 || rc=1
grep -q ' queued ' probe.txt && echo "ok    the queue is used by the main thread" || { echo "FAIL  the queue is not used"; rc=1; }
exit $rc
