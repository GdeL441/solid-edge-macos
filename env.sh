# Shared environment for the Solid Edge compatibility layer (sourced by install.sh/start.sh).
# Recreation of cryinkfly/Solid-Edge-on-Linux for macOS (Apple Silicon via Rosetta 2).

SE_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# Runtime: staging = WineHQ Staging 11.18 + DXVK-macOS + patched d2d1 (default, works)
#          gptk    = Gcenx's Game Porting Toolkit Wine 7.7 with D3DMetal – however Direct2D requires D3D10,
#                    which D3DMetal does not support, and DXVK does not work there (Wine without Vulkan) → for comparison only
SE_RUNTIME="${SE_RUNTIME:-staging}"
case "$SE_RUNTIME" in
  gptk)
    WINE_BIN="$SE_ROOT/runtime/gptk/Game Porting Toolkit.app/Contents/Resources/wine/bin"
    export WINE="$WINE_BIN/wine64"
    export WINEPREFIX="$SE_ROOT/prefix-gptk"
    ;;
  staging)
    WINE_BIN="$SE_ROOT/runtime/Wine Staging.app/Contents/Resources/wine/bin"
    export WINE="$WINE_BIN/wine"
    export WINEPREFIX="$SE_ROOT/prefix"
    ;;
esac

export PATH="$WINE_BIN:$PATH"
export WINESERVER="$WINE_BIN/wineserver"
export WINEDEBUG="${WINEDEBUG:--all}"
# Faster synchronization via Mach semaphores (macOS equivalent to esync/fsync).
export WINEMSYNC=1
export WINEESYNC=1

# OpenGL for the 3D viewport (Mesa next to Edge.exe, see install-opengl.sh):
#   zink = GPU via Vulkan/MoltenVK/Metal (default), llvmpipe = CPU renderer (fallback for graphics glitches)
export GALLIUM_DRIVER="${GALLIUM_DRIVER:-zink}"
# opengl32 wrapper (opengl-wrapper/): adapt view.dvx view table to Wine's CRITICAL_SECTION semantics
# (otherwise no HUD: no view cube, no selection rectangle). See README for switches.
export MEMDC_GL_HUD_VIEW="${MEMDC_GL_HUD_VIEW:-fix}"
# "Close Sketch": Wine's OleSetMenuDescriptor(NULL, …) returns E_FAIL when no menu hook remains; Windows does not.
# The wrapper turns this into S_OK for jengine.dll, otherwise Solid Edge stays stuck in sketch mode (docs/skizze-schliessen.md).
export MEMDC_GL_OLEMENU="${MEMDC_GL_OLEMENU:-fix}"

# Drafting/drawing standard for new documents (folder name under Template\, e.g. "ISO Metric", "ANSI Inch").
SE_STANDARD="${SE_STANDARD:-DIN Metric}"

SE_INSTALLER="$SE_ROOT/installer/Solid Edge"
SE_EXE="$WINEPREFIX/drive_c/Program Files/Siemens/Solid Edge 2026/Program/Edge.exe"
SE_LOGS="$SE_ROOT/logs"
mkdir -p "$SE_LOGS"

# Deprioritize heavy background work (audio/UI responsiveness take priority).
NIEDRIG="$HOME/.claude/tools/niedrig.sh"
[ -x "$NIEDRIG" ] || NIEDRIG=""
