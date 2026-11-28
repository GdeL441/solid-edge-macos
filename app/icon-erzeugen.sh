#!/usr/bin/env bash
# Generates the app icon (AppIcon.icns) from the application icon of the installed Edge.exe.
# The Siemens icon is not shipped in the repo; instead it is read locally from the user's installation on each build.
#   app/icon-erzeugen.sh <Edge.exe> <target.icns>
set -euo pipefail
EXE="$1"; ZIEL="$2"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT

# First icon group = application icon (this is also what Windows Explorer displays).
GRUPPE="$(7z l "$EXE" | awk '/\.rsrc\/GROUP_ICON\// {print $NF}' | sort -t/ -k3 -n | head -1)"
[ -n "$GRUPPE" ] || { echo "No icon found in $EXE" >&2; exit 1; }
7z e -y -o"$T" "$EXE" "$GRUPPE" '.rsrc/ICON/*' >/dev/null

# Read GRPICONDIR and pick the largest entry (width 0 = 256 px).
ID="$(python3 -I - "$T/$(basename "$GRUPPE")" <<'PY'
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
QUELLE="$T/$ID"; [ -f "$QUELLE" ] || QUELLE="$T/$ID.ico"
file -b "$QUELLE" | grep -q PNG || { echo "Icon $ID is not a PNG" >&2; exit 1; }

SET="$T/AppIcon.iconset"; mkdir -p "$SET"
for g in 16 32 128 256; do
  sips -z "$g" "$g" "$QUELLE" --out "$SET/icon_${g}x${g}.png" >/dev/null
  d=$((g * 2)); [ "$d" -le 256 ] && sips -z "$d" "$d" "$QUELLE" --out "$SET/icon_${g}x${g}@2x.png" >/dev/null
done
cp "$QUELLE" "$SET/icon_256x256.png"
iconutil -c icns "$SET" -o "$ZIEL"
echo "App icon: $ZIEL"
