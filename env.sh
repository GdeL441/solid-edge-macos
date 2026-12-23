# Shared environment for the Solid Edge 2026 MetalSharp Wine 17.0 runtime.
# Sourced by install.sh, start.sh, apply-config.sh, build-dmg.sh, and helper scripts.

SE_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# Load config.conf while preserving any explicit caller-supplied environment overrides.
_OVR_PREFIX="${WINEPREFIX-}"
_OVR_PERF_PROFILE="${SE_PERF_PROFILE-}"
_OVR_RETINA_UI="${SE_RETINA_UI-}"
_OVR_DPI="${SE_DPI-}"
_OVR_RETINA_VP="${SE_RETINA_VIEWPORT-}"
_OVR_FAST_FINISH="${SE_FAST_FINISH-}"
_OVR_STANDARD="${SE_STANDARD-}"
_OVR_INSTALL_KEYSHOT="${SE_INSTALL_KEYSHOT-}"
_OVR_KEYSHOT_SCALE="${SE_KEYSHOT_SCALE-}"
_OVR_USER_NAME="${SE_USER_NAME-}"
_OVR_ORGANIZATION="${SE_ORGANIZATION-}"
_OVR_WINESERVER_PERSIST="${SE_WINESERVER_PERSIST-}"
_OVR_DEBUG="${SE_DEBUG-}"
[ -f "$SE_ROOT/config.conf" ] && source "$SE_ROOT/config.conf"
[ -n "$_OVR_PREFIX" ] && WINEPREFIX="$_OVR_PREFIX"
[ -n "$_OVR_PERF_PROFILE" ] && SE_PERF_PROFILE="$_OVR_PERF_PROFILE"
[ -n "$_OVR_RETINA_UI" ] && SE_RETINA_UI="$_OVR_RETINA_UI"
[ -n "$_OVR_DPI" ] && SE_DPI="$_OVR_DPI"
[ -n "$_OVR_RETINA_VP" ] && SE_RETINA_VIEWPORT="$_OVR_RETINA_VP"
[ -n "$_OVR_FAST_FINISH" ] && SE_FAST_FINISH="$_OVR_FAST_FINISH"
[ -n "$_OVR_STANDARD" ] && SE_STANDARD="$_OVR_STANDARD"
[ -n "$_OVR_INSTALL_KEYSHOT" ] && SE_INSTALL_KEYSHOT="$_OVR_INSTALL_KEYSHOT"
[ -n "$_OVR_KEYSHOT_SCALE" ] && SE_KEYSHOT_SCALE="$_OVR_KEYSHOT_SCALE"
[ -n "$_OVR_USER_NAME" ] && SE_USER_NAME="$_OVR_USER_NAME"
[ -n "$_OVR_ORGANIZATION" ] && SE_ORGANIZATION="$_OVR_ORGANIZATION"
[ -n "$_OVR_WINESERVER_PERSIST" ] && SE_WINESERVER_PERSIST="$_OVR_WINESERVER_PERSIST"
[ -n "$_OVR_DEBUG" ] && SE_DEBUG="$_OVR_DEBUG"

export SE_INSTALL_KEYSHOT="${SE_INSTALL_KEYSHOT:-1}"
export SE_KEYSHOT_SCALE="${SE_KEYSHOT_SCALE:-2.5}"
export SE_USER_NAME="${SE_USER_NAME:-}"
export SE_ORGANIZATION="${SE_ORGANIZATION:-}"
export SE_WINESERVER_PERSIST="${SE_WINESERVER_PERSIST:-300}"
export SE_PERF_PROFILE="${SE_PERF_PROFILE:-quality}"
case "$SE_PERF_PROFILE" in
  balanced)
    # Kept as a compatibility alias: 1x viewport scaling is unsupported on WineMetalGL.
    ;;
  fast)
    [ -z "${SE_DPI:-}" ] && SE_DPI=144
    ;;
esac
unset _OVR_PREFIX _OVR_PERF_PROFILE _OVR_RETINA_UI _OVR_DPI _OVR_RETINA_VP _OVR_FAST_FINISH _OVR_STANDARD _OVR_INSTALL_KEYSHOT _OVR_KEYSHOT_SCALE _OVR_USER_NAME _OVR_ORGANIZATION _OVR_WINESERVER_PERSIST _OVR_DEBUG

export SE_RETINA_UI="${SE_RETINA_UI:-1}"
export SE_DPI="${SE_DPI:-192}"
export SE_RETINA_VIEWPORT="${SE_RETINA_VIEWPORT:-1}"
export SE_FAST_FINISH="${SE_FAST_FINISH:-1}"
export SE_STANDARD="${SE_STANDARD:-ISO Metric}"

# KeyShot Qt HiDPI scaling.
if [ "$SE_RETINA_UI" = "1" ]; then
  _KS_SCALE="${SE_KEYSHOT_SCALE:-2.5}"
  [ "$_KS_SCALE" = "auto" ] && _KS_SCALE="2.5"
else
  _KS_SCALE="1"
fi
unset QT_SCALE_FACTOR
export QT_ENABLE_HIGHDPI_SCALING=1
export QT_SCREEN_SCALE_FACTORS="${_KS_SCALE};${_KS_SCALE};${_KS_SCALE};${_KS_SCALE}"
export QT_SCALE_FACTOR_ROUNDING_POLICY="${QT_SCALE_FACTOR_ROUNDING_POLICY:-PassThrough}"
unset _KS_SCALE

# Sole runtime: MetalSharp Wine 17.0 x86_64 (Wine 12.0-rc1 + MSync + Mullion + WineMetalGL 4.9.1).
export MS_APP="$SE_ROOT/runtime/MetalSharp-Wine-x86_64.app"
export MS_CONTENTS="$MS_APP/Contents"
export WINE_BIN="$MS_CONTENTS/MacOS"
export WINE="$WINE_BIN/wine"
export WINESERVER="$WINE_BIN/wineserver"
export WINEPREFIX="${WINEPREFIX:-$SE_ROOT/prefix}"
export PATH="$WINE_BIN:$PATH"
export SE_DEBUG="${SE_DEBUG:-0}"
if [ "$SE_DEBUG" = "1" ]; then
  export MEMDC_GL_DEBUG="${MEMDC_GL_DEBUG:-1}"
  export WINEDEBUG="${WINEDEBUG:--all,err+all}"
else
  export WINEDEBUG="${WINEDEBUG:--all}"
fi

# MSync (Mach-semaphore synchronization, bundled in MetalSharp Wine 17.0 ntdll.so).
export WINEMSYNC=1
export SE_MSYNC_STATUS=active

# Mullion (D3D10/D3D11/DXGI -> Apple Metal) + persistent shader caches.
export GRAPHICS_BACKEND="dxmt"
export WINEDLLPATH="$MS_CONTENTS/lib/dxmt/x86_64-windows:$MS_CONTENTS/lib/dxmt/i386-windows:$MS_CONTENTS/lib/wine/x86_64-windows:$MS_CONTENTS/lib/wine/i386-windows"
export DYLD_FALLBACK_LIBRARY_PATH="$MS_CONTENTS/lib/dxmt/x86_64-unix:$MS_CONTENTS/lib/wine/x86_64-unix:$MS_CONTENTS/lib${DYLD_FALLBACK_LIBRARY_PATH:+:$DYLD_FALLBACK_LIBRARY_PATH}"
_MS_CACHE="$WINEPREFIX/drive_c/windows/temp/metal-cache"
mkdir -p "$_MS_CACHE" 2>/dev/null || true
export MTL_SHADER_CACHE_PATH="${MTL_SHADER_CACHE_PATH:-$_MS_CACHE}"
export DXMT_METAL_CACHE_PATH="${DXMT_METAL_CACHE_PATH:-$_MS_CACHE}"
export MULLION_SHADER_CACHE_PATH="${MULLION_SHADER_CACHE_PATH:-$_MS_CACHE}"
unset _MS_CACHE

# WineMetalGL 4.9.1 optimizations (OpenGL -> Apple Metal directly).
export WINEMETALGL_EMULATE_MODES="${WINEMETALGL_EMULATE_MODES:-0}"
export WINEMETALGL_EXTENSIONS_LENGTH="${WINEMETALGL_EXTENSIONS_LENGTH:-0}"

# opengl32 wrapper (opengl-wrapper/) Solid Edge fixes & performance flags:
#   MEMDC_GL_HUD_VIEW=fix : adapt view.dvx view table to Wine CRITICAL_SECTION semantics (docs/selection-rect-and-viewcube.md)
#   MEMDC_GL_OLEMENU=fix  : return S_OK on redundant OleSetMenuDescriptor(NULL) unhook (docs/close-sketch.md)
export MEMDC_GL_HUD_VIEW="${MEMDC_GL_HUD_VIEW:-fix}"
export MEMDC_GL_OLEMENU="${MEMDC_GL_OLEMENU:-fix}"
#   MEMDC_GL_UI_PRIORITY=2: priority of the UI thread, 0 (Wine's default) to 2 (highest) (docs/ui-speed.md)
export MEMDC_GL_UI_PRIORITY="${MEMDC_GL_UI_PRIORITY:-2}"
export MEMDC_GL_FAST_FINISH="${MEMDC_GL_FAST_FINISH:-$SE_FAST_FINISH}"
export MEMDC_GL_RETINA_UI="${MEMDC_GL_RETINA_UI:-$SE_RETINA_UI}"
export MEMDC_GL_RETINA_VIEWPORT="${MEMDC_GL_RETINA_VIEWPORT:-$SE_RETINA_VIEWPORT}"

# Crisp TrueType hinting for Selawik UI fonts.
export FREETYPE_PROPERTIES="${FREETYPE_PROPERTIES:-truetype:interpreter-version=40}"

SE_INSTALLER="$SE_ROOT/installer/Solid Edge"
SE_EXE="$WINEPREFIX/drive_c/Program Files/Siemens/Solid Edge 2026/Program/Edge.exe"
SE_LOGS="$SE_ROOT/logs"
mkdir -p "$SE_LOGS"
