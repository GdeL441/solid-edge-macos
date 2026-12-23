#!/usr/bin/env bash
# Builds Wine's d2d1.dll (Wine 11.21) as a native x86_64 DLL with mingw-w64 - without the Wine build system.
# Patches:
#   0001  SVG documents with nanosvg (JustNotesa/solid-edge-wine-fixes, located in downloads/se-wine-fixes/)
#   0002  One shared D3D device per thread instead of per factory, compile shaders once,
#         fixed release order in WIC render target, statistics (+d2dstat) -> docs/threads-and-hangs.md
#   0003  2048-entry LRU rasterization cache + persistent NSVGrasterizer for SVG icons (D2D1_SVG_CACHE=0 disables)
#   0004  CPU fast-path for WICBitmapRenderTarget SVG draws (D2D1_WIC_SVG_FASTPATH=0 disables)
#   0005  Reuse existing GDI-compatible DXGI surface in ID2D1DCRenderTarget::BindDC when dimensions match
#   0006  32-entry thread-affine WICBitmapRenderTarget GPU pool + lazy nsvgParse skipped on SVG cache hits
#   0007  128-entry WIC pool, lazy staging readback texture, zero-copy refcounted SVG cache, 16-entry DC BindDC pool
#   0008  Save/restore drawing state on deferred WIC SVG flush, flush before CB updates, clear reused pooled WIC targets
#   0009  4096-bucket hash-indexed O(1) LRU SVG cache (128 MB / 4 MB cap), 64 MB WIC pool budget + idle staging cleanup, 64 MB DC BindDC pool budget
#   0010  Embedded pictures (<image>, <use>), clip paths and shared gradients in SVG icons (D2D1_SVG_IMAGES=0 disables)
#
#   ./build.sh             incremental parallel build -> out/d2d1.dll
#   ./build.sh --clean     discard cached work/ state and rebuild from scratch
#   ./build.sh --install   build and copy to prefix/.../system32/d2d1.dll (close Solid Edge first)
#
# Prerequisites: brew install mingw-w64 (gcc + widl), python3. Downloads Wine sources once
# (wine-11.21.tar.xz, ~47 MB) into downloads/. Optional: brew install ccache (SE_NO_CCACHE=1 disables).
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
CC_BIN="${CC:-x86_64-w64-mingw32-gcc}"
WIDL=x86_64-w64-mingw32-widl
JOBS="${JOBS:-$(sysctl -n hw.ncpu 2>/dev/null || echo 4)}"
CCACHE_BIN=""
if [ "${SE_NO_CCACHE:-0}" != "1" ] && command -v ccache >/dev/null 2>&1; then
  CCACHE_BIN="$(command -v ccache)"
fi

CLEAN=0
INSTALL=0
for arg in "$@"; do
  case "$arg" in
    --clean) CLEAN=1 ;;
    --install) INSTALL=1 ;;
    *) echo "Unknown option: $arg (expected --clean or --install)" >&2; exit 2 ;;
  esac
done

for t in "$CC_BIN" "$WIDL" x86_64-w64-mingw32-dlltool; do
  command -v "$t" >/dev/null 2>&1 || { echo "$t missing - first run: brew install mingw-w64" >&2; exit 1; }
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

if [ ! -f "$FIXES/0001-d2d1-implement-svg-documents-with-nanosvg.patch" ]; then
  mkdir -p "$FIXES"
  curl -fsSL -o "$FIXES/0001-d2d1-implement-svg-documents-with-nanosvg.patch.part" \
    "https://raw.githubusercontent.com/JustNotesa/solid-edge-wine-fixes/${SE_WINE_FIXES_REF}/patches/0001-d2d1-implement-svg-documents-with-nanosvg.patch"
  mv "$FIXES/0001-d2d1-implement-svg-documents-with-nanosvg.patch.part" \
    "$FIXES/0001-d2d1-implement-svg-documents-with-nanosvg.patch"
fi

[ "$CLEAN" = 1 ] && rm -rf "$WORK"
mkdir -p "$WORK" "$OUT"
W="$WORK/wine-$WINE_VER"
OBJ="$WORK/obj"
mkdir -p "$OBJ"

BASE_KEY="${WINE_VER}:${TARBALL_SHA256}"
D2D1_STAMP="$(cat "$HERE/build.sh" "$FIXES/0001-d2d1-implement-svg-documents-with-nanosvg.patch" \
  "$HERE"/patches/00[0-9][0-9]-*.patch "$NANOSVG/nanosvg.h" "$NANOSVG/nanosvgrast.h" | shasum -a 256 | awk '{print $1}')"
OLD_BASE="$(cat "$WORK/.base-ready" 2>/dev/null || true)"
OLD_D2D1="$(cat "$WORK/.d2d1-stamp" 2>/dev/null || true)"

CFLAGS="-O2 -nostdinc -I$W/include/msvcrt -I$W/include -I$W/dlls/d2d1 -D__WINESRC__ -D_UCRT -fno-builtin -fshort-wchar -fno-strict-aliasing -fno-omit-frame-pointer -Wall -Wno-attributes -Wno-unused -Wno-format -ffile-prefix-map=$W=wine-$WINE_VER"
# -ffile-prefix-map keeps absolute build paths (including username) out of __FILE__ strings.

if [ "$OLD_BASE" != "$BASE_KEY" ] || [ ! -d "$W/include" ]; then
  echo "Extracting base Wine $WINE_VER headers/libs ..."
  rm -rf "$W/include" "$W/libs" "$OBJ"
  mkdir -p "$OBJ"
  tar -xJf "$TARBALL" -C "$WORK" "wine-$WINE_VER/include" "wine-$WINE_VER/libs/uuid" "wine-$WINE_VER/libs/dxguid"

  echo "Generating headers (jobs=$JOBS) ..."
  ( cd "$W/include" && find . -maxdepth 1 -name '*.idl' -print0 | \
      xargs -0 -P "$JOBS" -n 1 sh -c '"$1" --nostdinc -I. -D__WINESRC__ -h -o "${2%.idl}.h" "$2" >/dev/null 2>&1 || true' _ "$WIDL" )

  echo "Compiling uuid/dxguid (jobs=$JOBS${CCACHE_BIN:+, ccache}) ..."
  find "$W/libs/uuid" "$W/libs/dxguid" -maxdepth 1 -name '*.c' -print0 | \
    xargs -0 -P "$JOBS" -n 1 sh -c '
      cc="$1"; ccache_bin="$2"; cflags="$3"; obj="$4"; src="$5"
      base="${src##*/}"
      out="$obj/lib_${base%.c}.o"
      if [ -n "$ccache_bin" ]; then
        exec "$ccache_bin" "$cc" $cflags -c "$src" -o "$out"
      else
        exec "$cc" $cflags -c "$src" -o "$out"
      fi
    ' _ "$CC_BIN" "$CCACHE_BIN" "$CFLAGS" "$OBJ"

  printf '%s\n' "$BASE_KEY" > "$WORK/.base-ready"
  rm -f "$WORK/.d2d1-stamp"
  OLD_D2D1=""
fi

if [ "$OLD_D2D1" != "$D2D1_STAMP" ] || [ ! -f "$OUT/d2d1.dll" ]; then
  echo "Patching and compiling d2d1 (jobs=$JOBS${CCACHE_BIN:+, ccache}) ..."
  rm -rf "$W/dlls/d2d1"
  rm -f "$OBJ"/d2d1_*.o
  tar -xJf "$TARBALL" -C "$WORK" "wine-$WINE_VER/dlls/d2d1"
  ( cd "$W" && patch -p1 -s < "$FIXES/0001-d2d1-implement-svg-documents-with-nanosvg.patch" \
            && patch -p1 -s < "$HERE/patches/0002-d2d1-shared-d3d-device.patch" \
            && patch -p1 -s < "$HERE/patches/0003-d2d1-svg-raster-cache.patch" \
            && patch -p1 -s < "$HERE/patches/0004-d2d1-wic-cpu-svg-fastpath.patch" \
            && patch -p1 -s < "$HERE/patches/0005-d2d1-dc-binddc-reuse.patch" \
            && patch -p1 -s < "$HERE/patches/0006-d2d1-wic-pool-and-lazy-svg.patch" \
            && patch -p1 -s < "$HERE/patches/0007-d2d1-lazy-wic-gpu-and-dc-pool.patch" \
            && patch -p1 -s < "$HERE/patches/0008-d2d1-wic-deferred-state-and-pool-clear.patch" \
            && patch -p1 -s < "$HERE/patches/0009-d2d1-svg-hash-cache-and-wic-pool-budget.patch" \
            && patch -p1 -s < "$HERE/patches/0010-d2d1-svg-pictures-and-clip-paths.patch" )
  cp "$NANOSVG/nanosvg.h" "$NANOSVG/nanosvgrast.h" "$W/dlls/d2d1/"

  find "$W/dlls/d2d1" -maxdepth 1 -name '*.c' -print0 | \
    xargs -0 -P "$JOBS" -n 1 sh -c '
      cc="$1"; ccache_bin="$2"; cflags="$3"; obj="$4"; src="$5"
      base="${src##*/}"
      out="$obj/d2d1_${base%.c}.o"
      if [ -n "$ccache_bin" ]; then
        exec "$ccache_bin" "$cc" $cflags -c "$src" -o "$out"
      else
        exec "$cc" $cflags -c "$src" -o "$out"
      fi
    ' _ "$CC_BIN" "$CCACHE_BIN" "$CFLAGS" "$OBJ"

  # 5. Link: preserve Wine ordinals (Solid Edge imports D2D1CreateFactory by ordinal 1).
  { echo "LIBRARY d2d1.dll"; echo "EXPORTS"
    grep '^@' "$W/dlls/d2d1/d2d1.spec" | awk '{sub(/\(.*/,"",$3); print "    " $3 " @" NR}'; } > "$OBJ/d2d1.def"
  printf 'LIBRARY ntdll.dll\nEXPORTS\n__wine_dbg_get_channel_flags\n__wine_dbg_header\n__wine_dbg_output\n__wine_dbg_strdup\n' \
    > "$OBJ/winedbg.def"
  printf 'LIBRARY d3d10_1.dll\nEXPORTS\nD3D10CreateDevice1\n' > "$OBJ/d3d10_1.def"
  x86_64-w64-mingw32-dlltool -d "$OBJ/winedbg.def" -l "$OBJ/libwinedbg.a"
  x86_64-w64-mingw32-dlltool -d "$OBJ/d3d10_1.def" -l "$OBJ/libd3d10_1.a"
  "$CC_BIN" -shared -s -o "$OUT/d2d1.dll" "$OBJ"/*.o "$OBJ/d2d1.def" -L"$OBJ" -lwinedbg -ld3d10_1 \
    -lgdi32 -luser32 -ladvapi32 -ld3dcompiler_47 -ldwrite -lxmllite -lole32 -lkernel32 -lucrtbase -static-libgcc
  # Verify no local paths or usernames leaked into the binary.
  if LC_ALL=C /usr/bin/grep -a -q -e "$HOME" -e "$SE_ROOT" -e '/Users/' "$OUT/d2d1.dll"; then
    echo "Error: $OUT/d2d1.dll contains local paths" >&2; exit 1
  fi
  printf '%s\n' "$D2D1_STAMP" > "$WORK/.d2d1-stamp"
  echo "Done: $OUT/d2d1.dll"
else
  echo "Up to date: $OUT/d2d1.dll (use --clean to force full rebuild)"
fi

if [ "$INSTALL" = 1 ]; then
  source "$SE_ROOT/env.sh"
  DEST="$WINEPREFIX/drive_c/windows/system32/d2d1.dll"
  if pgrep -qf 'Program[/\\]Edge\.exe'; then echo "Solid Edge is running - close it first." >&2; exit 1; fi
  [ -f "$DEST" ] && [ ! -f "$DEST.pre-shared" ] && cp "$DEST" "$DEST.pre-shared"
  cp "$OUT/d2d1.dll" "$DEST"
  echo "Installed: $DEST (previous file: $DEST.pre-shared)"
fi
