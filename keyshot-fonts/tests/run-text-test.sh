#!/usr/bin/env bash
# Draws a line of text the way KeyShot does and measures how far each letter is from its place, without and with our
# dwrite.dll. Without it the test has to fail (limit 0.75 px), with it it has to pass.
#   ./build.sh && ./tests/run-text-test.sh
# Uses the prefix from env.sh; does not touch Solid Edge or KeyShot (separate process, separate test directory).
set -uo pipefail
HERE="$(cd "$(dirname "$0")/.." && pwd)"
source "$HERE/../env.sh"
export LC_ALL=en_GB.UTF-8
TEXT="File Edit Render Tools Lighting Camera Workspaces CPU Usage"
FONT='C:\windows\Fonts\segoeui.ttf'
mkdir -p "$HERE/out/plain" "$HERE/out/fix"
x86_64-w64-mingw32-gcc -O2 -Wall -o "$HERE/out/plain/text_test.exe" "$HERE/tests/text_test.c" -ldwrite -static-libgcc || exit 1
cp "$HERE/out/plain/text_test.exe" "$HERE/out/dwrite.dll" "$HERE/out/fix/"
run() { (cd "$HERE/out/$1" && WINEDLLOVERRIDES="dwrite=n,b" WINEDEBUG=-all "$WINE" text_test.exe "$FONT" "$TEXT" 9 2.5 0.75 text.pgm </dev/null); }
rc=0
echo "Without the fix (expected: FAIL)"; run plain && rc=1
echo "With the fix (expected: PASS)"; run fix || rc=1
[ "$rc" = 0 ] && echo "Test passed." || echo "Test FAILED."
exit $rc
