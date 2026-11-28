#!/usr/bin/env bash
# OpenGL for Solid Edge's 3D viewport: Mesa 22.0.3 (pal1000/mesa-dist-win) with Zink, for Edge.exe only.
#
# Why this exact setup (details in README, "OpenGL experiments with Mesa"):
#  - Solid Edge requires a compatibility profile (#version 150 compatibility); macOS only offers
#    GL 2.1 compat or 3.2–4.1 core → with Wine's own opengl32, the viewport stays blank.
#  - Zink renders via Vulkan (winevulkan → MoltenVK → Metal) on the GPU.
#  - Starting with Mesa 22.1, Zink presents via its own Vulkan swapchain; Wine's Mac driver places this
#    Metal view on top of everything (gray block, menus covered), and Solid Edge's GDI/OpenGL hybrid drawing
#    remains hidden underneath. 22.0 reads the image back and blits it via GDI → works.
#  - From 25.2 onward, Zink also requires "nullDescriptor", which MoltenVK lacks.
#  - Mesa names an internal texture variable "sampler" – a reserved type name in Metal → shader error,
#    crash in vkQueueSubmit. patches/patch-mesa-sampler-name.py renames it.
set -euo pipefail
source "$(dirname "$0")/env.sh"

VER=22.0.3
MESA="$SE_ROOT/runtime/mesa-$VER"
PD="$(dirname "$SE_EXE")"
[ -d "$PD" ] || { echo "Solid Edge is not installed yet: $PD" >&2; exit 1; }

if [ ! -f "$MESA/x64/libgallium_wgl.dll" ]; then
  mkdir -p "$MESA"
  curl -sL -o "$MESA/m.7z" "https://github.com/pal1000/mesa-dist-win/releases/download/$VER/mesa3d-$VER-release-msvc.7z"
  7z x -y -o"$MESA" "$MESA/m.7z" >/dev/null
  rm -f "$MESA/m.7z"
fi

cp "$MESA/x64/libglapi.dll" "$PD/"
python3 -I "$SE_ROOT/patches/patch-mesa-sampler-name.py" "$MESA/x64/libgallium_wgl.dll" "$PD/libgallium_wgl.dll"

# opengl32 wrapper (opengl-wrapper/): Mesa cannot draw into bitmaps (PFD_DRAW_TO_BITMAP), which Solid Edge
# needs for image export (View.SaveAsImage), thumbnails, etc. The wrapper renders such contexts into a hidden
# helper window and copies the result into the bitmap; Mesa's opengl32 is then named mesaogl32.dll.
WRAP="$SE_ROOT/opengl-wrapper/out"
if [ ! -f "$WRAP/opengl32.dll" ] && command -v x86_64-w64-mingw32-gcc >/dev/null; then
  "$SE_ROOT/opengl-wrapper/build.sh" "$MESA" >/dev/null
fi
if [ -f "$WRAP/opengl32.dll" ]; then
  cp "$WRAP/opengl32.dll" "$PD/opengl32.dll"
  cp "$MESA/x64/opengl32.dll" "$PD/mesaogl32.dll"
else
  echo "Note: opengl32 wrapper missing (brew install mingw-w64) – image export/thumbnails will remain blank." >&2
  cp "$MESA/x64/opengl32.dll" "$PD/"
  rm -f "$PD/mesaogl32.dll"
fi

"$WINE" reg add 'HKCU\Software\Wine\AppDefaults\Edge.exe\DllOverrides' /v opengl32 /t REG_SZ /d "native,builtin" /f >/dev/null
"$WINE" reg delete 'HKCU\Software\Wine\Debug' /v RelayInclude /f >/dev/null 2>&1 || true
"$WINESERVER" -w
echo "OpenGL: Mesa $VER (Zink, GALLIUM_DRIVER from env.sh) installed next to Edge.exe."
