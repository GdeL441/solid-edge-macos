#!/usr/bin/env bash
# Tests Solid Edge's 3D viewport with Mesa for Windows (pal1000/mesa-dist-win 26.2.4, runtime/mesa/) instead of
# Wine's opengl32 – for Edge.exe only (DLLs next to Edge.exe + AppDefaults override).
#
#   ./mesa-test.sh llvmpipe [sec]   CPU renderer (OpenGL 4.5 compatibility) – diagnostics only
#   ./mesa-test.sh zink [sec]       GPU: OpenGL via Vulkan (winevulkan → MoltenVK → Metal), version overridden
#   ./mesa-test.sh aus              remove Mesa, revert to Wine's opengl32
#
# Directly opens the part template of the configured standard so a 3D viewport is created immediately.
# Solid Edge stays open afterwards (for screenshots); to stop: ./mesa-test.sh stopp
set -uo pipefail
source "$(dirname "$0")/env.sh"

MODUS="${1:-llvmpipe}"
WARTE="${2:-90}"
PD="$(dirname "$SE_EXE")"
MESA="${MESA_DIR:-$SE_ROOT/runtime/mesa-22.0.3-p}/x64"   # active build (Zink + sampler patch)
SHADER_UNIX="$WINEPREFIX/drive_c/shaders"
LOG="$SE_LOGS/mesa-$MODUS$([ "${TRACE:-0}" = 1 ] && echo -trace)$([ "${MESA_PATCH:-0}" = 1 ] && echo -patch)$([ -n "${MESA_DIR:-}" ] && echo "-$(basename "$MESA_DIR")").log"
OVR='HKCU\Software\Wine\AppDefaults\Edge.exe\DllOverrides'

# Detach all Wine calls from the console: otherwise the spawned wineserver inherits stdout,
# and e.g. "./mesa-test.sh … | tail" would never terminate.
w()  { "$WINE" "$@" </dev/null >/dev/null 2>&1; }
ws() { "$WINESERVER" "$@" </dev/null >/dev/null 2>&1; }

ws -k || true
sleep 1

case "$MODUS" in
  stopp) exit 0 ;;
  aus)
    rm -f "$PD/opengl32.dll" "$PD/libgallium_wgl.dll" "$PD/libglapi.dll"
    w reg delete "$OVR" /v opengl32 /f || true
    w reg delete 'HKCU\Software\Wine\Debug' /v RelayInclude /f || true
    ws -w
    echo "Mesa removed."
    exit 0 ;;
  llvmpipe)
    export GALLIUM_DRIVER=llvmpipe ;;
  zink)
    export GALLIUM_DRIVER=zink
    # Assumption: Solid Edge does not actually use geometry/tessellation shaders, so reporting the version suffices.
    export MESA_GL_VERSION_OVERRIDE="${MESA_GL_VERSION_OVERRIDE:-4.4COMPAT}"
    export MESA_GLSL_VERSION_OVERRIDE="${MESA_GLSL_VERSION_OVERRIDE:-440}"
    export MESA_LOADER_DRIVER_OVERRIDE=zink ;;
  *) echo "Unknown mode: $MODUS" >&2; exit 2 ;;
esac

cp "$MESA/opengl32.dll" "$PD/"
# Mesa up to 23.x puts GL entry points in libglapi.dll; newer builds no longer have it.
rm -f "$PD/libglapi.dll"; [ -f "$MESA/libglapi.dll" ] && cp "$MESA/libglapi.dll" "$PD/"
if [ "${MESA_PATCH:-0}" = 1 ]; then
  # Stop rejecting a second SetPixelFormat on the same window (see patches/patch-mesa-setpixelformat.py).
  [ -f "$MESA/libgallium_wgl.patched.dll" ] || \
    python3 -I "$SE_ROOT/patches/patch-mesa-setpixelformat.py" "$MESA/libgallium_wgl.dll" "$MESA/libgallium_wgl.patched.dll"
  cp "$MESA/libgallium_wgl.patched.dll" "$PD/libgallium_wgl.dll"
else
  cp "$MESA/libgallium_wgl.dll" "$PD/"
fi
w reg add "$OVR" /v opengl32 /t REG_SZ /d "native,builtin" /f
# MESA_WRAPPER=1: opengl32 wrapper (opengl-wrapper/) for OpenGL in memory DCs (view cube, SaveAsImage);
# Mesa's own opengl32 is then placed next to it as mesaogl32.dll.
rm -f "$PD/mesaogl32.dll"
if [ "${MESA_WRAPPER:-0}" = 1 ]; then
  cp "$SE_ROOT/opengl-wrapper/out/opengl32.dll" "$SE_ROOT/opengl-wrapper/out/mesaogl32.dll" "$PD/"
fi

# TRACE=1: logs (RELAY_INCLUDE or) pixel format calls (gdi32 → opengl32) including return values.
DBG="err+all,fixme-all,-ole,-dbghelp,-ntlm,-kerberos,-d2d,-ntdll"
# WINEDEBUG_EXTRA: additional channels, e.g. "+fps,warn+vulkan,+macdrv" (present rate, swapchain warnings, Mac views)
[ -n "${WINEDEBUG_EXTRA:-}" ] && DBG="$DBG,$WINEDEBUG_EXTRA"
if [ "${TRACE:-0}" = 1 ]; then
  w reg add 'HKCU\Software\Wine\Debug' /v RelayInclude /t REG_SZ \
    /d "${RELAY_INCLUDE:-gdi32.ChoosePixelFormat;gdi32.SetPixelFormat;gdi32.GetPixelFormat;gdi32.DescribePixelFormat;gdi32.SwapBuffers;user32.GetDC;user32.ReleaseDC}" /f
  DBG="$DBG,+relay,+loaddll"
else
  w reg delete 'HKCU\Software\Wine\Debug' /v RelayInclude /f || true
fi
mkdir -p "$SHADER_UNIX"
find "$SHADER_UNIX" -type f -name '*.shader_test' -delete

export MESA_SHADER_CAPTURE_PATH='C:\shaders'
export GALLIUM_HUD="${GALLIUM_HUD:-fps,cpu}"     # 3D viewport overlay: shows Mesa is rendering + performance
export MESA_DEBUG=1

# SE_TESTDATEI: open a different document, e.g. a sample part with geometry from Training\ (block.par, long_arm.par …).
TEIL="${SE_TESTDATEI:-C:\\Program Files\\Siemens\\Solid Edge 2026\\Template\\$SE_STANDARD\\$(echo "$SE_STANDARD" | tr '[:upper:]' '[:lower:]') part.par}"
echo "Starting Solid Edge with Mesa/$MODUS, opening: $TEIL"
# Also detach the background subshell from the console, otherwise it keeps the pipe to "| tail" open until Solid Edge exits.
( cd "$PD" && WINEDEBUG="$DBG" nohup "$WINE" "$SE_EXE" "$TEIL" </dev/null >"$LOG" 2>&1 & ) </dev/null >/dev/null 2>&1

for _ in $(seq "$WARTE"); do
  sleep 1
  grep -aq 'Unhandled' "$LOG" 2>/dev/null && break
done

echo "--- Result after ${WARTE}s ---"
if pgrep -qf 'Program/Edge\.exe'; then echo "Edge.exe is running"; else echo "Edge.exe is NOT running"; fi
echo "Loaded Mesa DLLs next to Edge.exe: $(ls "$PD" | grep -ciE '^(opengl32|libgallium_wgl)\.dll$')/2"
echo "--- Notable lines in log ($LOG) ---"
grep -av '^	\|mvk-info\|mvk-warn\|^info' "$LOG" | grep -aiE 'mesa|zink|llvmpipe|gallium|MESA_|GL_|glsl|shader|Unhandled|vulkan|error' | sort | uniq -c | sort -rn | head -25
if [ "${TRACE:-0}" = 1 ]; then
  echo "--- PixelFormat calls (first 40) ---"
  grep -aE 'PixelFormat|SwapBuffers' "$LOG" | grep -aE 'Call|Ret' | head -40
  echo "--- Which opengl32 loaded? ---"
  grep -aiE 'Loaded.*(opengl32|libgallium)' "$LOG" | head -5
fi
N=$(find "$SHADER_UNIX" -name '*.shader_test' | wc -l | tr -d ' ')
echo "--- Captured shaders: $N ---"
if [ "$N" -gt 0 ]; then
  echo "GLSL versions:"; grep -ahoE '^#version [0-9]+( [a-z]+)?' "$SHADER_UNIX"/*.shader_test | sort | uniq -c
  echo "Shader stages:";  grep -ahoE '^\[(vertex|fragment|geometry|tessellation [a-z]+|compute) shader\]' "$SHADER_UNIX"/*.shader_test | sort | uniq -c
  echo "Geometry/Tess hints:"; grep -alE 'EmitVertex|layout ?\( ?(triangles|lines|points)|gl_TessLevel|layout ?\( ?vertices' "$SHADER_UNIX"/*.shader_test | wc -l
  echo "GL version per shader_test header:"; grep -ahE '^GL(SL)? >= ' "$SHADER_UNIX"/*.shader_test | sort | uniq -c
fi
if [ -n "${WINEDEBUG_EXTRA:-}" ]; then
  echo "--- Present rate (+fps, last 8) ---"
  grep -a 'trace:fps' "$LOG" | tail -8
  echo "--- Vulkan warnings (warn+vulkan) ---"
  grep -a 'warn:vulkan' "$LOG" | sed -E 's/^[0-9a-f]{4}://' | sort | uniq -c | sort -rn | head -10
  echo "--- Mac driver: client surfaces / window rects ---"
  grep -aE 'trace:macdrv:macdrv_client_surface|trace:win:client_surface_create|created [0-9a-f]+/' "$LOG" | sed -E 's/^[0-9a-f]{4}://' | sort | uniq -c | head -15
fi
echo "Solid Edge remains open – take a screenshot, then run: ./mesa-test.sh stopp"
