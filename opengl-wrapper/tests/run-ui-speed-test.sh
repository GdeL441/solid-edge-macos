#!/usr/bin/env bash
# Checks the registry snapshots and the replacement for ole32's menu hooks (ui_speed.h) against the plain Windows calls.
#   ./tests/run-ui-speed-test.sh
# Uses the prefix from env.sh; does not touch Solid Edge (separate process, its own temporary registry key).
set -uo pipefail
HERE="$(cd "$(dirname "$0")/.." && pwd)"
source "$HERE/../env.sh"
mkdir -p "$HERE/out"
x86_64-w64-mingw32-gcc -O2 -Wall -o "$HERE/out/ui_speed_test.exe" "$HERE/tests/ui_speed_test.c" -lole32 -luser32 -ladvapi32 || exit 1
cd "$HERE/out"
WINEDEBUG=-all "$WINE" ui_speed_test.exe </dev/null
