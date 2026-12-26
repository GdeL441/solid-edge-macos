#!/usr/bin/env bash
# Puts copies of Wine's loader named "Solid Edge 2026" and "KeyShot" next to it, for the names in the Dock (see dock-name.c).
# Usage: loader-names.sh <MetalSharp-Wine-x86_64.app>. Copies that equal the loader stay as they are.
# Real copies, not links: the loader follows links to its own file and macOS would show "wine" again.
set -euo pipefail
DIR="$1/Contents/lib/wine/x86_64-unix"
[ -x "$DIR/wine" ] || { echo "$DIR/wine is missing" >&2; exit 1; }
for name in "Solid Edge 2026" "KeyShot"; do
  [ -x "$DIR/$name" ] && [ ! -L "$DIR/$name" ] && cmp -s "$DIR/wine" "$DIR/$name" && continue
  tmp="$DIR/.$name.$$"
  { cp -c "$DIR/wine" "$tmp" 2>/dev/null || cp "$DIR/wine" "$tmp"; } && mv -f "$tmp" "$DIR/$name" || { rm -f "$tmp"; exit 1; }
done
