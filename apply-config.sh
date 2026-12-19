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
ENHANCED_TOOLTIPS="${SE_ENHANCED_TOOLTIPS:-1}"
KEYSHOT_SCALE="${SE_KEYSHOT_SCALE:-2.5}"
[ "$KEYSHOT_SCALE" = "auto" ] && KEYSHOT_SCALE="2.5"
[ "$RETINA_UI" != "1" ] && KEYSHOT_SCALE="1"

STATE="retina=${RETINA_UI};dpi=${DPI};fonts=selawik-v2;gl=${GL_BACKEND};ui=snappy-v16;pdf=v4;ks=v5;ksscale=${KEYSHOT_SCALE};profile=${PERF_PROFILE};tier1=default;std=${SE_STANDARD:-ISO Metric}"
[ "$ENHANCED_TOOLTIPS" != "1" ] && STATE="${STATE};ett=${ENHANCED_TOOLTIPS}"
[ -n "${SE_GECKO_SCALE:-}" ] && STATE="${STATE};geckoscale=${SE_GECKO_SCALE}"
[ "$D3D_BACKEND" != "dxvk" ] && STATE="${STATE};d3d=${D3D_BACKEND}"
STAMP="$WINEPREFIX/.se-config-state"
FONTS_DIR="$WINEPREFIX/drive_c/windows/Fonts"
OLD_STATE="$(cat "$STAMP" 2>/dev/null || true)"

# Do not mutate Solid Edge / KeyShot HKCU keys or replace active DLLs while either app is running.
if pgrep -qf 'Program[/\\]Edge\.exe' || pgrep -qf 'KeyShot Studio[/\\]bin[/\\]keyshot\.exe'; then
  exit 0
fi

WINE_LIB="$(cd "$(dirname "$WINE")/.." && pwd)/lib/wine"
[ -d "$WINE_LIB" ] || WINE_LIB="$(cd "$(dirname "$WINE")/.." && pwd)/Resources/wine/lib/wine"
PD="$WINEPREFIX/drive_c/Program Files/Siemens/Solid Edge 2026/Program"
KS_BIN="$WINEPREFIX/drive_c/Program Files/KeyShot Studio/bin"
[ -f "$KS_BIN/keyshot.exe" ] && STATE="${STATE};ksinst=1"

# Prevent Wine's automatic wineboot --init on existing .NET 4.8 prefixes after a Wine runtime upgrade:
# wineboot's 32-bit Wow64Install pass hangs indefinitely under .NET 4.8 (see install.sh).
# Wine builtins in system32/syswow64 carry the "Wine builtin DLL" marker so Wine still loads the
# active runtime's builtins from lib/wine/, and apply-config.sh syncs the explicit native DLLs below.
if [ -f "$WINEPREFIX/system.reg" ]; then
  WINE_INF="$WINE_LIB/../../share/wine/wine.inf"
  if [ -f "$WINE_INF" ]; then
    WINE_INF_MTIME="$(stat -f %m "$WINE_INF" 2>/dev/null || true)"
    CUR_TS="$(tr -d '\r\n' < "$WINEPREFIX/.update-timestamp" 2>/dev/null || true)"
    if [ -n "$WINE_INF_MTIME" ] && [ "$CUR_TS" != "disable" ] && [ "$CUR_TS" != "$WINE_INF_MTIME" ]; then
      printf '%s\r\n' "$WINE_INF_MTIME" > "$WINEPREFIX/.update-timestamp"
    fi
  fi
fi

WRAPPER_GL_SRC=""
for _cand_gl in "$SE_ROOT/opengl-wrapper/out/opengl32.dll" "${SE_APP_RESOURCES:-}/dlls/opengl32.dll"; do
  [ -f "$_cand_gl" ] && { WRAPPER_GL_SRC="$_cand_gl"; break; }
done
CUSTOM_D2D1_SRC=""
for _cand_d2d in "$SE_ROOT/d2d1-build/out/d2d1.dll" "${SE_APP_RESOURCES:-}/dlls/d2d1.dll"; do
  [ -f "$_cand_d2d" ] && { CUSTOM_D2D1_SRC="$_cand_d2d"; break; }
done

_MS_CONTENTS="$(cd "$(dirname "$WINE")/.." && pwd)"
WMGL_VER="${SE_WMGL_VER:-4.9.1}"
BACKEND_GL_SRC=""
if [ "$GL_BACKEND" = "winemetalgl" ]; then
  case "$WINE" in
    *MetalSharp-Wine*)
      for cand in \
        "$WINE_LIB/../winemetalgl/x86_64-windows/opengl32.dll" \
        "$SE_ROOT/runtime/winemetalgl-${WMGL_VER}/winemetalgl-${WMGL_VER}-x86_64/module/x86_64-windows/opengl32.dll" \
        "$SE_ROOT"/runtime/winemetalgl-*/winemetalgl-*-x86_64/module/x86_64-windows/opengl32.dll; do
        [ -f "$cand" ] && { BACKEND_GL_SRC="$cand"; break; }
      done
      ;;
    *)
      for cand in \
        "$SE_ROOT/runtime/winemetalgl-${WMGL_VER}/winemetalgl-${WMGL_VER}-x86_64/module/x86_64-windows/opengl32.dll" \
        "$SE_ROOT"/runtime/winemetalgl-*/winemetalgl-*-x86_64/module/x86_64-windows/opengl32.dll; do
        [ -f "$cand" ] && { BACKEND_GL_SRC="$cand"; break; }
      done
      ;;
  esac
else
  for cand in "$SE_ROOT/opengl-wrapper/out/mesaogl32.dll" "$SE_ROOT/runtime/mesa-22.0.3/x64/opengl32.dll" "$WINE_LIB/../zink/x86_64-windows/opengl32.dll"; do
    [ -f "$cand" ] && { BACKEND_GL_SRC="$cand"; break; }
  done
fi

# Check if state stamp matches AND deployed OpenGL wrapper / Direct2D / backend DLLs match source.
NEED_APPLY=0
if [ "$OLD_STATE" != "$STATE" ] || ! ls "$FONTS_DIR"/selawk*.ttf >/dev/null 2>&1; then
  NEED_APPLY=1
fi
if [ -n "$WRAPPER_GL_SRC" ] && [ -d "$PD" ] && \
   ! cmp -s "$WRAPPER_GL_SRC" "$PD/opengl32.dll"; then
  NEED_APPLY=1
fi
if [ -n "$BACKEND_GL_SRC" ] && [ -d "$PD" ] && \
   ! cmp -s "$BACKEND_GL_SRC" "$PD/mesaogl32.dll"; then
  NEED_APPLY=1
fi
if [ "$GL_BACKEND" = "winemetalgl" ] && [ -f "$WINE_LIB/x86_64-windows/winemetalgl.dll" ] && \
   ! cmp -s "$WINE_LIB/x86_64-windows/winemetalgl.dll" "$WINEPREFIX/drive_c/windows/system32/winemetalgl.dll"; then
  NEED_APPLY=1
fi
if [ -n "$CUSTOM_D2D1_SRC" ] && \
   ! cmp -s "$CUSTOM_D2D1_SRC" "$WINEPREFIX/drive_c/windows/system32/d2d1.dll"; then
  NEED_APPLY=1
fi
if [ -f "$KS_BIN/keyshot.exe" ] && { [ ! -f "$KS_BIN/opengl32.dll" ] || { [ -n "$BACKEND_GL_SRC" ] && ! cmp -s "$BACKEND_GL_SRC" "$KS_BIN/opengl32.dll"; } || ! grep -qs 'fontengine=directwrite' "$KS_BIN/qt.conf" 2>/dev/null; }; then
  NEED_APPLY=1
fi
case "$WINE:$D3D_BACKEND" in
  *MetalSharp-Wine*:mullion|*MetalSharp-Wine*:dxmt)
    for f in d3d10core.dll d3d11.dll dxgi.dll winemetal.dll; do
      [ -f "$_MS_CONTENTS/lib/dxmt/x86_64-windows/$f" ] && ! cmp -s "$_MS_CONTENTS/lib/dxmt/x86_64-windows/$f" "$WINEPREFIX/drive_c/windows/system32/$f" && NEED_APPLY=1
      [ -f "$_MS_CONTENTS/lib/dxmt/i386-windows/$f" ] && ! cmp -s "$_MS_CONTENTS/lib/dxmt/i386-windows/$f" "$WINEPREFIX/drive_c/windows/syswow64/$f" && NEED_APPLY=1
    done
    ;;
  *MetalSharp-Wine*:vkd3d-dxvk)
    for f in d3d10core.dll d3d11.dll dxgi.dll; do
      [ -f "$_MS_CONTENTS/share/metalsharp/vkd3d/dxvk/x86_64-windows/$f" ] && ! cmp -s "$_MS_CONTENTS/share/metalsharp/vkd3d/dxvk/x86_64-windows/$f" "$WINEPREFIX/drive_c/windows/system32/$f" && NEED_APPLY=1
      [ -f "$_MS_CONTENTS/share/metalsharp/vkd3d/dxvk/i386-windows/$f" ] && ! cmp -s "$_MS_CONTENTS/share/metalsharp/vkd3d/dxvk/i386-windows/$f" "$WINEPREFIX/drive_c/windows/syswow64/$f" && NEED_APPLY=1
    done
    ;;
  *)
    for dx in "$SE_ROOT"/runtime/dxvk/dxvk-*; do
      [ -d "$dx/x64" ] || continue
      for f in d3d10core.dll d3d11.dll dxgi.dll; do
        [ -f "$dx/x64/$f" ] && ! cmp -s "$dx/x64/$f" "$WINEPREFIX/drive_c/windows/system32/$f" && NEED_APPLY=1
        [ -f "$dx/x32/$f" ] && ! cmp -s "$dx/x32/$f" "$WINEPREFIX/drive_c/windows/syswow64/$f" && NEED_APPLY=1
      done
      break
    done
    ;;
esac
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
  if [ -n "$WRAPPER_GL_SRC" ]; then
    cmp -s "$WRAPPER_GL_SRC" "$PD/opengl32.dll" || \
      cp -f "$WRAPPER_GL_SRC" "$PD/opengl32.dll"
  fi
  if [ "$GL_BACKEND" = "winemetalgl" ]; then
    case "$WINE" in
      *MetalSharp-Wine*)
        for cand in \
          "$WINE_LIB/../winemetalgl/x86_64-windows/opengl32.dll" \
          "$SE_ROOT/runtime/winemetalgl-${WMGL_VER}/winemetalgl-${WMGL_VER}-x86_64/module/x86_64-windows/opengl32.dll" \
          "$SE_ROOT"/runtime/winemetalgl-*/winemetalgl-*-x86_64/module/x86_64-windows/opengl32.dll; do
          [ -f "$cand" ] || continue
          cmp -s "$cand" "$PD/mesaogl32.dll" || cp -f "$cand" "$PD/mesaogl32.dll"
          break
        done
        ;;
      *)
        if [ ! -f "$WINE_LIB/x86_64-unix/libwinemetalgl.dylib" ] && [ -x "$SE_ROOT/install-winemetalgl.sh" ]; then
          "$SE_ROOT/install-winemetalgl.sh"
        fi
        for cand in \
          "$SE_ROOT/runtime/winemetalgl-${WMGL_VER}/winemetalgl-${WMGL_VER}-x86_64/module/x86_64-windows/opengl32.dll" \
          "$SE_ROOT"/runtime/winemetalgl-*/winemetalgl-*-x86_64/module/x86_64-windows/opengl32.dll; do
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
    for cand in "$SE_ROOT/opengl-wrapper/out/mesaogl32.dll" "$SE_ROOT/runtime/mesa-22.0.3/x64/opengl32.dll" "$WINE_LIB/../zink/x86_64-windows/opengl32.dll"; do
      [ -f "$cand" ] || continue
      cmp -s "$cand" "$PD/mesaogl32.dll" || cp -f "$cand" "$PD/mesaogl32.dll"
      break
    done
  fi
fi

# Configure OpenGL backend (winemetalgl or mesa) directly for KeyShot Studio (without Solid Edge's CAD opengl-wrapper).
if [ -f "$KS_BIN/keyshot.exe" ]; then
  if [ "$GL_BACKEND" = "winemetalgl" ]; then
    for cand in \
      "$WINE_LIB/../winemetalgl/x86_64-windows/opengl32.dll" \
      "$SE_ROOT/runtime/winemetalgl-${WMGL_VER}/winemetalgl-${WMGL_VER}-x86_64/module/x86_64-windows/opengl32.dll" \
      "$SE_ROOT"/runtime/winemetalgl-*/winemetalgl-*-x86_64/module/x86_64-windows/opengl32.dll; do
      [ -f "$cand" ] || continue
      cmp -s "$cand" "$KS_BIN/opengl32.dll" || cp -f "$cand" "$KS_BIN/opengl32.dll"
      break
    done
    rm -f "$KS_BIN/libgallium_wgl.dll" "$KS_BIN/libglapi.dll"
  else
    for cand in "$SE_ROOT/runtime/mesa-22.0.3/x64/opengl32.dll" "$WINE_LIB/../zink/x86_64-windows/opengl32.dll"; do
      [ -f "$cand" ] || continue
      cmp -s "$cand" "$KS_BIN/opengl32.dll" || cp -f "$cand" "$KS_BIN/opengl32.dll"
      break
    done
    if [ -f "$PD/libglapi.dll" ]; then
      cmp -s "$PD/libglapi.dll" "$KS_BIN/libglapi.dll" || cp -f "$PD/libglapi.dll" "$KS_BIN/libglapi.dll"
    elif [ -f "$SE_ROOT/runtime/mesa-22.0.3/x64/libglapi.dll" ]; then
      cmp -s "$SE_ROOT/runtime/mesa-22.0.3/x64/libglapi.dll" "$KS_BIN/libglapi.dll" || cp -f "$SE_ROOT/runtime/mesa-22.0.3/x64/libglapi.dll" "$KS_BIN/libglapi.dll"
    fi
    if [ -f "$PD/libgallium_wgl.dll" ]; then
      cmp -s "$PD/libgallium_wgl.dll" "$KS_BIN/libgallium_wgl.dll" || cp -f "$PD/libgallium_wgl.dll" "$KS_BIN/libgallium_wgl.dll"
    fi
  fi
  # Use Qt's native DirectWrite engine for fractional subpixel positioning and OpenType GPOS kerning at HiDPI.
  cat > "$KS_BIN/qt.conf" <<'QTCONF'
[Platforms]
WindowsArguments = fontengine=directwrite
QTCONF
fi

# Ensure D3D10/D3D11/DXGI DLLs match the active D3D backend for Direct2D SVG rasterization.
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

# Keep custom SVG-cached d2d1.dll in sync if built locally or bundled in app resources.
if [ -n "$CUSTOM_D2D1_SRC" ]; then
  cmp -s "$CUSTOM_D2D1_SRC" "$WINEPREFIX/drive_c/windows/system32/d2d1.dll" || \
    cp -f "$CUSTOM_D2D1_SRC" "$WINEPREFIX/drive_c/windows/system32/d2d1.dll"
fi

# Ensure Solid Edge PS Printer PPD files exist in Wine's spool driver directories for PDF export.
SPOOL_BASE="$WINEPREFIX/drive_c/windows/system32/spool/drivers"
for ppd_name in seps2pdf.ppd ugssepdf.ppd; do
  PPD_SRC=""
  for cand in \
    "$WINEPREFIX/drive_c/Program Files/Siemens/Solid Edge 2026/PrinterDrivers/$ppd_name" \
    "$SPOOL_BASE/w32x86/$ppd_name"; do
    [ -f "$cand" ] && { PPD_SRC="$cand"; break; }
  done
  if [ -n "$PPD_SRC" ]; then
    for dst_dir in "$SPOOL_BASE/x64/3" "$SPOOL_BASE/w32x86/3" "$SPOOL_BASE/win40/0"; do
      mkdir -p "$dst_dir"
      cmp -s "$PPD_SRC" "$dst_dir/$ppd_name" || cp -f "$PPD_SRC" "$dst_dir/$ppd_name"
    done
  fi
done

REG_TMP="$(mktemp /tmp/se-config.XXXXXX)"
trap 'rm -f "$REG_TMP"' EXIT

PY=(python3)
[ -d /Library/Apple/usr/libexec/oah ] && PY=(arch -arm64 python3)

"${PY[@]}" -I - "$DPI" "$MAC_RETINA" "$FONTS_DIR" "$REG_TMP" "$REVERT_TIER1" "$GL_BACKEND" "$PERF_PROFILE" "$D3D_BACKEND" "$WINEPREFIX" "${SE_STANDARD:-ISO Metric}" "$KEYSHOT_SCALE" <<'PY'
import glob, os, struct, sys

dpi = int(sys.argv[1])
mac_retina = sys.argv[2]
fonts_dir = sys.argv[3]
out_reg = sys.argv[4]
revert_tier1 = sys.argv[5] == "1"
gl_backend = sys.argv[6]
perf_profile = sys.argv[7]
d3d_backend = sys.argv[8]
wineprefix = sys.argv[9]
std = sys.argv[10]
ks_scale = sys.argv[11]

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
    f.write('"UserPreferencesMask"=hex:90,12,01,00,10,00,00,00\r\n')
    f.write('"FontSmoothing"="2"\r\n')
    f.write('"FontSmoothingType"=dword:00000002\r\n')
    f.write('"FontSmoothingGamma"=dword:00000578\r\n')
    f.write('"FontSmoothingOrientation"=dword:00000001\r\n\r\n')

    f.write("[HKEY_CURRENT_USER\\Software\\Wine\\Fonts]\r\n")
    f.write(f'"LogPixels"=dword:{dpi:08x}\r\n\r\n')

    f.write("[HKEY_LOCAL_MACHINE\\System\\CurrentControlSet\\Hardware Profiles\\Current\\Software\\Fonts]\r\n")
    f.write(f'"LogPixels"=dword:{dpi:08x}\r\n\r\n')

    scale = dpi / 96.0
    scale_wv2 = f"{scale:g}" if mac_retina == "y" else "1"

    f.write("[HKEY_CURRENT_USER\\Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\Layers]\r\n")
    f.write('"C:\\\\Program Files\\\\Siemens\\\\Solid Edge 2026\\\\Program\\\\Edge.exe"="~ HIGHDPIAWARE"\r\n')
    ks_exe_unix = os.path.join(wineprefix, "drive_c", "Program Files", "KeyShot Studio", "bin", "keyshot.exe")
    has_ks = os.path.isfile(ks_exe_unix)
    if has_ks:
        if mac_retina == "y":
            f.write('"C:\\\\Program Files\\\\KeyShot Studio\\\\bin\\\\keyshot.exe"="~ HIGHDPIAWARE"\r\n')
        else:
            f.write('"C:\\\\Program Files\\\\KeyShot Studio\\\\bin\\\\keyshot.exe"=-\r\n')
    wv2_bins = sorted(
        glob.glob(os.path.join(wineprefix, "drive_c", "Program Files (x86)", "Microsoft", "EdgeWebView", "Application", "*", "msedgewebview2.exe"))
        + glob.glob(os.path.join(wineprefix, "drive_c", "Program Files (x86)", "Microsoft", "EdgeCore", "*", "msedgewebview2.exe"))
    )
    for wv2_unix in wv2_bins:
        rel = os.path.relpath(wv2_unix, os.path.join(wineprefix, "drive_c")).replace("/", "\\\\")
        if mac_retina == "y":
            f.write(f'"C:\\\\{rel}"="~ HIGHDPIAWARE"\r\n')
        else:
            f.write(f'"C:\\\\{rel}"=-\r\n')
    f.write("\r\n")

    wv2_args = (
        "--no-sandbox --disable-gpu --disable-gpu-compositing --disable-direct-composition "
        "--disable-d3d11 --disable-software-rasterizer --num-raster-threads=4 "
        "--disable-background-networking --disable-component-update --disable-sync "
        "--disable-translate --disable-extensions --disable-default-apps --no-first-run "
        "--disable-features=msSmartScreenProtection,Translate,MediaRouter,OptimizationHints,CalculateNativeWinOcclusion "
        f"--high-dpi-support=1 --force-device-scale-factor={scale_wv2}"
    )
    for hive in ("HKEY_CURRENT_USER", "HKEY_LOCAL_MACHINE"):
        f.write(f"[{hive}\\Software\\Policies\\Microsoft\\Edge\\WebView2\\AdditionalBrowserArguments]\r\n")
        f.write(f'"Edge.exe"="{wv2_args}"\r\n\r\n')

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
    f.write('"ieframe"=-\r\n')
    f.write('"mshtml"=-\r\n')
    if gl_backend == "winemetalgl":
        f.write('"winemetalgl"="builtin"\r\n')
    else:
        f.write('"winemetalgl"=-\r\n')

    if has_ks:
        f.write("\r\n[HKEY_CURRENT_USER\\Software\\Wine\\AppDefaults\\keyshot.exe\\DllOverrides]\r\n")
        f.write('"opengl32"="native,builtin"\r\n')
        if gl_backend == "winemetalgl":
            f.write('"winemetalgl"="builtin"\r\n')
        else:
            f.write('"winemetalgl"=-\r\n')
        # Bypass NVIDIA CUDA/OptiX driver probes cleanly so KeyShot selects AVX2 CPU path tracing immediately.
        f.write('"nvcuda"=""\r\n')
        f.write('"nvoptix"=""\r\n')

        for hive in ("HKEY_LOCAL_MACHINE", "HKEY_CURRENT_USER"):
            f.write(f"\r\n[{hive}\\SOFTWARE\\Luxion]\r\n")
            f.write('"KeyShotVersion"="KeyShot"\r\n')
            f.write('"KeyShotActivePath"="C:\\\\Program Files\\\\KeyShot Studio\\\\bin"\r\n')
            f.write(f"\r\n[{hive}\\SOFTWARE\\Luxion\\KeyShot]\r\n")
            f.write('"BinFolder"="C:\\\\Program Files\\\\KeyShot Studio\\\\bin"\r\n')
            f.write('"BinName"="C:\\\\Program Files\\\\KeyShot Studio\\\\bin\\\\keyshot.exe"\r\n')
            f.write('"CurrentVersion"="14.0.1.2"\r\n')
            f.write('"LiveLinkPort"=dword:00000c45\r\n')

        # Pass Qt HiDPI screen scale factors via HKCU\Environment so MetalSharp-Wine's Unix env filter cannot strip them.
        ks_factors = f"{ks_scale};{ks_scale};{ks_scale};{ks_scale}"
        f.write("\r\n[HKEY_CURRENT_USER\\Environment]\r\n")
        f.write('"QT_ENABLE_HIGHDPI_SCALING"="1"\r\n')
        f.write(f'"QT_SCREEN_SCALE_FACTORS"="{ks_factors}"\r\n')
        f.write('"QT_SCALE_FACTOR_ROUNDING_POLICY"="PassThrough"\r\n')
        f.write('"QT_SCALE_FACTOR"=-\r\n')

        ks_settings = os.path.join(wineprefix, "drive_c", "users", "Public", "Documents", "KeyShot Studio", "KSSettings.xml")
        if os.path.isfile(ks_settings):
            xml_data = open(ks_settings, encoding="utf-8", errors="surrogateescape").read()
            xml_new = xml_data.replace('<disableUpdate bool="false"/>', '<disableUpdate bool="true"/>')
            if xml_new != xml_data:
                open(ks_settings, "w", encoding="utf-8", errors="surrogateescape").write(xml_new)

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

    f.write("\r\n[HKEY_CURRENT_USER\\Software\\Siemens\\Solid Edge\\Version 226\\ContextToolbar]\r\n")
    f.write('"SEFadingContextToolbar"=dword:00000000\r\n')

    f.write("\r\n[HKEY_CURRENT_USER\\Software\\Siemens\\Solid Edge\\Version 226\\DEBUG]\r\n")
    f.write('"ENABLE_QUICKBAR_TRANSLUCENCY"=dword:00000000\r\n')
    f.write('"DEC_NO_PERF_OPT"=-\r\n')

    f.write("\r\n[HKEY_CURRENT_USER\\Software\\Siemens\\Solid Edge\\Version 226\\UI\\MRU Options]\r\n")
    f.write('"Create Thumbnails In Thread"=dword:00000001\r\n')

    f.write("\r\n[HKEY_CURRENT_USER\\Software\\Siemens\\Solid Edge\\Version 226\\UI\\RadialMenu Options]\r\n")
    f.write('"Flash Delay"=dword:0000001e\r\n')
    f.write('"Flash Fade In"=dword:00000000\r\n')
    f.write('"Flash Fade Out"=dword:00000000\r\n')

    ett_val = "00000000" if os.environ.get("SE_ENHANCED_TOOLTIPS", "1") == "0" else "00000001"
    f.write("\r\n[HKEY_CURRENT_USER\\Software\\Siemens\\Solid Edge\\Version 226\\ToolbarSettings]\r\n")
    f.write('"ToolTips"=dword:00000001\r\n')
    f.write(f'"EnhancedToolTips"=dword:{ett_val}\r\n')

    f.write("\r\n[HKEY_CURRENT_USER\\Software\\Siemens\\Solid Edge\\Version 226\\Part\\Performance]\r\n")
    f.write('"EnableLocatePerformanceFix"=dword:00000001\r\n')

    f.write("\r\n[HKEY_CLASSES_ROOT\\.mp4]\r\n")
    f.write('@="mpeg4file"\r\n')
    f.write('"Content Type"="video/mp4"\r\n')
    f.write('"PerceivedType"="video"\r\n')

    f.write("\r\n[HKEY_CLASSES_ROOT\\.m4v]\r\n")
    f.write('"Content Type"="video/mp4"\r\n')
    f.write('"PerceivedType"="video"\r\n')

    f.write("\r\n[HKEY_CLASSES_ROOT\\.webm]\r\n")
    f.write('"Content Type"="video/webm"\r\n')
    f.write('"PerceivedType"="video"\r\n')

    f.write("\r\n[HKEY_CLASSES_ROOT\\.ogv]\r\n")
    f.write('"Content Type"="video/ogg"\r\n')
    f.write('"PerceivedType"="video"\r\n')

    for env_key, drv_dll, ver_sub, ver_dw in [
        ("Windows x64", "wineps.drv", "Version-3", "00000003"),
        ("Windows NT x86", "wineps.drv", "Version-3", "00000003"),
        ("Windows 4.0", "wineps16.drv", "Version-0", "00000000"),
    ]:
        f.write(f"\r\n[HKEY_LOCAL_MACHINE\\System\\CurrentControlSet\\Control\\Print\\Environments\\{env_key}\\Drivers\\{ver_sub}\\Siemens SE PDF Driver]\r\n")
        f.write(f'"Configuration File"="{drv_dll}"\r\n')
        f.write('"Data File"="seps2pdf.ppd"\r\n')
        f.write('"Datatype"="RAW"\r\n')
        f.write('"Dependent Files"=hex(7):00,00\r\n')
        f.write(f'"Driver"="{drv_dll}"\r\n')
        f.write('"Help File"=""\r\n')
        f.write('"Monitor"=""\r\n')
        f.write('"Print Processor"="winprint"\r\n')
        f.write(f'"Version"=dword:{ver_dw}\r\n')

    f.write("\r\n[HKEY_LOCAL_MACHINE\\System\\CurrentControlSet\\Control\\Print\\Printers\\Solid Edge PS Printer 3.0]\r\n")
    f.write('"Attributes"=dword:00000000\r\n')
    f.write('"Datatype"="RAW"\r\n')
    f.write('"Name"="Solid Edge PS Printer 3.0"\r\n')
    f.write('"Port"="FILE:"\r\n')
    f.write('"Print Processor"="wineps"\r\n')
    f.write('"Printer Driver"="Siemens SE PDF Driver"\r\n')
    f.write('"Status"=dword:04000000\r\n')

    f.write("\r\n[HKEY_LOCAL_MACHINE\\System\\CurrentControlSet\\Control\\Print\\Printers\\Solid Edge PS Printer 3.0\\PPD Overrides]\r\n")
    f.write('"DefaultPageSize"="A4"\r\n')
    f.write('"DefaultResolution"="1200dpi"\r\n')

    f.write("\r\n[HKEY_CURRENT_USER\\Software\\Siemens\\Solid Edge\\Version 226\\PrefSets\\Options-Save As PDF]\r\n")
    f.write('"PDF_PRINT_QUALITY_DPI"=dword:000004b0\r\n')

    f.write("\r\n[HKEY_CURRENT_USER\\Software\\Microsoft\\Windows NT\\CurrentVersion\\Devices]\r\n")
    f.write('"Solid Edge PS Printer 3.0"="wineps.drv,FILE:"\r\n')

    f.write("\r\n[HKEY_CURRENT_USER\\Software\\Microsoft\\Windows NT\\CurrentVersion\\PrinterPorts]\r\n")
    f.write('"Solid Edge PS Printer 3.0"="wineps.drv,FILE:,15,45"\r\n')

    tpl_unix = os.path.join(wineprefix, "drive_c", "Program Files", "Siemens", "Solid Edge 2026", "Template")
    if os.path.isdir(os.path.join(tpl_unix, std)):
        tpl_win = "C:\\\\Program Files\\\\Siemens\\\\Solid Edge 2026\\\\Template"
        std_lower = std.lower()
        f.write("\r\n[HKEY_CURRENT_USER\\Software\\Siemens\\Solid Edge\\Version 226\\Global\\Templates]\r\n")
        f.write(f'"Standard"="{std}"\r\n')
        f.write(f'"PartTradTemplate"="{tpl_win}\\\\{std}\\\\{std_lower} part.par"\r\n')
        f.write(f'"AsmTradTemplate"="{tpl_win}\\\\{std}\\\\{std_lower} assembly.asm"\r\n')
        f.write(f'"DraftTemplate"="{tpl_win}\\\\{std}\\\\{std_lower} draft.dft"\r\n')
        f.write(f'"PsmTradTemplate"="{tpl_win}\\\\{std}\\\\{std_lower} sheet metal.psm"\r\n')
        f.write(f'"WeldAsmTemplate"="{tpl_win}\\\\{std}\\\\{std_lower} weldment.asm"\r\n')
        if os.path.isfile(os.path.join(tpl_unix, "Symbol", f"{std_lower} symbol.dft")):
            f.write(f'"DraftSymbolTemplate"="{tpl_win}\\\\Symbol\\\\{std_lower} symbol.dft"\r\n')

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
for cand_exe in "$SE_ROOT/tools/init-se-printer.exe" "${SE_APP_RESOURCES:-}/init-se-printer.exe"; do
  if [ -f "$cand_exe" ]; then
    "$WINE" "$cand_exe" </dev/null >/dev/null 2>&1 || true
    break
  fi
done
if [ ! -f "$WINEPREFIX/drive_c/windows/system32/gecko/2.47.4/wine_gecko/xul.dll" ]; then
  for cand_msi in "$SE_ROOT/runtime/gecko/wine-gecko-2.47.4-x86_64.msi" "${SE_APP_RESOURCES:-}/wine-gecko-2.47.4-x86_64.msi"; do
    if [ -f "$cand_msi" ]; then
      "$WINE" msiexec /i "$cand_msi" /qn </dev/null >/dev/null 2>&1 || true
      break
    fi
  done
fi
GECKO_SCALE="${SE_GECKO_SCALE:-1.0}"
for _gecko_root in \
  "$WINEPREFIX/drive_c/windows/system32/gecko/2.47.4/wine_gecko" \
  "$WINEPREFIX/drive_c/windows/syswow64/gecko/2.47.4/wine_gecko"; do
  if [ -f "$_gecko_root/xul.dll" ]; then
    GECKO_PREF_DIR="$_gecko_root/defaults/pref"
    mkdir -p "$GECKO_PREF_DIR"
    cat > "$GECKO_PREF_DIR/se-video.js" <<JS
pref("media.hardware-video-decoding.enabled", false);
pref("media.wmf.skip-blacklist", true);
pref("media.autoplay.enabled", true);
pref("layout.css.devPixelsPerPx", "$GECKO_SCALE");
JS
  fi
done
"$WINESERVER" -w
printf '%s\n' "$STATE" > "$STAMP"
