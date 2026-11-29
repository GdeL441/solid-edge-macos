#!/usr/bin/env bash
# Applies Retina UI / DPI, Selawik font metrics, and GL/D3D backend selection to $WINEPREFIX.
# Fast no-op when $WINEPREFIX/.se-config-state already matches current settings.
set -euo pipefail
SE_ROOT="$(cd "$(dirname "$0")" && pwd)"
if [ -z "${WINEPREFIX:-}" ] || [ -z "${WINE:-}" ] || [ -z "${WINESERVER:-}" ]; then
  source "$SE_ROOT/env.sh"
fi

RETINA_UI="${SE_RETINA_UI:-1}"
REQ_DPI="${SE_DPI:-192}"
if [ "$RETINA_UI" = "1" ]; then
  DPI="$REQ_DPI"
  MAC_RETINA="y"
else
  DPI=96
  MAC_RETINA="n"
fi
GL_BACKEND="${SE_GL_BACKEND:-mesa}"
D3D_BACKEND="${SE_D3D_BACKEND:-dxvk}"
PERF_PROFILE="${SE_PERF_PROFILE:-quality}"

STATE="retina=${RETINA_UI};dpi=${DPI};fonts=selawik-v2;gl=${GL_BACKEND};ui=snappy-v1;profile=${PERF_PROFILE};tier1=default"
[ "$D3D_BACKEND" != "dxvk" ] && STATE="${STATE};d3d=${D3D_BACKEND}"
STAMP="$WINEPREFIX/.se-config-state"
FONTS_DIR="$WINEPREFIX/drive_c/windows/Fonts"
OLD_STATE="$(cat "$STAMP" 2>/dev/null || true)"

# Do not mutate Solid Edge HKCU keys or replace active DLLs while Edge.exe is still running.
if pgrep -qf 'Program[/\\]Edge\.exe'; then
  exit 0
fi

WINE_LIB="$(cd "$(dirname "$WINE")/.." && pwd)/lib/wine"
[ -d "$WINE_LIB" ] || WINE_LIB="$(cd "$(dirname "$WINE")/.." && pwd)/Resources/wine/lib/wine"
PD="$WINEPREFIX/drive_c/Program Files/Siemens/Solid Edge 2026/Program"

# Check if state stamp matches AND deployed OpenGL wrapper matches build output.
NEED_APPLY=0
if [ "$OLD_STATE" != "$STATE" ] || ! ls "$FONTS_DIR"/selawk*.ttf >/dev/null 2>&1; then
  NEED_APPLY=1
fi
if [ -f "$SE_ROOT/opengl-wrapper/out/opengl32.dll" ] && [ -d "$PD" ] && \
   ! cmp -s "$SE_ROOT/opengl-wrapper/out/opengl32.dll" "$PD/opengl32.dll"; then
  NEED_APPLY=1
fi
if [ "$NEED_APPLY" = 0 ]; then
  exit 0
fi

REVERT_TIER1=0
case "$OLD_STATE" in
  *tier1=v[0-9]*|*profile=fast*) REVERT_TIER1=1 ;;
esac

# Ensure Selawik TTF files exist in the prefix (copy from local cache or app bundle if available).
if ! ls "$FONTS_DIR"/selawk*.ttf >/dev/null 2>&1; then
  for d in "$SE_ROOT/downloads/selawik-ttf" "${SE_APP_RESOURCES:-}/fonts"; do
    if [ -n "$d" ] && ls "$d"/selawk*.ttf >/dev/null 2>&1; then
      mkdir -p "$FONTS_DIR"
      cp -f "$d"/*.ttf "$FONTS_DIR/"
      break
    fi
  done
  if ! ls "$FONTS_DIR"/selawk*.ttf >/dev/null 2>&1 && [ -x "$SE_ROOT/install-fonts.sh" ]; then
    "$SE_ROOT/install-fonts.sh"
  fi
fi

# Configure OpenGL backend (winemetalgl or mesa) next to Edge.exe.
if [ -d "$PD" ]; then
  if [ -f "$SE_ROOT/opengl-wrapper/out/opengl32.dll" ]; then
    cmp -s "$SE_ROOT/opengl-wrapper/out/opengl32.dll" "$PD/opengl32.dll" || \
      cp -f "$SE_ROOT/opengl-wrapper/out/opengl32.dll" "$PD/opengl32.dll"
  fi
  if [ "$GL_BACKEND" = "winemetalgl" ]; then
    case "$WINE" in
      *MetalSharp-Wine*)
        for cand in "$WINE_LIB/../winemetalgl/x86_64-windows/opengl32.dll" "$SE_ROOT"/runtime/winemetalgl-*/winemetalgl-*-x86_64/module/x86_64-windows/opengl32.dll; do
          [ -f "$cand" ] || continue
          cmp -s "$cand" "$PD/mesaogl32.dll" || cp -f "$cand" "$PD/mesaogl32.dll"
          break
        done
        ;;
      *)
        if [ ! -f "$WINE_LIB/x86_64-unix/libwinemetalgl.dylib" ] && [ -x "$SE_ROOT/install-winemetalgl.sh" ]; then
          "$SE_ROOT/install-winemetalgl.sh"
        fi
        for cand in "$SE_ROOT"/runtime/winemetalgl-*/winemetalgl-*-x86_64/module/x86_64-windows/opengl32.dll; do
          [ -f "$cand" ] || continue
          cmp -s "$cand" "$PD/mesaogl32.dll" || cp -f "$cand" "$PD/mesaogl32.dll"
          break
        done
        ;;
    esac
    if [ -f "$WINE_LIB/x86_64-windows/winemetalgl.dll" ]; then
      cmp -s "$WINE_LIB/x86_64-windows/winemetalgl.dll" "$WINEPREFIX/drive_c/windows/system32/winemetalgl.dll" || \
        cp -f "$WINE_LIB/x86_64-windows/winemetalgl.dll" "$WINEPREFIX/drive_c/windows/system32/winemetalgl.dll"
    fi
  else
    for cand in "$SE_ROOT/opengl-wrapper/out/mesaogl32.dll" "$SE_ROOT/runtime/mesa-22.0.3/x64/opengl32.dll"; do
      [ -f "$cand" ] || continue
      cmp -s "$cand" "$PD/mesaogl32.dll" || cp -f "$cand" "$PD/mesaogl32.dll"
      break
    done
  fi
fi

# Ensure D3D10/D3D11/DXGI DLLs match the active D3D backend for Direct2D SVG rasterization.
_MS_CONTENTS="$(cd "$(dirname "$WINE")/.." && pwd)"
case "$WINE:$D3D_BACKEND" in
  *MetalSharp-Wine*:mullion|*MetalSharp-Wine*:dxmt)
    for f in d3d10core.dll d3d11.dll dxgi.dll winemetal.dll; do
      [ -f "$_MS_CONTENTS/lib/dxmt/x86_64-windows/$f" ] && {
        cmp -s "$_MS_CONTENTS/lib/dxmt/x86_64-windows/$f" "$WINEPREFIX/drive_c/windows/system32/$f" || \
          cp -f "$_MS_CONTENTS/lib/dxmt/x86_64-windows/$f" "$WINEPREFIX/drive_c/windows/system32/$f"
      }
      [ -f "$_MS_CONTENTS/lib/dxmt/i386-windows/$f" ] && {
        cmp -s "$_MS_CONTENTS/lib/dxmt/i386-windows/$f" "$WINEPREFIX/drive_c/windows/syswow64/$f" || \
          cp -f "$_MS_CONTENTS/lib/dxmt/i386-windows/$f" "$WINEPREFIX/drive_c/windows/syswow64/$f"
      }
    done
    ;;
  *MetalSharp-Wine*:vkd3d-dxvk)
    for f in d3d10core.dll d3d11.dll dxgi.dll; do
      [ -f "$_MS_CONTENTS/share/metalsharp/vkd3d/dxvk/x86_64-windows/$f" ] && {
        cmp -s "$_MS_CONTENTS/share/metalsharp/vkd3d/dxvk/x86_64-windows/$f" "$WINEPREFIX/drive_c/windows/system32/$f" || \
          cp -f "$_MS_CONTENTS/share/metalsharp/vkd3d/dxvk/x86_64-windows/$f" "$WINEPREFIX/drive_c/windows/system32/$f"
      }
      [ -f "$_MS_CONTENTS/share/metalsharp/vkd3d/dxvk/i386-windows/$f" ] && {
        cmp -s "$_MS_CONTENTS/share/metalsharp/vkd3d/dxvk/i386-windows/$f" "$WINEPREFIX/drive_c/windows/syswow64/$f" || \
          cp -f "$_MS_CONTENTS/share/metalsharp/vkd3d/dxvk/i386-windows/$f" "$WINEPREFIX/drive_c/windows/syswow64/$f"
      }
    done
    ;;
  *)
    for dx in "$SE_ROOT"/runtime/dxvk/dxvk-*; do
      [ -d "$dx/x64" ] || continue
      for f in d3d10core.dll d3d11.dll dxgi.dll; do
        [ -f "$dx/x64/$f" ] && { cmp -s "$dx/x64/$f" "$WINEPREFIX/drive_c/windows/system32/$f" || cp -f "$dx/x64/$f" "$WINEPREFIX/drive_c/windows/system32/$f"; }
        [ -f "$dx/x32/$f" ] && { cmp -s "$dx/x32/$f" "$WINEPREFIX/drive_c/windows/syswow64/$f" || cp -f "$dx/x32/$f" "$WINEPREFIX/drive_c/windows/syswow64/$f"; }
      done
      break
    done
    ;;
esac

REG_TMP="$(mktemp /tmp/se-config.XXXXXX)"
trap 'rm -f "$REG_TMP"' EXIT

PY=(python3)
[ -d /Library/Apple/usr/libexec/oah ] && PY=(arch -arm64 python3)

"${PY[@]}" -I - "$DPI" "$MAC_RETINA" "$FONTS_DIR" "$REG_TMP" "$REVERT_TIER1" "$GL_BACKEND" "$PERF_PROFILE" "$D3D_BACKEND" <<'PY'
import glob, os, struct, sys

dpi = int(sys.argv[1])
mac_retina = sys.argv[2]
fonts_dir = sys.argv[3]
out_reg = sys.argv[4]
revert_tier1 = sys.argv[5] == "1"
gl_backend = sys.argv[6]
perf_profile = sys.argv[7]
d3d_backend = sys.argv[8]

def read_ttf_full_name(path):
    data = open(path, "rb").read()
    num_tables = struct.unpack_from(">H", data, 4)[0]
    name_off = None
    for i in range(num_tables):
        tag, _, off, _ = struct.unpack_from(">4sIII", data, 12 + i * 16)
        if tag == b"name":
            name_off = off
            break
    if name_off is None:
        return None
    _, count, str_off = struct.unpack_from(">HHH", data, name_off)
    base = name_off + str_off
    for i in range(count):
        pid, _, lid, nid, length, off = struct.unpack_from(">HHHHHH", data, name_off + 6 + i * 12)
        if nid == 4 and pid == 3 and lid == 0x0409:
            return data[base + off : base + off + length].decode("utf-16be", "ignore").strip("\x00")
    return None

def logfont_hex(pt_size, face="Selawik"):
    # LOGFONTW = 28 bytes ints/bytes + 32 WCHAR (64 bytes) = 92 bytes.
    # Wine win32u caches WindowMetrics at 96-DPI base values and scales them by target_dpi / 96 on SPI_GETNONCLIENTMETRICS.
    lf_height = -round(pt_size * 96.0 / 72.0)
    hdr = struct.pack("<iiiiiBBBBBBBB",
        lf_height, 0, 0, 0, 400,   # Height, Width, Escapement, Orientation, Weight=FW_NORMAL
        0, 0, 0,                   # Italic, Underline, StrikeOut
        1,                         # DEFAULT_CHARSET
        0, 0, 5, 0                 # OutPrecision, ClipPrecision, CLEARTYPE_QUALITY, PitchAndFamily
    )
    face_b = face.encode("utf-16le")[:62]
    face_b = face_b + b"\x00" * (64 - len(face_b))
    raw = hdr + face_b
    return ",".join(f"{b:02x}" for b in raw)

font_entries = []
for p in sorted(glob.glob(os.path.join(fonts_dir, "selawk*.ttf"))):
    fn = os.path.basename(p)
    full = read_ttf_full_name(p) or os.path.splitext(fn)[0]
    font_entries.append((f"{full} (TrueType)", fn))

with open(out_reg, "w", encoding="utf-8") as f:
    f.write("Windows Registry Editor Version 5.00\r\n\r\n")

    f.write("[HKEY_CURRENT_USER\\Software\\Wine\\Mac Driver]\r\n")
    f.write(f'"RetinaMode"="{mac_retina}"\r\n\r\n')

    f.write("[HKEY_CURRENT_USER\\Control Panel\\Desktop]\r\n")
    f.write(f'"LogPixels"=dword:{dpi:08x}\r\n')
    f.write('"Win8DpiScaling"=dword:00000001\r\n')
    f.write('"MenuShowDelay"="0"\r\n')
    f.write('"DragFullWindows"="0"\r\n')
    f.write('"UserPreferencesMask"=hex:10,00,00,80,10,00,00,00\r\n')
    f.write('"FontSmoothing"="2"\r\n')
    f.write('"FontSmoothingType"=dword:00000002\r\n')
    f.write('"FontSmoothingGamma"=dword:00000578\r\n')
    f.write('"FontSmoothingOrientation"=dword:00000001\r\n\r\n')

    f.write("[HKEY_CURRENT_USER\\Software\\Wine\\Fonts]\r\n")
    f.write(f'"LogPixels"=dword:{dpi:08x}\r\n\r\n')

    f.write("[HKEY_LOCAL_MACHINE\\System\\CurrentControlSet\\Hardware Profiles\\Current\\Software\\Fonts]\r\n")
    f.write(f'"LogPixels"=dword:{dpi:08x}\r\n\r\n')

    f.write("[HKEY_CURRENT_USER\\Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\Layers]\r\n")
    f.write('"C:\\\\Program Files\\\\Siemens\\\\Solid Edge 2026\\\\Program\\\\Edge.exe"="~ HIGHDPIAWARE"\r\n\r\n')

    f.write("[HKEY_CURRENT_USER\\Control Panel\\Desktop\\WindowMetrics]\r\n")
    f.write('"BorderWidth"="1"\r\n')
    f.write('"PaddedBorderWidth"="0"\r\n')
    f.write('"CaptionHeight"="25"\r\n')
    f.write('"CaptionWidth"="18"\r\n')
    f.write('"MenuHeight"="18"\r\n')
    f.write('"MenuWidth"="18"\r\n')
    f.write('"ScrollHeight"="17"\r\n')
    f.write('"ScrollWidth"="17"\r\n')
    f.write('"SmCaptionHeight"="17"\r\n')
    f.write('"SmCaptionWidth"="17"\r\n')
    f.write('"IconSpacing"="-1125"\r\n')
    f.write('"IconVerticalSpacing"="-1125"\r\n')
    for key, pt in [
        ("CaptionFont", 9),
        ("SmCaptionFont", 9),
        ("MenuFont", 9),
        ("StatusFont", 9),
        ("MessageFont", 9),
        ("IconFont", 9),
    ]:
        f.write(f'"{key}"=hex:{logfont_hex(pt)}\r\n')

    if font_entries:
        f.write("\r\n[HKEY_LOCAL_MACHINE\\Software\\Microsoft\\Windows NT\\CurrentVersion\\Fonts]\r\n")
        for reg_name, fn in font_entries:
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

    f.write("\r\n[HKEY_CURRENT_USER\\Software\\Wine\\AppDefaults\\Edge.exe\\DllOverrides]\r\n")
    f.write('"opengl32"="native,builtin"\r\n')
    if gl_backend == "winemetalgl":
        f.write('"winemetalgl"="builtin"\r\n')
    else:
        f.write('"winemetalgl"=-\r\n')

    f.write("\r\n[HKEY_CURRENT_USER\\Software\\Wine\\DllOverrides]\r\n")
    f.write('"d2d1"="native"\r\n')
    if d3d_backend in ("mullion", "dxmt"):
        f.write('"d3d10core"="native,builtin"\r\n')
        f.write('"d3d11"="native,builtin"\r\n')
        f.write('"dxgi"="native,builtin"\r\n')
        f.write('"winemetal"="native,builtin"\r\n')
    elif d3d_backend == "vkd3d-dxvk":
        f.write('"d3d10core"="native,builtin"\r\n')
        f.write('"d3d11"="native,builtin"\r\n')
        f.write('"dxgi"="native,builtin"\r\n')
        f.write('"winemetal"=-\r\n')
    else:
        f.write('"d3d10core"="native"\r\n')
        f.write('"d3d11"="native"\r\n')
        f.write('"dxgi"="native"\r\n')
        f.write('"winemetal"=-\r\n')

    if perf_profile == "fast":
        f.write("\r\n[HKEY_CURRENT_USER\\Software\\Siemens\\Solid Edge\\Version 226\\PrefSets\\Options-View]\r\n")
        f.write('"GlobalFloorReflectionIntensity"=hex:02,00,00,00,00,00,00,00,00,00,00,00,00,00,00,00\r\n')
        f.write('"HighlightGlowLevel"=hex:02,00,00,00,00,00,00,00,00,00,00,00,00,00,00,00\r\n')
        f.write('"EnableDynamicVHL"=hex:06,00,00,00,00,00,00,00,00,00,00,00,00,00,00,00\r\n')
    elif revert_tier1:
        # One-time revert if migrating from an earlier prefix or from SE_PERF_PROFILE=fast
        f.write("\r\n[HKEY_CURRENT_USER\\Software\\Siemens\\Solid Edge\\Version 226\\PrefSets\\Options-View]\r\n")
        for key in (
            "AutoSharpenLevel",
            "DynamicTransition",
            "GlobalAntiAliasLevel",
            "GlobalFloorReflectionIntensity",
            "HighlightGlowLevel",
            "EnableDynamicShadows",
            "EnableDynamicVHL",
            "UseDisplayLists",
        ):
            f.write(f'"{key}"=-\r\n')
PY

"$WINE" regedit "$REG_TMP" </dev/null >/dev/null 2>&1
"$WINESERVER" -w
printf '%s\n' "$STATE" > "$STAMP"
