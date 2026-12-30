#!/usr/bin/env bash
# Builds the stand-ins for NVIDIA's libraries that let KeyShot render on the Mac's GPU (docs/keyshot-gpu.md). Output: out/
# Needs mingw-w64 and Apple's clang. Contains nothing of KeyShot; prepare.sh makes the part that depends on the installed KeyShot.
# Intel's Open Image Denoise belongs in out/oidn (setup.sh puts it there); without it KeyShot denoises with its own library.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"; SRC="$HERE/src"; DEST="$HERE/out"; CC=x86_64-w64-mingw32-gcc
CFLAGS="-O2 -fno-strict-aliasing -Wall -Wno-unused-parameter -Wno-misleading-indentation"
mkdir -p "$DEST"; OUT="$(mktemp -d "$DEST/.build.XXXXXX")"; trap 'rm -rf "$OUT"' EXIT

"$CC" $CFLAGS -shared -o "$OUT/cudart64_12.dll" "$SRC/ksgpu_pe.c" -ladvapi32 -static

# OpenImageDenoise.dll: functions that oidn_pe.c does not have jump to KeyShot's own library
i=0
{ echo '.intel_syntax noprefix'; echo '.text'
  while read -r f; do
    echo "X($f)" >>"$OUT/oidn_exports.h"
    if ! grep -qE "^API [^(]*[ *]$f\(" "$SRC/oidn_pe.c"; then
      echo ".globl $f"
      echo "$f: mov rax, [rip+oidn_table+$((8*i))]; test rax, rax; jnz 1f; call ks_first; mov rax, [rip+oidn_table+$((8*i))]; 1: jmp rax"
      echo ".section .drectve"; echo ".ascii \" -export:$f\""; echo ".text"
    fi
    i=$((i+1))
  done <"$SRC/oidn_names.txt"
  # the first call of all: loads the library with the arguments kept. Two return addresses are on the stack here, so it is on 16 bytes
  echo 'ks_first: push rcx; push rdx; push r8; push r9; sub rsp, 96; movups [rsp+32], xmm0; movups [rsp+48], xmm1; movups [rsp+64], xmm2; movups [rsp+80], xmm3; call oidn_load'
  echo 'movups xmm0, [rsp+32]; movups xmm1, [rsp+48]; movups xmm2, [rsp+64]; movups xmm3, [rsp+80]; add rsp, 96; pop r9; pop r8; pop rdx; pop rcx; ret'
} >"$OUT/oidn_jumps.s"
"$CC" $CFLAGS -shared -I "$OUT" -o "$OUT/OpenImageDenoise.dll" "$SRC/oidn_pe.c" "$OUT/oidn_jumps.s" -ladvapi32 -static

# the other libraries only pass their calls on to cudart64_12.dll
forward() { # forward <library> <function...>
  local lib="$1" f; shift
  { echo "LIBRARY $lib.dll"; echo EXPORTS; for f in "$@"; do case "$f" in *=*) echo "  ${f%%=*} = cudart64_12.${f#*=}" ;; *) echo "  $f = cudart64_12.$f" ;; esac; done; } >"$OUT/fwd.def"
  echo | "$CC" -shared -nostdlib -Wl,--entry=0 -x c - -x none "$OUT/fwd.def" -o "$OUT/$lib.dll"
}
forward nvoptix optixQueryFunctionTable
forward curand64_10 curandCreateGenerator curandGenerateNormal curandSetPseudoRandomGeneratorSeed curandSetStream
# the CUDA part of KeyShot's denoiser library imports these; without them Wine would stop KeyShot at the first call
NO=()
for f in cuCtxGetId cuCtxPopCurrent_v2 cuCtxPushCurrent_v2 cuDestroyExternalMemory cuDeviceGet cuDeviceGetAttribute cuDeviceGetCount \
  cuDeviceGetLuid cuDeviceGetName cuDeviceGetUuid_v2 cuDevicePrimaryCtxRelease_v2 cuDevicePrimaryCtxRetain cuDeviceTotalMem_v2 \
  cuDriverGetVersion cuExternalMemoryGetMappedBuffer cuFuncSetAttribute cuGetErrorString cuImportExternalMemory cuInit cuLaunchKernel \
  cuMemAllocHost_v2 cuMemAllocManaged cuMemAlloc_v2 cuMemFreeHost cuMemFree_v2 cuMemcpy cuMemcpyAsync cuMemcpyDtoDAsync_v2 \
  cuMemcpyDtoD_v2 cuMemcpyDtoHAsync_v2 cuMemcpyDtoH_v2 cuMemcpyHtoDAsync_v2 cuMemcpyHtoD_v2 cuMemsetD8Async cuModuleGetFunction \
  cuModuleLoadFatBinary cuModuleUnload cuPointerGetAttributes cuStreamAddCallback cuStreamCreate cuStreamDestroy_v2 cuStreamSynchronize; do
  NO+=("$f=ks_no_device")
done
forward nvcuda cuCtxGetCurrent "${NO[@]}"

# Wine loads a library as one of its own only with its mark at byte 64. The mark at 96 is ours: apply-config.sh replaces and removes
# only files that have it.
for f in cudart64_12 curand64_10 nvcuda nvoptix OpenImageDenoise; do
  [ "$(od -An -tu4 -j60 -N4 "$OUT/$f.dll" | tr -d ' ')" -ge 128 ] || { echo "$f.dll: no room for the marks" >&2; exit 1; }
  printf 'Wine builtin DLL\0' | dd of="$OUT/$f.dll" bs=1 seek=64 conv=notrunc 2>/dev/null
  printf 'se-keyshot-gpu\0' | dd of="$OUT/$f.dll" bs=1 seek=96 conv=notrunc 2>/dev/null
done

clang -arch x86_64 -mmacosx-version-min=15.0 -O2 -Wall -fobjc-arc -fvisibility=hidden -dynamiclib "$SRC/ksgpu_mac.m" \
  -framework Foundation -weak_framework Metal -o "$OUT/libksgpu.dylib"
if [ -d "$DEST/oidn/lib" ]; then
  clang -arch arm64 -mmacosx-version-min=15.0 -O2 -Wall -fobjc-arc -I "$DEST/oidn/include" "$SRC/denoise-helper.m" -L "$DEST/oidn/lib" \
    -lOpenImageDenoise -Wl,-rpath,@executable_path/oidn/lib -framework Metal -framework Foundation -o "$OUT/ksgpu-denoise"
else
  rm -f "$DEST/ksgpu-denoise"
  echo "Intel's Open Image Denoise is not in $DEST/oidn - KeyShot will denoise with its own library on the CPU." >&2
fi

for f in libksgpu.dylib ksgpu-denoise; do if [ -f "$OUT/$f" ]; then codesign -f -s - "$OUT/$f" 2>/dev/null; fi; done

# moved, not copied over: a KeyShot that is open keeps the files it has. cudart64_12.dll comes last: setup.sh looks at its date
for f in libksgpu.dylib ksgpu-denoise curand64_10.dll nvcuda.dll nvoptix.dll OpenImageDenoise.dll cudart64_12.dll; do
  if [ -f "$OUT/$f" ]; then mv -f "$OUT/$f" "$DEST/$f"; fi
done
echo "Built: $DEST"
