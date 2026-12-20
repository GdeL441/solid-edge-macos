#!/usr/bin/env bash
# Generates AppIcon.icns from the application icon of the installed Edge.exe.
# The Siemens icon is not stored in the repo; it is extracted locally during each build.
#   app/create-icon.sh <Edge.exe> <target.icns>
set -euo pipefail
EXE="$1"; TARGET="$2"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT

python3 -I - "$EXE" "$T/icon.png" <<'PY'
import struct, sys

data = open(sys.argv[1], "rb").read()
if data[:2] != b"MZ":
    sys.exit("Not a valid PE executable")
pe = struct.unpack_from("<I", data, 0x3C)[0]
if data[pe : pe + 4] != b"PE\0\0":
    sys.exit("Missing PE signature")
nsect = struct.unpack_from("<H", data, pe + 6)[0]
opthdr = struct.unpack_from("<H", data, pe + 20)[0]
sect_off = pe + 24 + opthdr

rsrc = None
for i in range(nsect):
    off = sect_off + i * 40
    name = data[off : off + 8].rstrip(b"\0")
    if name == b".rsrc":
        vsize, vaddr, rsize, roff = struct.unpack_from("<IIII", data, off + 8)
        rsrc = (vaddr, roff)
        break
if not rsrc:
    sys.exit("No .rsrc section found")
rsrc_va, rsrc_off = rsrc

def parse_dir(rel_off):
    nn, ni = struct.unpack_from("<HH", data, rsrc_off + rel_off + 12)
    out = []
    for i in range(nn + ni):
        eid, eoff = struct.unpack_from("<II", data, rsrc_off + rel_off + 16 + i * 8)
        out.append((eid, eoff))
    return out

def get_leaf(eoff):
    if eoff & 0x80000000:
        sub = parse_dir(eoff & 0x7FFFFFFF)
        if not sub:
            sys.exit("Empty resource directory")
        return get_leaf(sub[0][1])
    rva, size = struct.unpack_from("<II", data, rsrc_off + eoff)
    foff = rsrc_off + (rva - rsrc_va)
    return data[foff : foff + size]

root = dict(parse_dir(0))
if 14 not in root or 3 not in root:
    sys.exit("No GROUP_ICON / ICON resources found")
groups = parse_dir(root[14] & 0x7FFFFFFF)
icons = dict(parse_dir(root[3] & 0x7FFFFFFF))
if not groups:
    sys.exit("No icon group found")

_, goff = sorted(groups, key=lambda x: x[0])[0]
gdata = get_leaf(goff)
count = struct.unpack_from("<H", gdata, 4)[0]
best = None
for i in range(count):
    w, h, _, _, _, bits, size, rid = struct.unpack_from("<BBBBHHIH", gdata, 6 + 14 * i)
    w = w or 256
    if best is None or (w, bits) > best[0]:
        best = ((w, bits), rid)
if not best or best[1] not in icons:
    sys.exit("Best icon resource missing")
ico = get_leaf(icons[best[1]])
if ico[:8] != b"\x89PNG\r\n\x1a\n":
    sys.exit(f"Icon {best[1]} is not a PNG")
with open(sys.argv[2], "wb") as f:
    f.write(ico)
PY
SRC="$T/icon.png"

SET="$T/AppIcon.iconset"; mkdir -p "$SET"
for sz in 16 32 128 256; do
  sips -z "$sz" "$sz" "$SRC" --out "$SET/icon_${sz}x${sz}.png" >/dev/null
  d=$((sz * 2)); [ "$d" -le 256 ] && sips -z "$d" "$d" "$SRC" --out "$SET/icon_${sz}x${sz}@2x.png" >/dev/null
done
cp "$SRC" "$SET/icon_256x256.png"
iconutil -c icns "$SET" -o "$TARGET"
echo "App icon: $TARGET"
