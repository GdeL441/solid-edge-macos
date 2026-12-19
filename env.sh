# Shared environment for the Solid Edge compatibility layer (sourced by install.sh/start.sh).
# Recreation of cryinkfly/Solid-Edge-on-Linux for macOS (Apple Silicon via Rosetta 2).

SE_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# Load config.conf while preserving any explicit caller-supplied environment overrides.
_OVR_RUNTIME="${SE_RUNTIME-}"
_OVR_PREFIX="${WINEPREFIX-}"
_OVR_PERF_PROFILE="${SE_PERF_PROFILE-}"
_OVR_RETINA_UI="${SE_RETINA_UI-}"
_OVR_DPI="${SE_DPI-}"
_OVR_RETINA_VP="${SE_RETINA_VIEWPORT-}"
_OVR_FAST_FINISH="${SE_FAST_FINISH-}"
_OVR_GL_BACKEND="${SE_GL_BACKEND-}"
_OVR_D3D_BACKEND="${SE_D3D_BACKEND-}"
_OVR_VULKAN_ICD="${SE_VULKAN_ICD-}"
_OVR_INSTALL_KEYSHOT="${SE_INSTALL_KEYSHOT-}"
_OVR_KEYSHOT_SCALE="${SE_KEYSHOT_SCALE-}"
[ -f "$SE_ROOT/config.conf" ] && source "$SE_ROOT/config.conf"
[ -n "$_OVR_RUNTIME" ] && SE_RUNTIME="$_OVR_RUNTIME"
[ -n "$_OVR_PREFIX" ] && WINEPREFIX="$_OVR_PREFIX"
[ -n "$_OVR_PERF_PROFILE" ] && SE_PERF_PROFILE="$_OVR_PERF_PROFILE"
[ -n "$_OVR_RETINA_UI" ] && SE_RETINA_UI="$_OVR_RETINA_UI"
[ -n "$_OVR_DPI" ] && SE_DPI="$_OVR_DPI"
[ -n "$_OVR_RETINA_VP" ] && SE_RETINA_VIEWPORT="$_OVR_RETINA_VP"
[ -n "$_OVR_FAST_FINISH" ] && SE_FAST_FINISH="$_OVR_FAST_FINISH"
[ -n "$_OVR_GL_BACKEND" ] && SE_GL_BACKEND="$_OVR_GL_BACKEND"
[ -n "$_OVR_D3D_BACKEND" ] && SE_D3D_BACKEND="$_OVR_D3D_BACKEND"
[ -n "$_OVR_VULKAN_ICD" ] && SE_VULKAN_ICD="$_OVR_VULKAN_ICD"
[ -n "$_OVR_INSTALL_KEYSHOT" ] && SE_INSTALL_KEYSHOT="$_OVR_INSTALL_KEYSHOT"
[ -n "$_OVR_KEYSHOT_SCALE" ] && SE_KEYSHOT_SCALE="$_OVR_KEYSHOT_SCALE"

export SE_INSTALL_KEYSHOT="${SE_INSTALL_KEYSHOT:-1}"
export SE_KEYSHOT_SCALE="${SE_KEYSHOT_SCALE:-2.5}"
export SE_PERF_PROFILE="${SE_PERF_PROFILE:-quality}"
case "$SE_PERF_PROFILE" in
  balanced)
    [ -z "$_OVR_RETINA_VP" ] && SE_RETINA_VIEWPORT=0
    ;;
  fast)
    [ -z "$_OVR_RETINA_VP" ] && SE_RETINA_VIEWPORT=0
    [ -z "$_OVR_DPI" ] && SE_DPI=144
    ;;
esac
unset _OVR_RUNTIME _OVR_PREFIX _OVR_PERF_PROFILE _OVR_RETINA_UI _OVR_DPI _OVR_RETINA_VP _OVR_FAST_FINISH _OVR_GL_BACKEND _OVR_D3D_BACKEND _OVR_VULKAN_ICD _OVR_INSTALL_KEYSHOT _OVR_KEYSHOT_SCALE

export SE_RETINA_UI="${SE_RETINA_UI:-1}"
export SE_DPI="${SE_DPI:-192}"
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
export SE_RETINA_VIEWPORT="${SE_RETINA_VIEWPORT:-1}"
export SE_FAST_FINISH="${SE_FAST_FINISH:-1}"
export SE_GL_BACKEND="${SE_GL_BACKEND:-}"
export SE_VULKAN_ICD="${SE_VULKAN_ICD:-moltenvk}"
if [ "$SE_VULKAN_ICD" = "kosmickrisp" ] && [ -f "$SE_ROOT/runtime/kosmickrisp-x86_64/kosmickrisp_mesa_icd.json" ]; then
  export VK_DRIVER_FILES="$SE_ROOT/runtime/kosmickrisp-x86_64/kosmickrisp_mesa_icd.json"
fi

# Runtime: metalsharp-x64 = MetalSharp Wine 17.0 x86_64 + MSync + DXMT/Mullion (default when installed)
#          staging        = WineHQ Staging 11.18 + DXVK-macOS + patched d2d1 (fallback when MetalSharp is absent)
#          gptk           = Gcenx's Game Porting Toolkit Wine 7.7 with D3DMetal – for comparison only
if [ -z "${SE_RUNTIME:-}" ] || [ "${SE_RUNTIME:-}" = "auto" ]; then
  if [ -x "$SE_ROOT/runtime/MetalSharp-Wine-x86_64.app/Contents/MacOS/wine" ]; then
    SE_RUNTIME="metalsharp-x64"
  else
    SE_RUNTIME="staging"
  fi
fi
export SE_RUNTIME
if [ -z "$SE_GL_BACKEND" ]; then
  case "$SE_RUNTIME" in
    metalsharp-x64|metalsharp-arm64) SE_GL_BACKEND="winemetalgl" ;;
    *) SE_GL_BACKEND="mesa" ;;
  esac
fi
case "$SE_RUNTIME" in
  gptk)
    WINE_BIN="$SE_ROOT/runtime/gptk/Game Porting Toolkit.app/Contents/Resources/wine/bin"
    export WINE="$WINE_BIN/wine64"
    export WINEPREFIX="${WINEPREFIX:-$SE_ROOT/prefix-gptk}"
    ;;
  staging)
    WINE_BIN="$SE_ROOT/runtime/Wine Staging.app/Contents/Resources/wine/bin"
    export WINE="$WINE_BIN/wine"
    export WINEPREFIX="${WINEPREFIX:-$SE_ROOT/prefix}"
    ;;
  msync)
    WINE_BIN="$SE_ROOT/runtime/Wine Msync.app/Contents/Resources/wine/bin"
    export WINE="$WINE_BIN/wine"
    export WINEPREFIX="${WINEPREFIX:-$SE_ROOT/prefix-exp}"
    ;;
  metalsharp-x64)
    WINE_BIN="$SE_ROOT/runtime/MetalSharp-Wine-x86_64.app/Contents/MacOS"
    export WINE="$WINE_BIN/wine"
    export WINEPREFIX="${WINEPREFIX:-$SE_ROOT/prefix-ms-x64}"
    export SE_D3D_BACKEND="${SE_D3D_BACKEND:-mullion}"
    ;;
  metalsharp-arm64)
    WINE_BIN="$SE_ROOT/runtime/MetalSharp-Wine.app/Contents/MacOS"
    export WINE="$WINE_BIN/wine"
    export WINEPREFIX="${WINEPREFIX:-$SE_ROOT/prefix-ms-arm64}"
    export SE_D3D_BACKEND="${SE_D3D_BACKEND:-mullion}"
    ;;
esac

export SE_D3D_BACKEND="${SE_D3D_BACKEND:-dxvk}"
case "$SE_RUNTIME" in
  metalsharp-x64|metalsharp-arm64)
    _MS_CONTENTS="$(cd "$WINE_BIN/.." && pwd)"
    case "$SE_D3D_BACKEND" in
      mullion|dxmt)
        export GRAPHICS_BACKEND="dxmt"
        export WINEDLLPATH="$_MS_CONTENTS/lib/dxmt/x86_64-windows:$_MS_CONTENTS/lib/dxmt/i386-windows:$_MS_CONTENTS/lib/wine/x86_64-windows:$_MS_CONTENTS/lib/wine/i386-windows"
        export DYLD_FALLBACK_LIBRARY_PATH="$_MS_CONTENTS/lib/dxmt/x86_64-unix:$_MS_CONTENTS/lib/wine/x86_64-unix:$_MS_CONTENTS/lib${DYLD_FALLBACK_LIBRARY_PATH:+:$DYLD_FALLBACK_LIBRARY_PATH}"
        ;;
      vkd3d-dxvk|dxvk)
        export GRAPHICS_BACKEND="vkd3d"
        export WINEDLLPATH="$_MS_CONTENTS/share/metalsharp/vkd3d/dxvk/x86_64-windows:$_MS_CONTENTS/share/metalsharp/vkd3d/dxvk/i386-windows:$_MS_CONTENTS/lib/wine/x86_64-windows:$_MS_CONTENTS/lib/wine/i386-windows"
        export DYLD_FALLBACK_LIBRARY_PATH="$_MS_CONTENTS/lib/moltenvk-vkmt:$_MS_CONTENTS/lib/wine/x86_64-unix:$_MS_CONTENTS/lib${DYLD_FALLBACK_LIBRARY_PATH:+:$DYLD_FALLBACK_LIBRARY_PATH}"
        ;;
    esac
    _MS_CACHE="$WINEPREFIX/drive_c/windows/temp/metal-cache"
    mkdir -p "$_MS_CACHE" 2>/dev/null || true
    export MTL_SHADER_CACHE_PATH="${MTL_SHADER_CACHE_PATH:-$_MS_CACHE}"
    export DXMT_METAL_CACHE_PATH="${DXMT_METAL_CACHE_PATH:-$_MS_CACHE}"
    unset _MS_CONTENTS _MS_CACHE
    ;;
esac

export PATH="$WINE_BIN:$PATH"
export WINESERVER="$WINE_BIN/wineserver"
export WINEDEBUG="${WINEDEBUG:--all}"
# Enable Mach-semaphore sync (WINEMSYNC) only when the active Wine runtime's ntdll.so supports it.
_MSYNC_STAMP="$WINEPREFIX/.se-msync-cap"
_MSYNC_CACHED=""
[ -f "$_MSYNC_STAMP" ] && read -r _MSYNC_CACHED < "$_MSYNC_STAMP" || true
if [ "$_MSYNC_CACHED" = "$WINE_BIN:active" ]; then
  export WINEMSYNC=1 SE_MSYNC_STATUS=active
elif [ "$_MSYNC_CACHED" = "$WINE_BIN:unavailable" ]; then
  unset WINEMSYNC WINEESYNC
  export SE_MSYNC_STATUS=unavailable
else
  _MSYNC_FOUND=0
  for _ntdll in \
    "$WINE_BIN/../lib/wine/x86_64-unix/ntdll.so" \
    "$WINE_BIN/../Resources/wine/lib/wine/x86_64-unix/ntdll.so" \
    "$WINE_BIN/../lib/wine/aarch64-unix/ntdll.so" \
    "$WINE_BIN/../Resources/wine/lib/wine/aarch64-unix/ntdll.so" \
    "$WINE_BIN/../lib/wine/arm64-unix/ntdll.so"; do
    if [ -f "$_ntdll" ] && LC_ALL=C grep -a -Eq 'WINEMSYNC|WINEUSYNC|WINEWFUSYNC' "$_ntdll" 2>/dev/null; then
      _MSYNC_FOUND=1
      break
    fi
  done
  if [ "$_MSYNC_FOUND" = "1" ]; then
    export WINEMSYNC=1 SE_MSYNC_STATUS=active
    [ -d "$WINEPREFIX" ] && printf '%s\n' "$WINE_BIN:active" > "$_MSYNC_STAMP" 2>/dev/null || true
  else
    unset WINEMSYNC WINEESYNC
    export SE_MSYNC_STATUS=unavailable
    [ -d "$WINEPREFIX" ] && printf '%s\n' "$WINE_BIN:unavailable" > "$_MSYNC_STAMP" 2>/dev/null || true
  fi
  unset _MSYNC_FOUND _ntdll
fi
unset _MSYNC_STAMP _MSYNC_CACHED

# OpenGL for the 3D viewport (Mesa next to Edge.exe, see install-opengl.sh):
#   zink = GPU via Vulkan/MoltenVK/Metal (default), llvmpipe = CPU renderer (fallback for graphics glitches)
export GALLIUM_DRIVER="${GALLIUM_DRIVER:-zink}"
# opengl32 wrapper (opengl-wrapper/): adapt view.dvx view table to Wine's CRITICAL_SECTION semantics
# (otherwise no HUD: no view cube, no selection rectangle). See README for switches.
export MEMDC_GL_HUD_VIEW="${MEMDC_GL_HUD_VIEW:-fix}"
# "Close Sketch": Wine's OleSetMenuDescriptor(NULL, …) returns E_FAIL when no menu hook remains; Windows does not.
# The wrapper turns this into S_OK for jengine.dll, otherwise Solid Edge stays stuck in sketch mode (docs/skizze-schliessen.md).
export MEMDC_GL_OLEMENU="${MEMDC_GL_OLEMENU:-fix}"

# Performance & font sharpness (Tier 2 + Tier 3 WineMetalGL flags):
export MEMDC_GL_FAST_FINISH="${MEMDC_GL_FAST_FINISH:-$SE_FAST_FINISH}"
export MEMDC_GL_RETINA_UI="${MEMDC_GL_RETINA_UI:-$SE_RETINA_UI}"
export MEMDC_GL_RETINA_VIEWPORT="${MEMDC_GL_RETINA_VIEWPORT:-$SE_RETINA_VIEWPORT}"
export WINEMETALGL_EMULATE_MODES="${WINEMETALGL_EMULATE_MODES:-0}"
export WINEMETALGL_EXTENSIONS_LENGTH="${WINEMETALGL_EXTENSIONS_LENGTH:-0}"
export MVK_CONFIG_LOG_LEVEL="${MVK_CONFIG_LOG_LEVEL:-1}"
export MVK_CONFIG_SYNCHRONOUS_QUEUE_SUBMITS="${MVK_CONFIG_SYNCHRONOUS_QUEUE_SUBMITS:-0}"
export MVK_CONFIG_ALLOW_METAL_FENCES="${MVK_CONFIG_ALLOW_METAL_FENCES:-1}"
export MVK_CONFIG_ALLOW_METAL_EVENTS="${MVK_CONFIG_ALLOW_METAL_EVENTS:-1}"
export MVK_CONFIG_FAST_MATH_ENABLED="${MVK_CONFIG_FAST_MATH_ENABLED:-1}"
export MVK_CONFIG_SHOULD_MAXIMIZE_CONCURRENT_COMPILATION="${MVK_CONFIG_SHOULD_MAXIMIZE_CONCURRENT_COMPILATION:-1}"
export MVK_CONFIG_PREALLOCATE_DESCRIPTORS="${MVK_CONFIG_PREALLOCATE_DESCRIPTORS:-1}"
export DXVK_ASYNC="${DXVK_ASYNC:-1}"
export DXVK_LOG_LEVEL="${DXVK_LOG_LEVEL:-none}"
export DXVK_LOG_PATH="${DXVK_LOG_PATH:-none}"
export DXVK_CONFIG_FILE="${DXVK_CONFIG_FILE:-$SE_ROOT/dxvk.conf}"
export ZINK_DESCRIPTORS="${ZINK_DESCRIPTORS:-lazy}"
export FREETYPE_PROPERTIES="${FREETYPE_PROPERTIES:-truetype:interpreter-version=40}"

# Drafting/drawing standard for new documents (folder name under Template\, e.g. "ISO Metric", "DIN Metric", "ANSI Inch").
SE_STANDARD="${SE_STANDARD:-ISO Metric}"

SE_INSTALLER="$SE_ROOT/installer/Solid Edge"
SE_EXE="$WINEPREFIX/drive_c/Program Files/Siemens/Solid Edge 2026/Program/Edge.exe"
SE_LOGS="$SE_ROOT/logs"
mkdir -p "$SE_LOGS"

# Deprioritize heavy background work (audio/UI responsiveness take priority).
NIEDRIG="$HOME/.claude/tools/niedrig.sh"
[ -x "$NIEDRIG" ] || NIEDRIG=""
