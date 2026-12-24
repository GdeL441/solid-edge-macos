#!/usr/bin/env bash
# Checks the replacements for jengine.dll's idle work (ui_idle.h) against the plain Windows calls.
#   ./tests/run-ui-idle-test.sh
# Uses the prefix from env.sh; does not touch Solid Edge (separate process with windows of its own that stay hidden).
set -uo pipefail
HERE="$(cd "$(dirname "$0")/.." && pwd)"
source "$HERE/../env.sh"
mkdir -p "$HERE/out"
x86_64-w64-mingw32-gcc -O2 -Wall -o "$HERE/out/ui_idle_test.exe" "$HERE/tests/ui_idle_test.c" -luser32 || exit 1
x86_64-w64-mingw32-gcc -O2 -Wall -Wno-unused-function -o "$HERE/out/ui_trace_test.exe" "$HERE/tests/ui_trace_test.c" -luser32 -lgdi32 || exit 1
x86_64-w64-mingw32-gcc -O2 -Wall -Wno-unused-function -o "$HERE/out/ui_tools_test.exe" "$HERE/tests/ui_tools_test.c" -luser32 || exit 1
x86_64-w64-mingw32-gcc -O2 -Wall -Wno-unused-function -o "$HERE/out/ui_bar_test.exe" "$HERE/tests/ui_bar_test.c" -luser32 || exit 1
x86_64-w64-mingw32-gcc -O2 -Wall -o "$HERE/out/ui_hole_test.exe" "$HERE/tests/ui_hole_test.c" || exit 1
x86_64-w64-mingw32-gcc -O2 -Wall -o "$HERE/out/ui_echo_test.exe" "$HERE/tests/ui_echo_test.c" -luser32 -lgdi32 || exit 1
x86_64-w64-mingw32-gcc -O2 -Wall -Wno-unused-function -o "$HERE/out/ui_panel_test.exe" "$HERE/tests/ui_panel_test.c" -luser32 -lgdi32 || exit 1
x86_64-w64-mingw32-gcc -O2 -Wall -Wno-unused-function -o "$HERE/out/ui_post_test.exe" "$HERE/tests/ui_post_test.c" -luser32 -lgdi32 || exit 1
x86_64-w64-mingw32-gcc -O2 -Wall -Wno-unused-function -o "$HERE/out/ui_warm_test.exe" "$HERE/tests/ui_warm_test.c" -luser32 -lole32 -ladvapi32 || exit 1
x86_64-w64-mingw32-gcc -O2 -Wall -Wno-unused-function -o "$HERE/out/ui_ole_test.exe" "$HERE/tests/ui_ole_test.c" -luser32 -lole32 || exit 1
x86_64-w64-mingw32-gcc -O2 -Wall -Wno-unused-function -o "$HERE/out/ui_suggest_test.exe" "$HERE/tests/ui_suggest_test.c" -luser32 -lgdi32 -lole32 -luuid || exit 1
# -O0: GCC 13 crashes on macOS's calling convention in the same file as Windows functions (see ui_pad_mac.c)
x86_64-w64-mingw32-gcc -O2 -Wall -c -o "$HERE/out/ui_pad_mac.o" "$HERE/ui_pad_mac.c" || exit 1
x86_64-w64-mingw32-gcc -O0 -Wall -Wno-unused-function -o "$HERE/out/ui_pad_test.exe" "$HERE/tests/ui_pad_test.c" "$HERE/out/ui_pad_mac.o" -luser32 -lgdi32 || exit 1
cd "$HERE/out"
rc=0
WINEDEBUG=-all "$WINE" ui_idle_test.exe </dev/null || rc=1
WINEDEBUG=-all "$WINE" ui_trace_test.exe </dev/null 2>/dev/null || rc=1
WINEDEBUG=-all "$WINE" ui_tools_test.exe </dev/null || rc=1
WINEDEBUG=-all "$WINE" ui_bar_test.exe </dev/null || rc=1
WINEDEBUG=-all "$WINE" ui_echo_test.exe </dev/null || rc=1
WINEDEBUG=-all "$WINE" ui_panel_test.exe </dev/null || rc=1
WINEDEBUG=-all "$WINE" ui_post_test.exe </dev/null || rc=1
WINEDEBUG=-all "$WINE" ui_ole_test.exe </dev/null || rc=1
WINEDEBUG=-all "$WINE" ui_suggest_test.exe </dev/null || rc=1
WINEDEBUG=-all "$WINE" ui_pad_test.exe \
  "Z:$SE_ROOT/runtime/MetalSharp-Wine-x86_64.app/Contents/lib/wine/x86_64-unix/winemac.so" \
  'C:\Program Files\Siemens\Solid Edge 2026\Program\sheetvw.dvx' </dev/null || rc=1
WINEDEBUG=-all "$WINE" ui_hole_test.exe \
  "Z:$SE_ROOT/runtime/MetalSharp-Wine-x86_64.app/Contents/lib/wine/x86_64-unix/winemetalgl.so" </dev/null || rc=1
TIP='C:\Program Files\Siemens\Solid Edge 2026\Program\ResDLLs\0009\tooltips\commands_2bend_corner.html'
for how in cold warm; do WINEDEBUG=-all "$WINE" ui_warm_test.exe "$TIP" $how </dev/null || rc=1; done
exit $rc
