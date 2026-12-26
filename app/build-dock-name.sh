#!/usr/bin/env bash
# Builds app/out/dock-name.dylib (the names of Solid Edge and KeyShot in the Dock, see dock-name.c).
# Does nothing when it is up to date. Needs clang from Apple's Command Line Tools, which Homebrew installs.
set -euo pipefail
cd "$(dirname "$0")"
OUT=out/dock-name.dylib
[ "$OUT" -nt dock-name.c ] && exit 0
command -v clang >/dev/null 2>&1 || { echo "clang missing - the Dock will show \"wine\" (xcode-select --install)" >&2; exit 1; }
mkdir -p out
# Wine is x86_64; arm64 is there because macOS refuses to start a program when an inserted library lacks its architecture.
clang -arch x86_64 -arch arm64 -mmacosx-version-min=15.0 -O2 -Wall -Wextra -dynamiclib -o "$OUT.tmp" dock-name.c
mv -f "$OUT.tmp" "$OUT"
