#!/usr/bin/env bash
# Checks that the start page's browser can be started early (ui_web.h) and compares the times.
#   ./tests/run-ui-web-test.sh
# Uses the prefix from env.sh and Solid Edge's own page; close Solid Edge first. Shows a window for a few seconds each time.
set -uo pipefail
HERE="$(cd "$(dirname "$0")/.." && pwd)"
source "$HERE/../env.sh"
DIR="$HERE/out/web"
PROGRAM="$(dirname "$SE_EXE")"
mkdir -p "$DIR"
cp -f "$PROGRAM/WebView2Loader.dll" "$DIR/"
x86_64-w64-mingw32-gcc -O2 -Wall -Wno-unused-function -o "$DIR/Edge.exe" "$HERE/tests/ui_web_test.c" \
  -luser32 -lole32 -ladvapi32 -lshell32 || exit 1
PAGE="file:///C:/Program%20Files/Siemens/Solid%20Edge%202026/Program/ResDLLs/0009/HTMLDLGS/StartPageNew.html"
cd "$DIR"
rc=0
echo "== not early"; MEMDC_GL_WEB_EARLY=0 WINEDEBUG=-all "$WINE" Edge.exe "$PAGE" 3000 6000 </dev/null || rc=1
echo "== early";     WINEDEBUG=-all "$WINE" Edge.exe "$PAGE" 3000 7000 </dev/null || rc=1
exit $rc
