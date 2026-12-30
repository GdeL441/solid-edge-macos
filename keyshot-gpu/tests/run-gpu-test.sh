#!/usr/bin/env bash
# Renders a small scene through the stand-ins, the way KeyShot does (CUDA + OptiX), and compares it with the picture it must be.
# Then the same with launches in the background. Needs no KeyShot.
#   ./build.sh && ./tests/run-gpu-test.sh
# Uses the prefix from env.sh; does not touch Solid Edge, KeyShot or the prefix's settings (own process, own copies of the libraries).
set -euo pipefail
HERE="$(cd "$(dirname "$0")/.." && pwd)"
source "$HERE/../env.sh"
T="$HERE/out/test"; rm -rf "$T"; mkdir -p "$T"
python3 -I "$HERE/translate/ptx2msl.py" --ptx "$HERE/tests/test.ptx" "$T/programs"
x86_64-w64-mingw32-gcc -c -O2 -w -o "$T/test.o" "$HERE/tests/ksgpu_test.c"
x86_64-w64-mingw32-gcc -o "$T/ksgpu_test.exe" "$T/test.o" "$HERE/out/cudart64_12.dll"
cp "$HERE/out/libksgpu.dylib" "$HERE/tests/test.ptx" "$T/"
if [ -f "$HERE/out/ksgpu-denoise" ]; then cp "$HERE/out/ksgpu-denoise" "$T/"; ln -s ../oidn "$T/oidn"; fi
# without Wine's mark they are taken from the test's own folder, not from Wine
for f in cudart64_12 curand64_10 nvcuda nvoptix; do
  cp "$HERE/out/$f.dll" "$T/"; dd if=/dev/zero of="$T/$f.dll" bs=1 seek=64 count=17 conv=notrunc 2>/dev/null
done
cd "$T"
# winedbg.exe=d: no crash window if the test itself crashes
export KSGPU_DIR="$T" KSGPU_LOG="${KSGPU_LOG:-0}" KSGPU_CAPTURE=0 KSGPU_TIMES=0 KSGPU_TOGETHER=0
export WINEDLLOVERRIDES="cudart64_12,curand64_10,nvcuda,nvoptix=n;winedbg.exe=d" WINEDEBUG=-all
exec "$WINE" ksgpu_test.exe test.ptx "${1:-1024}" </dev/null
