#!/usr/bin/env bash
# Translates the GPU programs of the installed KeyShot for Metal, into out/programs (about 10 seconds, once). They stay on this Mac:
# KeyShot's licence does not allow passing them on, so they are not in git, the app or the DMG. In the app, the launcher runs this in a
# copy of the folder next to the Windows drive.
#   prepare.sh <KeyShot Studio/bin>
# Ends with 0 when KeyShot can render on the GPU. Otherwise it says why not, and apply-config.sh leaves the GPU off.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"; OUT="$HERE/out"; KS="$1"; T="$HERE/translate"
no() { echo "KeyShot GPU mode stays off: $*" >&2; exit 1; }

[ -f "$KS/keyshot.exe" ] || no "KeyShot is not installed."
[ "$(sysctl -n hw.optional.arm64 2>/dev/null || true)" = 1 ] || no "it needs an Apple Silicon Mac."
[ "$(sw_vers -productVersion | cut -d. -f1)" -ge 15 ] || no "it needs macOS 15 or newer."
for f in libksgpu.dylib cudart64_12.dll curand64_10.dll nvcuda.dll nvoptix.dll OpenImageDenoise.dll; do
  [ -f "$OUT/$f" ] || no "$f is missing in $OUT. In the project folder, ./setup.sh builds it."
done
if printf %s "$OUT" | LC_ALL=C grep -q '[^ -~]'; then no "the path of this folder has letters outside plain ASCII: $OUT"; fi

# KeyShot 2025.1 (14.0.1.2) as it comes with Solid Edge 2026. The stand-ins are made for exactly these files.
KNOWN="681e6a4c29fd369d868ecd501e0aa1dfff262209103c073cbe2bb3b6f6504a78
2a44eb4429ce35a99a98a9ef65ca55ec93cbeb16d02cb1ebe53c875b1df17294
9496d19f4709f8645d5d19c7b37b19da1b5babb483c16cfe259188ba7d6b1647"
for f in luxoptix.so luxtextures2.so OpenImageDenoise.dll; do [ -f "$KS/$f" ] || no "$f is missing in KeyShot's folder."; done
SUMS="$(shasum -a 256 "$KS/luxoptix.so" "$KS/luxtextures2.so" "$KS/OpenImageDenoise.dll" "$T/ptx2msl.py" "$T/runtime.h.metal" "$T/launch.metal" | cut -c1-64)"
[ "$(head -3 <<<"$SUMS")" = "$KNOWN" ] || no "this is not the KeyShot 2025.1 (14.0.1.2) that it was made for."

# KeyShot's own denoiser library under a second name: our OpenImageDenoise.dll passes on to it what it does not do itself
cmp -s "$KS/OpenImageDenoise.dll" "$OUT/ksgpu-own-oidn.dll" || cp -f "$KS/OpenImageDenoise.dll" "$OUT/ksgpu-own-oidn.dll"

[ "$(cat "$OUT/programs/source.txt" 2>/dev/null || true)" = "$SUMS" ] && exit 0
echo "Translating KeyShot's GPU programs for Metal (once, about 10 seconds) ..."
rm -rf "$OUT/programs.new"
# The app's launcher runs under Rosetta, where Apple's python3 does not start
PY=(python3); [ -d /Library/Apple/usr/libexec/oah ] && PY=(arch -arm64 python3)
"${PY[@]}" -I "$T/ptx2msl.py" --luxoptix "$KS/luxoptix.so" "$OUT/programs.new" "$KS/luxtextures2.so" >"$OUT/translate.log" 2>&1 \
  || no "the translation failed, see $OUT/translate.log"
printf '%s\n' "$SUMS" >"$OUT/programs.new/source.txt"
rm -rf "$OUT/programs"; mv "$OUT/programs.new" "$OUT/programs"
