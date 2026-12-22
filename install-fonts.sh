#!/usr/bin/env bash
# Installs Microsoft Selawik (metric-compatible replacement for Segoe UI) into the Wine prefix,
# sets font substitutions so UI/dialogs never fall back to Wine's 1-bit bitmap fonts or Tahoma,
# and enables ClearType-style anti-aliasing.
set -euo pipefail
SE_ROOT="$(cd "$(dirname "$0")" && pwd)"
if [ -z "${WINEPREFIX:-}" ] || [ -z "${WINE:-}" ]; then
  source "$SE_ROOT/env.sh"
fi

SELAWIK_URL="https://github.com/microsoft/Selawik/releases/download/1.01/Selawik_Release.zip"
SELAWIK_SHA256="3f62c51e05e3b5a1e6241cf92a371f0be2ea1183aa87b30718bbd40832a8d423"
ZIP="$SE_ROOT/downloads/Selawik_Release.zip"
TTF_CACHE="$SE_ROOT/downloads/selawik-ttf"
FONTS_DIR="$WINEPREFIX/drive_c/windows/Fonts"

mkdir -p "$SE_ROOT/downloads" "$TTF_CACHE" "$FONTS_DIR"

if ! ls "$TTF_CACHE"/*.ttf >/dev/null 2>&1; then
  if [ ! -s "$ZIP" ]; then
    echo "Downloading Microsoft Selawik 1.01 ..."
    curl -fL --retry 3 --progress-bar -o "$ZIP.part" "$SELAWIK_URL" && mv "$ZIP.part" "$ZIP"
  fi
  ACTUAL_SHA="$(shasum -a 256 "$ZIP" | awk '{print $1}')"
  if [ "$ACTUAL_SHA" != "$SELAWIK_SHA256" ]; then
    mv -f "$ZIP" "$ZIP.bad"
    echo "Checksum mismatch for $ZIP (got $ACTUAL_SHA, expected $SELAWIK_SHA256; moved to $ZIP.bad - re-run to re-download)" >&2
    exit 1
  fi
  rm -rf "$TTF_CACHE.tmp" && mkdir -p "$TTF_CACHE.tmp"
  unzip -q -o -j "$ZIP" '*.ttf' -d "$TTF_CACHE.tmp"
  ls "$TTF_CACHE.tmp"/*.ttf >/dev/null 2>&1 || { echo "No .ttf files found in $ZIP" >&2; exit 1; }
  rm -rf "$TTF_CACHE" && mv "$TTF_CACHE.tmp" "$TTF_CACHE"
fi

cp -f "$TTF_CACHE"/*.ttf "$FONTS_DIR/"

REG_TMP="$(mktemp /tmp/se-fonts.XXXXXX)"
trap 'rm -f "$REG_TMP"' EXIT

PY=(python3)
[ -d /Library/Apple/usr/libexec/oah ] && PY=(arch -arm64 python3)

"${PY[@]}" -I - "$TTF_CACHE" "$REG_TMP" <<'PY'
import glob, os, struct, sys

ttf_dir, out_reg = sys.argv[1], sys.argv[2]

def read_ttf_names(path):
    data = open(path, "rb").read()
    num_tables = struct.unpack_from(">H", data, 4)[0]
    name_off = None
    for i in range(num_tables):
        tag, _, off, _ = struct.unpack_from(">4sIII", data, 12 + i * 16)
        if tag == b"name":
            name_off = off
            break
    if name_off is None:
        return {}
    _, count, str_off = struct.unpack_from(">HHH", data, name_off)
    base = name_off + str_off
    names = {}
    for i in range(count):
        pid, eid, lid, nid, length, off = struct.unpack_from(">HHHHHH", data, name_off + 6 + i * 12)
        if nid not in (1, 4, 16):
            continue
        raw = data[base + off : base + off + length]
        if pid == 3:
            val = raw.decode("utf-16be", "ignore").strip("\x00")
            key = (nid, lid == 0x0409)
            if key not in names:
                names[key] = val
        elif pid == 1 and (nid, False) not in names:
            names[(nid, False)] = raw.decode("latin1", "ignore").strip("\x00")
    return names

entries = []
for p in sorted(glob.glob(os.path.join(ttf_dir, "*.ttf"))):
    fn = os.path.basename(p)
    n = read_ttf_names(p)
    full = n.get((4, True)) or n.get((4, False)) or n.get((1, True)) or os.path.splitext(fn)[0]
    entries.append((f"{full} (TrueType)", fn))

with open(out_reg, "w", encoding="utf-8") as f:
    f.write("Windows Registry Editor Version 5.00\r\n\r\n")
    f.write("[HKEY_LOCAL_MACHINE\\Software\\Microsoft\\Windows NT\\CurrentVersion\\Fonts]\r\n")
    for reg_name, fn in entries:
        f.write(f'"{reg_name}"="{fn}"\r\n')
    f.write("\r\n[HKEY_LOCAL_MACHINE\\Software\\Microsoft\\Windows NT\\CurrentVersion\\FontSubstitutes]\r\n")
    for src, dst in [
        ("Segoe UI", "Selawik"),
        ("Segoe UI Semibold", "Selawik Semibold"),
        ("Segoe UI Light", "Selawik Light"),
        ("Segoe UI Semilight", "Selawik Semilight"),
        ("MS Shell Dlg", "Selawik"),
        ("MS Shell Dlg 2", "Selawik"),
        ("Tahoma", "Selawik"),
        ("MS Sans Serif", "Selawik"),
        ("Microsoft Sans Serif", "Selawik"),
        ("Helv", "Selawik"),
    ]:
        f.write(f'"{src}"="{dst}"\r\n')
    f.write("\r\n[HKEY_CURRENT_USER\\Software\\Wine\\Fonts\\Replacements]\r\n")
    for src in ("Segoe UI", "Tahoma", "MS Sans Serif", "Microsoft Sans Serif"):
        f.write(f'"{src}"="Selawik"\r\n')
    f.write("\r\n[HKEY_CURRENT_USER\\Control Panel\\Desktop]\r\n")
    f.write('"FontSmoothing"="2"\r\n')
    f.write('"FontSmoothingType"=dword:00000002\r\n')
    f.write('"FontSmoothingGamma"=dword:00000578\r\n')
    f.write('"FontSmoothingOrientation"=dword:00000001\r\n')
PY

"$WINE" regedit "$REG_TMP" </dev/null >/dev/null 2>&1
"$WINESERVER" -w
echo "Selawik fonts and font smoothing configured in $WINEPREFIX."
