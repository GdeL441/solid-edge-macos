#!/usr/bin/env bash
# Builds dwrite.dll for KeyShot (letters: docs/keyshot-fonts.md, resizing: docs/keyshot-window.md) with mingw-w64.
#   ./build.sh
# Prerequisite: brew install mingw-w64   (provides x86_64-w64-mingw32-gcc)
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
CC_BIN="${CC:-x86_64-w64-mingw32-gcc}"
command -v "$CC_BIN" >/dev/null 2>&1 || { echo "$CC_BIN missing - first run: brew install mingw-w64" >&2; exit 1; }

mkdir -p "$HERE/out"
"$CC_BIN" -O2 -s -Wall -Wextra -Wno-cast-function-type -shared -o "$HERE/out/dwrite.dll" "$HERE/dwrite.c" -static-libgcc
echo "Done: $HERE/out/dwrite.dll"
