#!/usr/bin/env bash
# Builds Wine's d2d1.dll (Wine 11.21) as a native x86_64 DLL with mingw-w64 - without the Wine build system.
# Patches:
#   0001  SVG documents with nanosvg (JustNotesa/solid-edge-wine-fixes, located in downloads/se-wine-fixes/)
#   0002  One shared D3D device per thread instead of per factory, compile shaders once,
#         fixed release order in WIC render target, statistics (+d2dstat) -> docs/threads-and-hangs.md
#   0003  256-entry LRU rasterization cache + persistent NSVGrasterizer for SVG icons (D2D1_SVG_CACHE=0 disables)
#   0004  CPU fast-path for WICBitmapRenderTarget SVG draws (D2D1_WIC_SVG_FASTPATH=0 disables)
#   0005  Reuse existing GDI-compatible DXGI surface in ID2D1DCRenderTarget::BindDC when dimensions match
#   0006  32-entry thread-affine WICBitmapRenderTarget GPU pool + lazy nsvgParse skipped on SVG cache hits
#   0007  128-entry WIC pool, lazy staging readback texture, zero-copy refcounted SVG cache, 16-entry DC BindDC pool
#   0008  Save/restore drawing state on deferred WIC SVG flush, flush before CB updates, clear reused pooled WIC targets
#   0009  Embedded pictures (<image>) and clip paths in SVG icons, e.g. the KeyShot group (D2D1_SVG_PICTURES=0 disables)
#
#   ./build.sh             builds out/d2d1.dll
#   ./build.sh --install   builds and copies to prefix/.../system32/d2d1.dll (close Solid Edge first)
#
# Prerequisites: brew install mingw-w64 (gcc + widl), python3. Downloads Wine sources once
# (wine-11.21.tar.xz, ~47 MB) into downloads/.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
SE_ROOT="$(cd "$HERE/.." && pwd)"
WINE_VER=11.21
TARBALL="$SE_ROOT/downloads/wine-$WINE_VER.tar.xz"
TARBALL_SHA256=5a40f593432d81fd3a1646db503f21ce42b8894d6d80c34c3a48b886edc54e3d
SE_WINE_FIXES_REF=d3fd326
FIXES="$SE_ROOT/downloads/se-wine-fixes"
WORK="$HERE/work"
OUT="$HERE/out"
CC=x86_64-w64-mingw32-gcc
WIDL=x86_64-w64-mingw32-widl

for t in $CC $WIDL x86_64-w64-mingw32-dlltool; do
  command -v $t >/dev/null || { echo "$t missing - first run: brew install mingw-w64" >&2; exit 1; }
done

# 1. Sources
if [ ! -f "$TARBALL" ]; then
  mkdir -p "$(dirname "$TARBALL")"
  curl -fL -o "$TARBALL.part" "https://dl.winehq.org/wine/source/11.x/wine-$WINE_VER.tar.xz"
  mv "$TARBALL.part" "$TARBALL"
fi
if ! echo "$TARBALL_SHA256  $TARBALL" | shasum -a 256 -c - >/dev/null; then
  mv -f "$TARBALL" "$TARBALL.bad"
  echo "Checksum mismatch for $TARBALL (moved to $TARBALL.bad - re-run to re-download)" >&2
  exit 1
fi

NANOSVG="$FIXES/third_party/nanosvg"
if [ ! -f "$NANOSVG/nanosvg.h" ] || [ ! -f "$NANOSVG/nanosvgrast.h" ]; then
  mkdir -p "$NANOSVG"
  for f in nanosvg.h nanosvgrast.h LICENSE.txt; do
    curl -fsSL -o "$NANOSVG/$f.part" "https://raw.githubusercontent.com/JustNotesa/solid-edge-wine-fixes/${SE_WINE_FIXES_REF}/third_party/nanosvg/$f"
    mv "$NANOSVG/$f.part" "$NANOSVG/$f"
  done
fi

rm -rf "$WORK"
mkdir -p "$WORK" "$OUT"
tar -xJf "$TARBALL" -C "$WORK" "wine-$WINE_VER/include" "wine-$WINE_VER/dlls/d2d1" "wine-$WINE_VER/libs/uuid" \
  "wine-$WINE_VER/libs/dxguid"
W="$WORK/wine-$WINE_VER"

# 2. Patches (0001 from JustNotesa/solid-edge-wine-fixes, downloaded on demand)
if [ ! -f "$FIXES/0001-d2d1-implement-svg-documents-with-nanosvg.patch" ]; then
  mkdir -p "$FIXES"
  curl -fsSL -o "$FIXES/0001-d2d1-implement-svg-documents-with-nanosvg.patch.part" \
    "https://raw.githubusercontent.com/JustNotesa/solid-edge-wine-fixes/${SE_WINE_FIXES_REF}/patches/0001-d2d1-implement-svg-documents-with-nanosvg.patch"
  mv "$FIXES/0001-d2d1-implement-svg-documents-with-nanosvg.patch.part" \
    "$FIXES/0001-d2d1-implement-svg-documents-with-nanosvg.patch"
fi
( cd "$W" && patch -p1 -s < "$FIXES/0001-d2d1-implement-svg-documents-with-nanosvg.patch" \
          && patch -p1 -s < "$HERE/patches/0002-d2d1-shared-d3d-device.patch" \
          && patch -p1 -s < "$HERE/patches/0003-d2d1-svg-raster-cache.patch" \
          && patch -p1 -s < "$HERE/patches/0004-d2d1-wic-cpu-svg-fastpath.patch" \
          && patch -p1 -s < "$HERE/patches/0005-d2d1-dc-binddc-reuse.patch" \
          && patch -p1 -s < "$HERE/patches/0006-d2d1-wic-pool-and-lazy-svg.patch" \
          && patch -p1 -s < "$HERE/patches/0007-d2d1-lazy-wic-gpu-and-dc-pool.patch" \
          && patch -p1 -s < "$HERE/patches/0008-d2d1-wic-deferred-state-and-pool-clear.patch" \
          && patch -p1 -s < "$HERE/patches/0009-d2d1-svg-pictures-and-clip-paths.patch" )
cp "$NANOSVG/nanosvg.h" "$NANOSVG/nanosvgrast.h" "$W/dlls/d2d1/"

# 3. Headers from IDL files (some IDL fragments cannot be compiled standalone - harmless)
echo "Generating headers ..."
( cd "$W/include" && for f in *.idl; do
    $WIDL --nostdinc -I. -D__WINESRC__ -h -o "${f%.idl}.h" "$f" >/dev/null 2>&1 || true
  done )

# 4. Compile (Wine's own CRT headers, linked against ucrtbase like Wine's PE builds)
CFLAGS="-O2 -nostdinc -I$W/include/msvcrt -I$W/include -I$W/dlls/d2d1 -D__WINESRC__ -D_UCRT -fno-builtin
  -fshort-wchar -fno-strict-aliasing -fno-omit-frame-pointer -Wall -Wno-attributes -Wno-unused -Wno-format
  -ffile-prefix-map=$W=wine-$WINE_VER"
# -ffile-prefix-map keeps absolute build paths (including username) out of __FILE__ strings.
OBJ="$WORK/obj"; mkdir -p "$OBJ"
echo "Compiling ..."
for f in "$W"/dlls/d2d1/*.c; do
  $CC $CFLAGS -c "$f" -o "$OBJ/$(basename "${f%.c}").o"
done
for f in "$W"/libs/uuid/*.c "$W"/libs/dxguid/*.c; do
  $CC $CFLAGS -c "$f" -o "$OBJ/lib_$(basename "${f%.c}").o"
done

# 5. Link: preserve Wine ordinals (Solid Edge imports D2D1CreateFactory by ordinal 1).
{ echo "LIBRARY d2d1.dll"; echo "EXPORTS"
  grep '^@' "$W/dlls/d2d1/d2d1.spec" | awk '{sub(/\(.*/,"",$3); print "    " $3 " @" NR}'; } > "$OBJ/d2d1.def"
printf 'LIBRARY ntdll.dll\nEXPORTS\n__wine_dbg_get_channel_flags\n__wine_dbg_header\n__wine_dbg_output\n__wine_dbg_strdup\n' \
  > "$OBJ/winedbg.def"
printf 'LIBRARY d3d10_1.dll\nEXPORTS\nD3D10CreateDevice1\n' > "$OBJ/d3d10_1.def"
x86_64-w64-mingw32-dlltool -d "$OBJ/winedbg.def" -l "$OBJ/libwinedbg.a"
x86_64-w64-mingw32-dlltool -d "$OBJ/d3d10_1.def" -l "$OBJ/libd3d10_1.a"
$CC -shared -s -o "$OUT/d2d1.dll" "$OBJ"/*.o "$OBJ/d2d1.def" -L"$OBJ" -lwinedbg -ld3d10_1 \
  -lgdi32 -luser32 -ladvapi32 -ld3dcompiler_47 -ldwrite -lxmllite -lole32 -lkernel32 -lucrtbase -static-libgcc
rm -rf "$WORK"
# Verify no local paths or usernames leaked into the binary.
if LC_ALL=C /usr/bin/grep -a -q -e "$HOME" -e "$SE_ROOT" -e '/Users/' "$OUT/d2d1.dll"; then
  echo "Error: $OUT/d2d1.dll contains local paths" >&2; exit 1
fi
echo "Done: $OUT/d2d1.dll"

if [ "${1:-}" = "--install" ]; then
  source "$SE_ROOT/env.sh"
  DEST="$WINEPREFIX/drive_c/windows/system32/d2d1.dll"
  if pgrep -qf 'Program[/\\]Edge\.exe'; then echo "Solid Edge is running - close it first." >&2; exit 1; fi
  [ -f "$DEST" ] && [ ! -f "$DEST.pre-shared" ] && cp "$DEST" "$DEST.pre-shared"
  cp "$OUT/d2d1.dll" "$DEST"
  echo "Installed: $DEST (previous file: $DEST.pre-shared)"
fi
