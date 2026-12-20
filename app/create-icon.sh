#!/usr/bin/env bash
# Generates AppIcon.icns from the application icon of the installed Edge.exe.
# The Siemens icon is not stored in the repo; it is extracted locally during each build.
#   app/create-icon.sh <Edge.exe> <target.icns>
set -euo pipefail
EXE="$1"; TARGET="$2"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT

GROUP="$(7z l "$EXE" | awk '/\.rsrc\/GROUP_ICON\// {print $NF}' | sort -t/ -k3 -n | head -1)"
[ -n "$GROUP" ] || { echo "No icon found in $EXE" >&2; exit 1; }
7z e -y -o"$T" "$EXE" "$GROUP" '.rsrc/ICON/*' >/dev/null

ID="$(python3 -I - "$T/$(basename "$GROUP")" <<'PY'
import struct, sys
d = open(sys.argv[1], "rb").read()
n = struct.unpack_from("<H", d, 4)[0]
best = None
for i in range(n):
    w, h, _, _, _, bits, size, rid = struct.unpack_from("<BBBBHHIH", d, 6 + 14 * i)
    w = w or 256
    if best is None or (w, bits) > best[0]:
        best = ((w, bits), rid)
print(best[1])
PY
)"
SRC="$T/$ID"; [ -f "$SRC" ] || SRC="$T/$ID.ico"
file -b "$SRC" | grep -q PNG || { echo "Icon $ID is not a PNG" >&2; exit 1; }

SET="$T/AppIcon.iconset"; mkdir -p "$SET"
for sz in 16 32 128 256; do
  sips -z "$sz" "$sz" "$SRC" --out "$SET/icon_${sz}x${sz}.png" >/dev/null
  d=$((sz * 2)); [ "$d" -le 256 ] && sips -z "$d" "$d" "$SRC" --out "$SET/icon_${sz}x${sz}@2x.png" >/dev/null
done
cp "$SRC" "$SET/icon_256x256.png"
iconutil -c icns "$SET" -o "$TARGET"
echo "App icon: $TARGET"
