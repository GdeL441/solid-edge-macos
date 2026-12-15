#!/usr/bin/env bash
# Sets up the Wine environment and installs Solid Edge Community 2026 inside it.
# Similar to cryinkfly: dedicated prefix, winetricks win11, then the original installer.
# Additionally: VC++ 2022 and .NET 4.8 (Solid Edge requires both), silent installation (no click-through dialogs).
set -euo pipefail
source "$(dirname "$0")/env.sh"

step() { printf '\n==> %s\n' "$*"; }

# NGen (.NET precompilation) often hangs indefinitely at 100% CPU under Wine, blocking the
# .NET installer. This watchdog kills NGen processes that have been running for more than 5 minutes.
ngen_waechter() {
  # Runs as a background subshell and would otherwise inherit "set -e"/pipefail: if grep finds no NGen (yet),
  # the watchdog would silently exit on the first iteration.
  set +e +o pipefail
  while true; do
    ps -axo pid=,etime=,command= | grep -E '(mscorsvw|ngen)\.exe' | grep -v grep | while read -r pid et _; do
      min=$(echo "$et" | awk -F'[-:]' '{n=NF; print (n>=3 ? $(n-2)*60 : 0) + $(n-1)}')
      [ "$min" -ge 5 ] && kill "$pid" 2>/dev/null && echo "Killed NGen process $pid (ran for $et)"
    done
    sleep 30
  done
}

step "Create Wine prefix ($WINEPREFIX, runtime $SE_RUNTIME)"
# Only for a new prefix: on a prefix with .NET 4.8, "wineboot -u" hangs indefinitely in the 32-bit part
# (rundll32 setupapi,InstallHinfSection Wow64Install) – e.g., when setup.sh is re-run after a later failure.
if [ ! -f "$WINEPREFIX/system.reg" ]; then
  $NIEDRIG "$WINE" wineboot -u
fi
"$WINESERVER" -w

step "winetricks: .NET Framework 4.8 (takes approx. 30–45 min)"
# Wine Mono (shared install) registers itself as .NET 4.7 – in both the 64-bit AND 32-bit registry views. When
# removing it, Mono uninstallation fails due to missing Framework\v4.0.30319\diasymreader.dll, and its rollback
# rewrites the keys; winetricks then only deletes the 64-bit view. The 32-bit .NET 4 installer reads
# Wow6432Node, reports "already installed", and exits with success without doing anything → dotnet48 aborts with
# "ngen.exe not found". Therefore remove Mono here manually and ONLY THEN clear both views
# (dotnet40/48 then call remove_mono again with no effect). Only while .NET 4.8 is missing – on a re-run,
# deleting these keys would otherwise remove the real .NET 4.8 registration (winetricks skips dotnet48 then).
if ! grep -qsx dotnet48 "$WINEPREFIX/winetricks.log"; then
  WINE="$WINE" winetricks -q --unattended remove_mono
  "$WINESERVER" -w
  for k in 'HKLM\Software\Microsoft\NET Framework Setup\NDP\v4' 'HKLM\Software\Wow6432Node\Microsoft\NET Framework Setup\NDP\v4'; do
    "$WINE" reg delete "$k" /f >/dev/null 2>&1 || true
  done
  "$WINESERVER" -w
fi
ngen_waechter & WAECHTER=$!
trap 'kill $WAECHTER 2>/dev/null || true' EXIT
WINE="$WINE" $NIEDRIG winetricks -q --unattended dotnet48 2>&1 | tee "$SE_LOGS/winetricks-dotnet48.log"

step "Disable .NET optimization service (NGen)"
"$WINESERVER" -k || true
for svc in clr_optimization_v4.0.30319_32 clr_optimization_v4.0.30319_64; do
  "$WINE" reg add "HKLM\\System\\CurrentControlSet\\Services\\$svc" /v Start /t REG_DWORD /d 4 /f || true
done
"$WINESERVER" -w

step "winetricks: set Windows version to Windows 11"
WINE="$WINE" winetricks -q win11

step "Mac keyboard: Cmd = Ctrl (Cmd+C/V/Z like on Mac), right Option = Alt, left Option kept for @ € { }"
for v in LeftCommandIsCtrl RightCommandIsCtrl RightOptionIsAlt; do
  "$WINE" reg add "HKCU\\Software\\Wine\\Mac Driver" /v "$v" /t REG_SZ /d y /f
done
"$WINE" reg add "HKCU\\Software\\Wine\\Mac Driver" /v LeftOptionIsAlt /t REG_SZ /d n /f
# Do not float "always on top" windows (mini toolbars, context menus) above other Mac apps
# when Solid Edge is in the background (default "nonfullscreen" lets them float over everything).
"$WINE" reg add "HKCU\\Software\\Wine\\Mac Driver" /v WindowsFloatWhenInactive /t REG_SZ /d none /f

step "Disable Wine crash dialog (backtrace goes to log)"
"$WINE" reg add "HKCU\\Software\\Wine\\WineDbg" /v ShowCrashDialog /t REG_DWORD /d 0 /f || true

step "Graphics: DXVK-macOS (Direct3D 10/11 → Vulkan → Metal) and patched Direct2D"
# Wine's built-in Direct3D only reaches feature level 9_3 on macOS; Direct2D requires 10_0.
DXVK="$SE_ROOT/runtime/dxvk/dxvk-macOS-async-v1.10.3-20230507"
for f in d3d10core d3d11 dxgi; do
  cp "$DXVK/x64/$f.dll" "$WINEPREFIX/drive_c/windows/system32/"
  cp "$DXVK/x32/$f.dll" "$WINEPREFIX/drive_c/windows/syswow64/"
done
# d2d1: release order fixed (otherwise use-after-free with DXVK), see patches/patch-d2d1.py.
# Prefers d2d1 with SVG support (nanosvg, Wine 11.21) from JustNotesa/solid-edge-wine-fixes –
# without SVG, the ribbon icons stay blank.
# First choice: custom build (d2d1-build/, Wine 11.21 + SVG + one shared D3D device per thread instead of per factory,
# release order already fixed in source) – otherwise ~200 leaked DXVK devices, see docs/threads-und-haenger.md.
D2D1_EIGEN="$SE_ROOT/d2d1-build/out/d2d1.dll"
if [ -f "$D2D1_EIGEN" ]; then
  cp "$D2D1_EIGEN" "$WINEPREFIX/drive_c/windows/system32/d2d1.dll"
else
  D2D1_QUELLE="$SE_ROOT/downloads/se-wine-fixes/d2d1.dll"
  [ -f "$D2D1_QUELLE" ] || D2D1_QUELLE="$WINE_BIN/../lib/wine/x86_64-windows/d2d1.dll"
  python3 -I "$SE_ROOT/patches/patch-d2d1.py" "$D2D1_QUELLE" "$WINEPREFIX/drive_c/windows/system32/d2d1.dll"
fi
for f in d3d10core d3d11 dxgi d2d1; do
  "$WINE" reg add "HKCU\\Software\\Wine\\DllOverrides" /v "$f" /t REG_SZ /d native /f
done
"$WINESERVER" -w

step "Microsoft Edge WebView2 Runtime (required by Solid Edge on startup)"
WV2="$SE_ROOT/downloads/MicrosoftEdgeWebView2RuntimeInstallerX64.exe"
if [ ! -f "$WV2" ]; then
  mkdir -p "$SE_ROOT/downloads"
  curl -sL -o "$WV2" "https://go.microsoft.com/fwlink/?linkid=2124701"
fi
"$SE_ROOT/install-webview2.sh"

step "Visual C++ 2022 Redistributable (from the installer package)"
$NIEDRIG "$WINE" "$SE_INSTALLER/ISSetupPrerequisites/MS VC++ 2022 Redist (x64)/VC_redist.x64.exe" /install /quiet /norestart || true
"$WINESERVER" -w

step "Install Solid Edge 2026 (silent, log: logs/msi-install.log)"
# Temporarily mount the installer folder as drive S: and pass only short Windows paths to msiexec: with a
# Unix path, Wine's msiexec crashes if the project is nested somewhat deeply (page fault, path text overwrites
# the return address; log stays empty). The log is written inside the prefix and copied to logs/ afterwards.
LW_S="$WINEPREFIX/dosdevices/s:"
ln -sfn "$SE_INSTALLER" "$LW_S"
rm -f "$WINEPREFIX/drive_c/windows/temp/msi-install.log"
$NIEDRIG "$WINE" msiexec /i 'S:\Siemens Solid Edge 2026.msi' /qn /norestart LICENSEDIR='S:\LicenseFile' \
  /l*v 'C:\windows\temp\msi-install.log' \
  || echo "msiexec exited with code $? (often 103 under Wine despite success) – what matters is whether Edge.exe is present."
"$WINESERVER" -w
cp "$WINEPREFIX/drive_c/windows/temp/msi-install.log" "$SE_LOGS/msi-install.log" 2>/dev/null || true
rm -f "$LW_S"

if [ -f "$SE_EXE" ]; then
  step "OpenGL for the 3D viewport: Mesa + WineMetalGL"
  "$SE_ROOT/opengl-wrapper/build.sh" "$SE_ROOT/runtime/mesa-22.0.3" || true
  "$SE_ROOT/install-opengl.sh"
  [ -x "$SE_ROOT/install-winemetalgl.sh" ] && "$SE_ROOT/install-winemetalgl.sh"

  if [ ! -f "$SE_ROOT/runtime/gecko/wine-gecko-2.47.4-x86_64.msi" ]; then
    step "Solid Edge: disable IE start window (otherwise covers 3D viewport)"
    # From JustNotesa/solid-edge-wine-fixes (only needed when Wine Gecko is absent).
    "$WINE" reg add 'HKCU\Software\Wine\AppDefaults\Edge.exe\DllOverrides' /v mshtml /t REG_SZ /d "" /f
    "$WINE" reg add 'HKCU\Software\Wine\AppDefaults\Edge.exe\DllOverrides' /v ieframe /t REG_SZ /d "" /f
  fi
  step "Solid Edge: disable Ordered/Synchronous popup"
  "$WINE" reg add 'HKCU\Software\Siemens\Solid Edge\Version 226\PrefSets\Options-General' \
    /v DoNotShowOrderedDefaultDialog /t REG_BINARY /d 06000000000000000100000000000000 /f

  step "Drafting standard for new documents: $SE_STANDARD"
  "$SE_ROOT/set-standard.sh"
  step "UI fonts (Selawik) and Retina DPI"
  "$SE_ROOT/install-fonts.sh"
  if [ "${SE_INSTALL_KEYSHOT:-1}" = "1" ] && [ -x "$SE_ROOT/install-keyshot.sh" ] && [ -f "$SE_INSTALLER/ISSetupPrerequisites/Keyshot/keyshot_w64.exe" ]; then
    step "Install KeyShot Studio 2025.1 for Solid Edge"
    "$SE_ROOT/install-keyshot.sh"
  fi
  "$SE_ROOT/apply-config.sh"
  step "Done. Launch with: ./start.sh"
else
  echo "Edge.exe not found – see $SE_LOGS/msi-install.log" >&2
  exit 1
fi
