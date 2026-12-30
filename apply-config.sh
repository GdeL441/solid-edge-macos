#!/usr/bin/env bash
# Applies MetalSharp Wine 17.0 DLLs (Mullion + WineMetalGL 4.9.1 + custom d2d1/opengl32),
# Retina UI / DPI, Selawik font metrics, Gecko 2.47.4, PDF printer, KeyShot, and snappy UI
# optimizations to $WINEPREFIX.
# Fast no-op when $WINEPREFIX/.se-config-state and all deployed DLLs already match.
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
PERF_PROFILE="${SE_PERF_PROFILE:-quality}"
ENHANCED_TOOLTIPS="${SE_ENHANCED_TOOLTIPS:-1}"
KEYSHOT_SCALE="${SE_KEYSHOT_SCALE:-2.5}"
[ "$KEYSHOT_SCALE" = "auto" ] && KEYSHOT_SCALE="2.5"
[ "$RETINA_UI" != "1" ] && KEYSHOT_SCALE="1"

USER_NAME="${SE_USER_NAME:-}"
USER_ORG="${SE_ORGANIZATION:-}"
SAFE_USER="${USER_NAME//[;$'\r\n']/}"
SAFE_ORG="${USER_ORG//[;$'\r\n']/}"
STATE="runtime=ms17;retina=${RETINA_UI};dpi=${DPI};fonts=selawik-v3;notch=y;ui=snappy-v17;pdf=v5;uprof=v1;boot=v1;buttons=v1;import=v1;ks=v7;ksscale=${KEYSHOT_SCALE};profile=${PERF_PROFILE};tier1=default;std=${SE_STANDARD:-ISO Metric};owner=${SAFE_USER};org=${SAFE_ORG}"
[ "$ENHANCED_TOOLTIPS" != "1" ] && STATE="${STATE};ett=${ENHANCED_TOOLTIPS}"
[ -n "${SE_GECKO_SCALE:-}" ] && STATE="${STATE};geckoscale=${SE_GECKO_SCALE}"
STAMP="$WINEPREFIX/.se-config-state"
FONTS_DIR="$WINEPREFIX/drive_c/windows/Fonts"
OLD_STATE="$(cat "$STAMP" 2>/dev/null || true)"

# Do not mutate Solid Edge / KeyShot HKCU keys or replace active DLLs while either app is running.
if pgrep -qf 'Program[/\\]Edge\.exe' || pgrep -qf 'KeyShot Studio[/\\]bin[/\\]keyshot\.exe'; then
  exit 0
fi

MS_CONTENTS="$(cd "$(dirname "$WINE")/.." && pwd)"
WINE_LIB="$MS_CONTENTS/lib/wine"
PD="$WINEPREFIX/drive_c/Program Files/Siemens/Solid Edge 2026/Program"
KS_BIN="$WINEPREFIX/drive_c/Program Files/KeyShot Studio/bin"
[ -f "$KS_BIN/keyshot.exe" ] && STATE="${STATE};ksinst=1"
# KeyShot's GPU mode (docs/keyshot-gpu.md): stand-ins for NVIDIA's libraries. They belong in
# Wine's own folder; nvcuda and nvoptix also in system32, where Wine looks for a file before it uses its own.
ks_gpu_files() { # file in keyshot-gpu/out|where it goes
  local f
  for f in cudart64_12 curand64_10 nvcuda nvoptix OpenImageDenoise; do echo "$f.dll|$WINE_LIB/x86_64-windows/$f.dll"; done
  for f in nvcuda nvoptix; do echo "$f.dll|$WINEPREFIX/drive_c/windows/system32/$f.dll"; done
}
ks_gpu_ours() { [ -f "$1" ] && head -c 128 "$1" | grep -qa 'se-keyshot-gpu'; } # has the mark that build.sh puts in
KS_GPU_HOME="${SE_KEYSHOT_GPU_HOME:-$SE_ROOT/keyshot-gpu}" # the app's launcher sets it: a folder of the user, not in the app
KS_GPU_DIR=""
if [ "${SE_KEYSHOT_GPU:-1}" = "1" ] && [ -f "$KS_BIN/keyshot.exe" ] && [ -x "$KS_GPU_HOME/prepare.sh" ] && \
   "$KS_GPU_HOME/prepare.sh" "$KS_BIN"; then # prepare.sh says why when it cannot work here
  KS_GPU_DIR="$KS_GPU_HOME/out"
  while IFS='|' read -r f dst; do
    if [ -e "$dst" ] && ! ks_gpu_ours "$dst"; then
      echo "KeyShot GPU mode stays off: $dst is there already and is not from keyshot-gpu." >&2
      KS_GPU_DIR=""
    fi
  done < <(ks_gpu_files)
fi
STATE="${STATE};ksgpu=${KS_GPU_DIR:-0}"
STL_INI="$WINEPREFIX/drive_c/Program Files/Siemens/Solid Edge 2026/Preferences/Translators/SESTL.ini"
[ -f "$STL_INI" ] && STATE="${STATE};stl=mm-v2"

# Prevent Wine's automatic wineboot --init on existing .NET 4.8 prefixes after a Wine runtime upgrade:
# wineboot's 32-bit Wow64Install pass hangs indefinitely under .NET 4.8 (see install.sh).
if [ -f "$WINEPREFIX/system.reg" ]; then
  WINE_INF="$MS_CONTENTS/share/wine/wine.inf"
  if [ -f "$WINE_INF" ]; then
    WINE_INF_MTIME="$(stat -f %m "$WINE_INF" 2>/dev/null || true)"
    CUR_TS="$(tr -d '\r\n' < "$WINEPREFIX/.update-timestamp" 2>/dev/null || true)"
    if [ -n "$WINE_INF_MTIME" ] && [ "$CUR_TS" != "disable" ] && [ "$CUR_TS" != "$WINE_INF_MTIME" ]; then
      printf '%s\r\n' "$WINE_INF_MTIME" > "$WINEPREFIX/.update-timestamp"
    fi
  fi
fi

WRAPPER_GL_SRC=""
for cand in "$SE_ROOT/opengl-wrapper/out/opengl32.dll" "${SE_APP_RESOURCES:-}/dlls/opengl32.dll"; do
  [ -f "$cand" ] && { WRAPPER_GL_SRC="$cand"; break; }
done
CUSTOM_D2D1_SRC=""
for cand in "$SE_ROOT/d2d1-build/out/d2d1.dll" "${SE_APP_RESOURCES:-}/dlls/d2d1.dll"; do
  [ -f "$cand" ] && { CUSTOM_D2D1_SRC="$cand"; break; }
done
KS_DWRITE_SRC=""
for cand in "$SE_ROOT/keyshot-fonts/out/dwrite.dll" "${SE_APP_RESOURCES:-}/dlls/dwrite.dll"; do
  [ -f "$cand" ] && { KS_DWRITE_SRC="$cand"; break; }
done
BACKEND_GL_SRC="$MS_CONTENTS/lib/winemetalgl/x86_64-windows/opengl32.dll"
WMGL_DLL_SRC="$WINE_LIB/x86_64-windows/winemetalgl.dll"

# Check if state stamp matches AND all deployed DLLs match source AND no legacy Mesa DLLs remain.
NEED_APPLY=0
if [ "$OLD_STATE" != "$STATE" ] || ! ls "$FONTS_DIR"/selawk*.ttf >/dev/null 2>&1; then
  NEED_APPLY=1
fi
for _alias in segoeui.ttf segoeuib.ttf segoeuil.ttf seguisb.ttf segoeuisl.ttf calibri.ttf calibrib.ttf; do
  [ -f "$FONTS_DIR/$_alias" ] || NEED_APPLY=1
done
unset _alias
if [ -d "$PD" ]; then
  [ -f "$PD/mesaogl32.dll" ] || [ -f "$PD/libgallium_wgl.dll" ] || [ -f "$PD/libglapi.dll" ] && NEED_APPLY=1
  [ -n "$WRAPPER_GL_SRC" ] && ! cmp -s "$WRAPPER_GL_SRC" "$PD/opengl32.dll" && NEED_APPLY=1
  [ -f "$BACKEND_GL_SRC" ] && ! cmp -s "$BACKEND_GL_SRC" "$PD/wmgl_opengl32.dll" && NEED_APPLY=1
fi
if [ -f "$WMGL_DLL_SRC" ] && ! cmp -s "$WMGL_DLL_SRC" "$WINEPREFIX/drive_c/windows/system32/winemetalgl.dll"; then
  NEED_APPLY=1
fi
if [ -n "$CUSTOM_D2D1_SRC" ] && ! cmp -s "$CUSTOM_D2D1_SRC" "$WINEPREFIX/drive_c/windows/system32/d2d1.dll"; then
  NEED_APPLY=1
fi
if [ -f "$KS_BIN/keyshot.exe" ]; then
  if [ -f "$KS_BIN/mesaogl32.dll" ] || [ -f "$KS_BIN/libgallium_wgl.dll" ] || [ -f "$KS_BIN/libglapi.dll" ] || \
     [ ! -f "$KS_BIN/opengl32.dll" ] || { [ -f "$BACKEND_GL_SRC" ] && ! cmp -s "$BACKEND_GL_SRC" "$KS_BIN/opengl32.dll"; } || \
     { [ -n "$KS_DWRITE_SRC" ] && ! cmp -s "$KS_DWRITE_SRC" "$KS_BIN/dwrite.dll"; } || \
     ! grep -qs 'fontengine=directwrite' "$KS_BIN/qt.conf" 2>/dev/null; then
    NEED_APPLY=1
  fi
fi
while IFS='|' read -r f dst; do
  if [ -n "$KS_GPU_DIR" ]; then
    cmp -s "$KS_GPU_DIR/$f" "$dst" || NEED_APPLY=1
  elif ks_gpu_ours "$dst"; then
    NEED_APPLY=1
  fi
done < <(ks_gpu_files)
for f in d3d10core.dll d3d11.dll dxgi.dll winemetal.dll; do
  [ -f "$MS_CONTENTS/lib/dxmt/x86_64-windows/$f" ] && ! cmp -s "$MS_CONTENTS/lib/dxmt/x86_64-windows/$f" "$WINEPREFIX/drive_c/windows/system32/$f" && NEED_APPLY=1
  [ -f "$MS_CONTENTS/lib/dxmt/i386-windows/$f" ] && ! cmp -s "$MS_CONTENTS/lib/dxmt/i386-windows/$f" "$WINEPREFIX/drive_c/windows/syswow64/$f" && NEED_APPLY=1
done
SPOOL_ROOT="$WINEPREFIX/drive_c/windows/system32/spool"
if [ -f "$WINE_LIB/x86_64-windows/wineps.drv" ]; then
  for dst in "$SPOOL_ROOT/drivers/x64/3/wineps.drv" "$SPOOL_ROOT/prtprocs/x64/wineps.drv"; do
    ! cmp -s "$WINE_LIB/x86_64-windows/wineps.drv" "$dst" && NEED_APPLY=1
  done
fi
if [ -f "$WINE_LIB/i386-windows/wineps.drv" ]; then
  for dst in "$SPOOL_ROOT/drivers/w32x86/3/wineps.drv" "$SPOOL_ROOT/prtprocs/w32x86/wineps.drv"; do
    ! cmp -s "$WINE_LIB/i386-windows/wineps.drv" "$dst" && NEED_APPLY=1
  done
fi
CONCRT_SYS="$WINEPREFIX/drive_c/windows/system32/concrt140.dll"
CONCRT_WV2=""
for _cand in "$WINEPREFIX/drive_c/Program Files (x86)/Microsoft/EdgeWebView/Application"/*/concrt140.dll; do
  [ -f "$_cand" ] && CONCRT_WV2="$_cand"
done
unset _cand
if [ -n "$CONCRT_WV2" ] && { [ ! -f "$CONCRT_SYS" ] || grep -qa 'Wine builtin DLL' "$CONCRT_SYS" 2>/dev/null; }; then
  NEED_APPLY=1
fi
if [ "$NEED_APPLY" = 0 ]; then
  exit 0
fi

# Stop any idle persistent wineserver so DLL deployment and regedit run on a clean non-persistent server
# and the trailing "wineserver -w" flushes registry hives immediately without waiting for the idle timer.
"$WINESERVER" -k >/dev/null 2>&1 || true
"$WINESERVER" -w >/dev/null 2>&1 || true

REVERT_TIER1=0
case "$OLD_STATE" in
  *tier1=v[0-9]*|*profile=fast*) REVERT_TIER1=1 ;;
esac

# Ensure Selawik TTF files exist in the prefix.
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

# Deploy opengl-wrapper + WineMetalGL 4.9.1 next to Edge.exe and remove any legacy Mesa DLLs.
if [ -d "$PD" ]; then
  rm -f "$PD/mesaogl32.dll" "$PD/libgallium_wgl.dll" "$PD/libglapi.dll"
  if [ -n "$WRAPPER_GL_SRC" ]; then
    cmp -s "$WRAPPER_GL_SRC" "$PD/opengl32.dll" || cp -f "$WRAPPER_GL_SRC" "$PD/opengl32.dll"
  fi
  if [ -f "$BACKEND_GL_SRC" ]; then
    cmp -s "$BACKEND_GL_SRC" "$PD/wmgl_opengl32.dll" || cp -f "$BACKEND_GL_SRC" "$PD/wmgl_opengl32.dll"
  fi
fi
if [ -f "$WMGL_DLL_SRC" ]; then
  cmp -s "$WMGL_DLL_SRC" "$WINEPREFIX/drive_c/windows/system32/winemetalgl.dll" || \
    cp -f "$WMGL_DLL_SRC" "$WINEPREFIX/drive_c/windows/system32/winemetalgl.dll"
fi

# Deploy WineMetalGL directly for KeyShot Studio (without Solid Edge's CAD opengl-wrapper).
if [ -f "$KS_BIN/keyshot.exe" ]; then
  rm -f "$KS_BIN/mesaogl32.dll" "$KS_BIN/libgallium_wgl.dll" "$KS_BIN/libglapi.dll"
  if [ -f "$BACKEND_GL_SRC" ]; then
    cmp -s "$BACKEND_GL_SRC" "$KS_BIN/opengl32.dll" || cp -f "$BACKEND_GL_SRC" "$KS_BIN/opengl32.dll"
  fi
  # Even letter spacing at SE_KEYSHOT_SCALE (docs/keyshot-fonts.md).
  if [ -n "$KS_DWRITE_SRC" ]; then
    cmp -s "$KS_DWRITE_SRC" "$KS_BIN/dwrite.dll" || cp -f "$KS_DWRITE_SRC" "$KS_BIN/dwrite.dll"
  fi
  # Use Qt's native DirectWrite engine for fractional subpixel positioning and OpenType GPOS kerning at HiDPI.
  cat > "$KS_BIN/qt.conf" <<'QTCONF'
[Platforms]
WindowsArguments = fontengine=directwrite
QTCONF
fi

# KeyShot's GPU mode on or off.
while IFS='|' read -r f dst; do
  if [ -n "$KS_GPU_DIR" ]; then
    cmp -s "$KS_GPU_DIR/$f" "$dst" || { cp -f "$KS_GPU_DIR/$f" "$dst.new" && mv -f "$dst.new" "$dst"; }
  elif ks_gpu_ours "$dst"; then
    rm -f "$dst"
  fi
done < <(ks_gpu_files)

# Sync Mullion (D3D10/D3D11/DXGI -> Metal) DLLs for Direct2D SVG rasterization.
for f in d3d10core.dll d3d11.dll dxgi.dll winemetal.dll; do
  [ -f "$MS_CONTENTS/lib/dxmt/x86_64-windows/$f" ] && {
    cmp -s "$MS_CONTENTS/lib/dxmt/x86_64-windows/$f" "$WINEPREFIX/drive_c/windows/system32/$f" || \
      cp -f "$MS_CONTENTS/lib/dxmt/x86_64-windows/$f" "$WINEPREFIX/drive_c/windows/system32/$f"
  }
  [ -f "$MS_CONTENTS/lib/dxmt/i386-windows/$f" ] && {
    cmp -s "$MS_CONTENTS/lib/dxmt/i386-windows/$f" "$WINEPREFIX/drive_c/windows/syswow64/$f" || \
      cp -f "$MS_CONTENTS/lib/dxmt/i386-windows/$f" "$WINEPREFIX/drive_c/windows/syswow64/$f"
  }
done

# Ensure native Microsoft concrt140.dll is present for Edge.exe (avoids builtin ConcRT spin-wait livelock).
if [ -n "$CONCRT_WV2" ] && { [ ! -f "$CONCRT_SYS" ] || grep -qa 'Wine builtin DLL' "$CONCRT_SYS" 2>/dev/null; }; then
  mkdir -p "$(dirname "$CONCRT_SYS")"
  cp -f "$CONCRT_WV2" "$CONCRT_SYS"
fi

# Sync custom SVG-cached d2d1.dll.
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

# Sync MetalSharp Wine 17.0 wineps.drv into spool driver and print processor directories.
if [ -f "$WINE_LIB/x86_64-windows/wineps.drv" ]; then
  for dst_dir in "$SPOOL_ROOT/drivers/x64/3" "$SPOOL_ROOT/prtprocs/x64"; do
    mkdir -p "$dst_dir"
    cmp -s "$WINE_LIB/x86_64-windows/wineps.drv" "$dst_dir/wineps.drv" || \
      cp -f "$WINE_LIB/x86_64-windows/wineps.drv" "$dst_dir/wineps.drv"
  done
fi
if [ -f "$WINE_LIB/i386-windows/wineps.drv" ]; then
  for dst_dir in "$SPOOL_ROOT/drivers/w32x86/3" "$SPOOL_ROOT/prtprocs/w32x86"; do
    mkdir -p "$dst_dir"
    cmp -s "$WINE_LIB/i386-windows/wineps.drv" "$dst_dir/wineps.drv" || \
      cp -f "$WINE_LIB/i386-windows/wineps.drv" "$dst_dir/wineps.drv"
  done
fi

REG_TMP="$(mktemp /tmp/se-config.XXXXXX)"
trap 'rm -f "$REG_TMP"' EXIT

PY=(python3)
[ -d /Library/Apple/usr/libexec/oah ] && PY=(arch -arm64 python3)

# STL files in millimetres instead of inches, for opening and saving (docs/file-import.md). Only once per prefix and only where
# the value is still "Inch", so a unit chosen later stays. The original is kept as SESTL.ini.orig.
# Opening needs the plural "Millimeters": Solid Edge reads any name it doesn't know, "Millimeter" too, as inches. Saving needs
# the singular. mm-v1 wrote the singular for both, which is corrected here.
case "$OLD_STATE" in
  *";stl=mm-v2"*) ;;
  *)
    STL_FROM=new
    case "$OLD_STATE" in *";stl=mm-v1"*) STL_FROM=mm-v1 ;; esac
    if [ -f "$STL_INI" ]; then
      "${PY[@]}" -I - "$STL_INI" "$STL_FROM" <<'PY' || echo "Warning: could not set the STL unit to millimetres" >&2
import os, re, shutil, sys

path = sys.argv[1]
old = open(path, "rb").read()
if sys.argv[2] == "mm-v1":
    new = re.sub(rb"(?m)^(Import Units=)Millimeter(?=[ \t\r]*$)", rb"\1Millimeters", old)
else:
    new = re.sub(rb"(?m)^(Import Units=)Inch(?=[ \t\r]*$)", rb"\1Millimeters", old)
    new = re.sub(rb"(?m)^(Export Units=)Inch(?=[ \t\r]*$)", rb"\1Millimeter", new)
if new != old:
    if not os.path.exists(path + ".orig"):
        shutil.copy2(path, path + ".orig")
    tmp = path + ".tmp"
    with open(tmp, "wb") as f:
        f.write(new)
    shutil.copymode(path, tmp)
    os.replace(tmp, path)
PY
    fi
    ;;
esac

# Selected buttons pale blue with a dark blue border, as on Windows. Wine's theme paints a pressed button solid blue with white
# text, and Solid Edge's command bars show which button is selected that way. Only the prefix's copy of the theme changes.
THEME="$WINEPREFIX/drive_c/windows/resources/themes/aero/aero.msstyles"
if [ -f "$THEME" ]; then
  "${PY[@]}" -I - "$THEME" <<'PY' || echo "Warning: could not change the colour of selected buttons" >&2
import os, struct, sys, tempfile

path = sys.argv[1]
data = bytearray(open(path, "rb").read())
BLUE, FILL, EDGE = (0xFF, 0x79, 0x29), (0xF7, 0xE4, 0xCC), (0x99, 0x54, 0x00)      # b, g, r: 2979FF, CCE4F7, 005499
W, H, STATES, PRESSED = 22, 138, 6, 2                                             # blue_button.bmp: 6 states, one below the other
done = 0
head = struct.pack("<IiiHH", 124, W, H, 1, 32)
at = data.find(head)
while at >= 0:
    pix, high = at + 124, H // STATES
    size = struct.unpack_from("<I", data, at + 20)[0]
    def px(x, y):                                                                 # y from the top; rows are stored upwards
        return pix + ((H - 1 - y) * W + x) * 4
    top = PRESSED * high
    if size == W * H * 4 and tuple(data[px(W // 2, top + high // 2):][:3]) == BLUE:
        for y in range(high):
            for x in range(W):
                p = px(x, top + y)
                edge = x in (0, W - 1) or y in (0, high - 1) or (x in (1, W - 2) and y in (1, high - 2))
                data[p:p + 3] = bytes(EDGE if edge else FILL)
        done += 1
    at = data.find(head, at + 4)
for enc in ("utf-16-le", "latin-1"):
    sect = "[Button.Pushbutton(Pressed)]".encode(enc)
    old, new = "TextColor = 255 255 255".encode(enc), "TextColor = 0 0 0      ".encode(enc)
    at = data.find(sect)
    if at >= 0 and data[at + len(sect):at + len(sect) + 8 + len(old)].find(old) >= 0:
        p = data.index(old, at)
        data[p:p + len(old)] = new
# not found: another version of the theme, or done before
if done:
    fd, tmp = tempfile.mkstemp(dir=os.path.dirname(path))
    with os.fdopen(fd, "wb") as f:
        f.write(data)
    os.chmod(tmp, os.stat(path).st_mode & 0o777)
    os.replace(tmp, path)
PY
fi

"${PY[@]}" -I - "$DPI" "$MAC_RETINA" "$FONTS_DIR" "$REG_TMP" "$REVERT_TIER1" "$PERF_PROFILE" "$WINEPREFIX" "${SE_STANDARD:-ISO Metric}" "$KEYSHOT_SCALE" "$USER_NAME" "$USER_ORG" "$OLD_STATE" "$KS_GPU_DIR" <<'PY'
import glob, os, struct, sys

dpi = int(sys.argv[1])
mac_retina = sys.argv[2]
fonts_dir = sys.argv[3]
out_reg = sys.argv[4]
revert_tier1 = sys.argv[5] == "1"
perf_profile = sys.argv[6]
wineprefix = sys.argv[7]
std = sys.argv[8]
ks_scale = sys.argv[9]
user_name = sys.argv[10].strip()
user_org = sys.argv[11].strip()
old_state = sys.argv[12]
ks_gpu_dir = sys.argv[13]

def reg_escape(s):
    return s.replace("\\", "\\\\").replace('"', '\\"')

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
    # LOGFONTW = 28 bytes header + 32 WCHAR (64 bytes) = 92 bytes.
    # Wine win32u caches WindowMetrics at 96-DPI base values and scales by target_dpi / 96.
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

def ttf_checksum(blob):
    pad = (-len(blob)) % 4
    if pad:
        blob = blob + b"\x00" * pad
    words = struct.unpack(f">{len(blob) // 4}I", blob)
    return sum(words) & 0xFFFFFFFF

def make_ttf_alias(src_path, dst_path, family_name, ps_prefix, weight_override=None):
    data = open(src_path, "rb").read()
    sfnt_ver = data[:4]
    num_tables = struct.unpack_from(">H", data, 4)[0]
    tables = {}
    for i in range(num_tables):
        tag, _, off, length = struct.unpack_from(">4sIII", data, 12 + i * 16)
        tables[tag] = data[off : off + length]

    name_data = tables[b"name"]
    fmt, count, str_off = struct.unpack_from(">HHH", name_data, 0)
    if fmt != 0:
        raise ValueError(f"Unsupported name table format {fmt} in {src_path}")
    records = []
    pool = bytearray()
    pool_offsets = {}
    for i in range(count):
        pid, eid, lid, nid, length, off = struct.unpack_from(">HHHHHH", name_data, 6 + i * 12)
        raw = name_data[str_off + off : str_off + off + length]
        if nid in (1, 3, 4, 6, 16) and pid in (1, 3):
            enc = "utf-16be" if pid == 3 else "mac_roman"
            text = raw.decode(enc, "strict")
            repl = ps_prefix if nid == 6 else family_name
            raw = text.replace("Selawik", repl).encode(enc)
        if raw not in pool_offsets:
            pool_offsets[raw] = len(pool)
            pool.extend(raw)
        records.append((pid, eid, lid, nid, len(raw), pool_offsets[raw]))
    records.sort(key=lambda r: (r[0], r[1], r[2], r[3]))
    new_str_off = 6 + len(records) * 12
    new_name = bytearray(struct.pack(">HHH", 0, len(records), new_str_off))
    for rec in records:
        new_name.extend(struct.pack(">HHHHHH", *rec))
    new_name.extend(pool)
    tables[b"name"] = bytes(new_name)

    if weight_override is not None and b"OS/2" in tables:
        os2 = bytearray(tables[b"OS/2"])
        struct.pack_into(">H", os2, 4, weight_override)
        tables[b"OS/2"] = bytes(os2)

    head = bytearray(tables[b"head"])
    head[8:12] = b"\x00\x00\x00\x00"
    tables[b"head"] = bytes(head)

    tags = sorted(tables.keys())
    nt = len(tags)
    max_pow2 = 1 << (nt.bit_length() - 1)
    search_range = max_pow2 * 16
    entry_selector = max_pow2.bit_length() - 1
    range_shift = nt * 16 - search_range

    out = bytearray(struct.pack(">4sHHHH", sfnt_ver, nt, search_range, entry_selector, range_shift))
    dir_start = len(out)
    out.extend(b"\x00" * (nt * 16))
    head_offset = None
    for i, tag in enumerate(tags):
        raw_tbl = tables[tag]
        tbl_len = len(raw_tbl)
        tbl_off = len(out)
        if tag == b"head":
            head_offset = tbl_off
        tbl_csum = ttf_checksum(raw_tbl)
        struct.pack_into(">4sIII", out, dir_start + i * 16, tag, tbl_csum, tbl_off, tbl_len)
        out.extend(raw_tbl)
        pad = (-tbl_len) % 4
        if pad:
            out.extend(b"\x00" * pad)

    if head_offset is not None:
        adj = (0xB1B0AFBA - ttf_checksum(bytes(out))) & 0xFFFFFFFF
        struct.pack_into(">I", out, head_offset + 8, adj)

    payload = bytes(out)
    if os.path.isfile(dst_path) and open(dst_path, "rb").read() == payload:
        return
    tmp_path = dst_path + ".tmp"
    with open(tmp_path, "wb") as tf:
        tf.write(payload)
    os.replace(tmp_path, dst_path)

font_aliases = [
    ("selawk.ttf",   "segoeui.ttf",   "Segoe UI", "SegoeUI", None),
    ("selawkb.ttf",  "segoeuib.ttf",  "Segoe UI", "SegoeUI", None),
    ("selawkl.ttf",  "segoeuil.ttf",  "Segoe UI", "SegoeUI", None),
    ("selawksb.ttf", "seguisb.ttf",   "Segoe UI", "SegoeUI", None),
    ("selawksl.ttf", "segoeuisl.ttf", "Segoe UI", "SegoeUI", 350),
    ("selawk.ttf",   "calibri.ttf",   "Calibri",  "Calibri", None),
    ("selawkb.ttf",  "calibrib.ttf",  "Calibri",  "Calibri", None),
]
generated_aliases = []
for src_name, dst_name, family_name, ps_prefix, weight_override in font_aliases:
    src_path = os.path.join(fonts_dir, src_name)
    dst_path = os.path.join(fonts_dir, dst_name)
    if os.path.isfile(src_path):
        make_ttf_alias(src_path, dst_path, family_name, ps_prefix, weight_override)
        generated_aliases.append(dst_path)

font_entries = []
for p in sorted(glob.glob(os.path.join(fonts_dir, "selawk*.ttf"))) + generated_aliases:
    fn = os.path.basename(p)
    full = read_ttf_full_name(p) or os.path.splitext(fn)[0]
    font_entries.append((f"{full} (TrueType)", fn))

with open(out_reg, "w", encoding="utf-16") as f:
    f.write("Windows Registry Editor Version 5.00\r\n\r\n")

    if user_name or user_org:
        esc_name = reg_escape(user_name)
        esc_org = reg_escape(user_org)
        for key in (
            "HKEY_LOCAL_MACHINE\\Software\\Siemens\\Solid Edge",
            "HKEY_LOCAL_MACHINE\\Software\\Siemens\\Solid Edge\\Version 226\\CurrentVersion",
        ):
            f.write(f"[{key}]\r\n")
            if user_name:
                f.write(f'"Owner"="{esc_name}"\r\n')
            if user_org:
                f.write(f'"Company"="{esc_org}"\r\n')
            f.write("\r\n")
        for key in (
            "HKEY_LOCAL_MACHINE\\Software\\Microsoft\\Windows NT\\CurrentVersion",
            "HKEY_LOCAL_MACHINE\\Software\\Microsoft\\Windows\\CurrentVersion",
            "HKEY_LOCAL_MACHINE\\Software\\Wow6432Node\\Microsoft\\Windows NT\\CurrentVersion",
            "HKEY_LOCAL_MACHINE\\Software\\Wow6432Node\\Microsoft\\Windows\\CurrentVersion",
        ):
            f.write(f"[{key}]\r\n")
            if user_name:
                f.write(f'"RegisteredOwner"="{esc_name}"\r\n')
            if user_org:
                f.write(f'"RegisteredOrganization"="{esc_org}"\r\n')
            f.write("\r\n")
        if user_name:
            initials = "".join(part[0].upper() for part in user_name.split() if part)[:4]
            f.write("[HKEY_CURRENT_USER\\Software\\Siemens\\Solid Edge\\Version 226\\PrefSets\\Options-UserInfo]\r\n")
            f.write(f'"Name"="{esc_name}"\r\n')
            f.write(f'"Initials"="{reg_escape(initials)}"\r\n\r\n')
            f.write("[HKEY_CURRENT_USER\\Software\\Siemens\\Solid Edge\\Version 226\\Global]\r\n")
            f.write('"Add user profile information to Solid Edge Documents"=dword:00000001\r\n\r\n')

    f.write("[HKEY_CURRENT_USER\\Software\\Wine\\Mac Driver]\r\n")
    f.write(f'"RetinaMode"="{mac_retina}"\r\n')
    f.write('"UseNotchArea"="y"\r\n\r\n')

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
    f.write('"concrt140"="native,builtin"\r\n')
    f.write('"ieframe"=-\r\n')
    f.write('"mshtml"=-\r\n')
    f.write('"winemetalgl"="builtin"\r\n')

    if has_ks:
        f.write("\r\n[HKEY_CURRENT_USER\\Software\\Wine\\AppDefaults\\keyshot.exe\\DllOverrides]\r\n")
        f.write('"opengl32"="native,builtin"\r\n')
        f.write('"winemetalgl"="builtin"\r\n')
        f.write('"dwrite"="native,builtin"\r\n')
        if ks_gpu_dir:
            # GPU mode: our stand-ins for NVIDIA's CUDA and OptiX (docs/keyshot-gpu.md), for keyshot.exe only.
            for lib in ("nvcuda", "nvoptix", "cudart64_12", "curand64_10", "OpenImageDenoise"):
                f.write(f'"{lib}"="builtin"\r\n')
        else:
            # Bypass NVIDIA CUDA/OptiX probes so KeyShot selects AVX2 CPU path tracing immediately.
            f.write('"nvcuda"=""\r\n')
            f.write('"nvoptix"=""\r\n')
            for lib in ("cudart64_12", "curand64_10", "OpenImageDenoise"):
                f.write(f'"{lib}"=-\r\n')

        for hive in ("HKEY_LOCAL_MACHINE", "HKEY_CURRENT_USER"):
            f.write(f"\r\n[{hive}\\SOFTWARE\\Luxion]\r\n")
            f.write('"KeyShotVersion"="KeyShot"\r\n')
            f.write('"KeyShotActivePath"="C:\\\\Program Files\\\\KeyShot Studio\\\\bin"\r\n')
            f.write(f"\r\n[{hive}\\SOFTWARE\\Luxion\\KeyShot]\r\n")
            f.write('"BinFolder"="C:\\\\Program Files\\\\KeyShot Studio\\\\bin"\r\n')
            f.write('"BinName"="C:\\\\Program Files\\\\KeyShot Studio\\\\bin\\\\keyshot.exe"\r\n')
            f.write('"CurrentVersion"="14.0.1.2"\r\n')
            f.write('"LiveLinkPort"=dword:00000c45\r\n')

        # Pass Qt HiDPI scale factors via HKCU\Environment so MetalSharp's Unix env filter cannot strip them.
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
    f.write('"d3d10core"="native,builtin"\r\n')
    f.write('"d3d11"="native,builtin"\r\n')
    f.write('"dxgi"="native,builtin"\r\n')
    f.write('"winemetal"="native,builtin"\r\n')
    f.write('"winemenubuilder.exe"=""\r\n')
    for lib in ("nvcuda", "nvoptix"):  # with GPU mode on, all programs but keyshot.exe still find no NVIDIA card
        f.write(f'"{lib}"=""\r\n' if ks_gpu_dir else f'"{lib}"=-\r\n')
    if ks_gpu_dir:
        f.write("\r\n[HKEY_CURRENT_USER\\Software\\KeyShotGpu]\r\n")
        f.write(f'"KSGPU_DIR"="{reg_escape(ks_gpu_dir)}"\r\n')
    else:
        f.write("\r\n[-HKEY_CURRENT_USER\\Software\\KeyShotGpu]\r\n")

    f.write("\r\n[HKEY_CURRENT_USER\\Software\\Siemens\\Solid Edge\\Version 226\\ContextToolbar]\r\n")
    f.write('"SEFadingContextToolbar"=dword:00000000\r\n')

    f.write("\r\n[HKEY_CURRENT_USER\\Software\\Siemens\\Solid Edge\\Version 226\\DEBUG]\r\n")
    f.write('"ENABLE_QUICKBAR_TRANSLUCENCY"=dword:00000000\r\n')
    f.write('"DEC_NO_PERF_OPT"=-\r\n')
    # Wine's StgOpenStorageOnILockBytes returns STG_E_INVALIDHEADER where Solid Edge expects STG_E_FILEALREADYEXISTS,
    # so opening STEP/Creo files ended in "Template Not Found". 0 = use StgOpenStorage (docs/file-import.md).
    f.write('"UseILockByte"=dword:00000000\r\n')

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
    f.write('"DefaultResolution"=-\r\n')

    has_global_pdf_dpi = False
    user_reg_path = os.path.join(wineprefix, "user.reg")
    if os.path.isfile(user_reg_path):
        in_global = False
        with open(user_reg_path, "r", encoding="utf-8", errors="replace") as ur:
            for line in ur:
                s = line.strip()
                if s.startswith("["):
                    in_global = s.startswith("[Software\\\\Siemens\\\\Solid Edge\\\\Version 226\\\\Global]")
                elif in_global and s.startswith('"PDF_PRINT_QUALITY_DPI"='):
                    has_global_pdf_dpi = True
                    break

    f.write("\r\n[HKEY_CURRENT_USER\\Software\\Siemens\\Solid Edge\\Version 226\\PrefSets\\Options-Save As PDF]\r\n")
    f.write('"PDF_PRINT_QUALITY_DPI"=-\r\n')

    f.write("\r\n[HKEY_CURRENT_USER\\Software\\Siemens\\Solid Edge\\Version 226\\Global]\r\n")
    f.write('"Enable Product Excellence Program"=dword:00000000\r\n')
    if not has_global_pdf_dpi or not old_state or "pdf=v3" in old_state or "pdf=v4" in old_state:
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
for gecko_root in \
  "$WINEPREFIX/drive_c/windows/system32/gecko/2.47.4/wine_gecko" \
  "$WINEPREFIX/drive_c/windows/syswow64/gecko/2.47.4/wine_gecko"; do
  if [ -f "$gecko_root/xul.dll" ]; then
    mkdir -p "$gecko_root/defaults/pref"
    cat > "$gecko_root/defaults/pref/se-video.js" <<JS
pref("media.hardware-video-decoding.enabled", false);
pref("media.wmf.skip-blacklist", true);
pref("media.autoplay.enabled", true);
pref("layout.css.devPixelsPerPx", "$GECKO_SCALE");
JS
  fi
done
"$WINESERVER" -w
printf '%s\n' "$STATE" > "$STAMP"
