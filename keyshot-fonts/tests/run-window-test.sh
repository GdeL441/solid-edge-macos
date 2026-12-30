#!/usr/bin/env bash
# Checks that dwrite.dll gives KeyShot the right font name in every language and keeps the size of a window and
# that of the Mac window equal. Without our dwrite.dll, and with its switches off, the test has to fail; with it, it has to pass.
#   ./build.sh && ./tests/run-window-test.sh
# Uses the prefix from env.sh (or WINEPREFIX); does not touch Solid Edge or KeyShot (separate process and directory).
set -uo pipefail
HERE="$(cd "$(dirname "$0")/.." && pwd)"
source "$HERE/../env.sh"
mkdir -p "$HERE/out/window-plain" "$HERE/out/window-fix"
CC=x86_64-w64-mingw32-gcc
$CC -O2 -Wall -DFAKE_QT -shared -o "$HERE/out/window-plain/qwindows.dll" "$HERE/tests/window_test.c" -luser32 -static-libgcc || exit 1
$CC -O2 -Wall -Wno-incompatible-pointer-types -o "$HERE/out/window-plain/window_test.exe" "$HERE/tests/window_test.c" -luser32 -ladvapi32 -static-libgcc || exit 1
cp "$HERE/out/window-plain/"* "$HERE/out/dwrite.dll" "$HERE/out/window-fix/"
run() { (cd "$HERE/out/$1" && LC_ALL="$2" WINEDLLOVERRIDES="dwrite=n,b" WINEDEBUG=-all "$WINE" window_test.exe </dev/null); }
rc=0
echo "Without the fix (expected: WRONG)"; run window-plain en_GB.UTF-8 && rc=1
echo "Switched off (expected: WRONG)"; SE_KS_FONTNAME=0 SE_KS_WINDOW=0 run window-fix en_GB.UTF-8 && rc=1
for lang in en_GB nl_BE fr_BE en_US; do
  echo "With the fix, $lang (expected: ok)"; run window-fix "$lang.UTF-8" || rc=1
done
[ "$rc" = 0 ] && echo "Test passed." || echo "Test FAILED."
exit $rc
