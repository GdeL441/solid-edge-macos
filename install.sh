#!/usr/bin/env bash
# Sets up the MetalSharp Wine 17.0 prefix and installs Solid Edge Community 2026 inside it.
# Installs .NET 4.8, WebView2, VC++ 2022, Solid Edge 2026, custom d2d1/opengl32 DLLs,
# Selawik fonts, Wine Gecko 2.47.4, PDF printer, optional KeyShot Studio 2025.1, and all optimizations.
set -euo pipefail
source "$(dirname "$0")/env.sh"

step() { printf '\n==> %s\n' "$*"; }

# NGen (.NET precompilation) often hangs at 100% CPU under Wine, blocking the .NET installer.
# This watchdog terminates NGen processes that have been running for more than 5 minutes.
ngen_watchdog() {
  set +e +o pipefail
  while true; do
    ps -axo pid=,etime=,command= | grep -E '(mscorsvw|ngen)\.exe' | grep -v grep | while read -r pid et _; do
      min=$(echo "$et" | awk -F'[-:]' '{n=NF; print (n>=3 ? $(n-2)*60 : 0) + $(n-1)}')
      [ "$min" -ge 5 ] && kill "$pid" 2>/dev/null && echo "Killed NGen process $pid (ran for $et)"
    done
    sleep 30
  done
}

step "Create Wine prefix ($WINEPREFIX, MetalSharp Wine 17.0)"
# Only for a new prefix: on a prefix with .NET 4.8, "wineboot -u" hangs indefinitely in Wow64Install.
if [ ! -f "$WINEPREFIX/system.reg" ]; then
  "$WINE" wineboot -u
fi
"$WINESERVER" -w

step "winetricks: .NET Framework 4.8 (takes ~30-45 min)"
# Wine Mono registers as .NET 4.7 in both 64-bit and 32-bit registry views. Remove Mono first
# and clear both views so dotnet48 installs cleanly (only while dotnet48 is not yet recorded).
if ! grep -qsx dotnet48 "$WINEPREFIX/winetricks.log"; then
  WINE="$WINE" winetricks -q --unattended remove_mono
  "$WINESERVER" -w
  for k in 'HKLM\Software\Microsoft\NET Framework Setup\NDP\v4' 'HKLM\Software\Wow6432Node\Microsoft\NET Framework Setup\NDP\v4'; do
    "$WINE" reg delete "$k" /f >/dev/null 2>&1 || true
  done
  "$WINESERVER" -w
fi
ngen_watchdog & WATCHDOG=$!
trap 'kill $WATCHDOG 2>/dev/null || true' EXIT
WINE="$WINE" winetricks -q --unattended dotnet48 2>&1 | tee "$SE_LOGS/winetricks-dotnet48.log"

step "Disable .NET optimization service (NGen)"
"$WINESERVER" -k || true
for svc in clr_optimization_v4.0.30319_32 clr_optimization_v4.0.30319_64; do
  "$WINE" reg add "HKLM\\System\\CurrentControlSet\\Services\\$svc" /v Start /t REG_DWORD /d 4 /f || true
done
"$WINESERVER" -w

step "winetricks: set Windows version to Windows 11"
WINE="$WINE" winetricks -q win11

step "Mac keyboard: Cmd = Ctrl, right Option = Alt, left Option kept for special characters"
for v in LeftCommandIsCtrl RightCommandIsCtrl RightOptionIsAlt; do
  "$WINE" reg add "HKCU\\Software\\Wine\\Mac Driver" /v "$v" /t REG_SZ /d y /f
done
"$WINE" reg add "HKCU\\Software\\Wine\\Mac Driver" /v LeftOptionIsAlt /t REG_SZ /d n /f
# Do not float "always on top" windows above other Mac apps when Solid Edge is inactive.
"$WINE" reg add "HKCU\\Software\\Wine\\Mac Driver" /v WindowsFloatWhenInactive /t REG_SZ /d none /f

step "Disable Wine crash dialog (backtrace goes to log)"
"$WINE" reg add "HKCU\\Software\\Wine\\WineDbg" /v ShowCrashDialog /t REG_DWORD /d 0 /f || true

step "Graphics: Mullion (D3D10/D3D11/DXGI -> Metal) and custom Direct2D (SVG + shared device + pools)"
for f in d3d10core.dll d3d11.dll dxgi.dll winemetal.dll; do
  [ -f "$MS_CONTENTS/lib/dxmt/x86_64-windows/$f" ] && cp -f "$MS_CONTENTS/lib/dxmt/x86_64-windows/$f" "$WINEPREFIX/drive_c/windows/system32/$f"
  [ -f "$MS_CONTENTS/lib/dxmt/i386-windows/$f" ] && cp -f "$MS_CONTENTS/lib/dxmt/i386-windows/$f" "$WINEPREFIX/drive_c/windows/syswow64/$f"
done
D2D1_CUSTOM="$SE_ROOT/d2d1-build/out/d2d1.dll"
[ -f "$D2D1_CUSTOM" ] || "$SE_ROOT/d2d1-build/build.sh"
cp -f "$D2D1_CUSTOM" "$WINEPREFIX/drive_c/windows/system32/d2d1.dll"
"$WINE" reg add "HKCU\\Software\\Wine\\DllOverrides" /v d2d1 /t REG_SZ /d native /f
for f in d3d10core d3d11 dxgi winemetal; do
  "$WINE" reg add "HKCU\\Software\\Wine\\DllOverrides" /v "$f" /t REG_SZ /d native,builtin /f
done
"$WINESERVER" -w

step "Microsoft Edge WebView2 Runtime (required by Solid Edge on startup)"
WV2="$SE_ROOT/downloads/MicrosoftEdgeWebView2RuntimeInstallerX64.exe"
if [ ! -s "$WV2" ]; then
  mkdir -p "$SE_ROOT/downloads"
  curl -fL --retry 3 -o "$WV2.part" "https://go.microsoft.com/fwlink/?linkid=2124701"
  mv "$WV2.part" "$WV2"
fi
"$SE_ROOT/install-webview2.sh"

step "Visual C++ 2022 Redistributable (from the installer package)"
"$WINE" "$SE_INSTALLER/ISSetupPrerequisites/MS VC++ 2022 Redist (x64)/VC_redist.x64.exe" /install /quiet /norestart || true
"$WINESERVER" -w

step "Install Solid Edge 2026 (silent, log: logs/msi-install.log)"
# Mount the installer folder as drive S: and pass short Windows paths to msiexec so Wine avoids
# long-path buffer issues. The log is written inside the prefix and copied to logs/ afterwards.
DRIVE_S="$WINEPREFIX/dosdevices/s:"
ln -sfn "$SE_INSTALLER" "$DRIVE_S"
rm -f "$WINEPREFIX/drive_c/windows/temp/msi-install.log"
MSI_ARGS=(/i 'S:\Siemens Solid Edge 2026.msi' /qn /norestart 'LICENSEDIR=S:\LicenseFile' /l*v 'C:\windows\temp\msi-install.log')
[ -n "${SE_USER_NAME:-}" ] && MSI_ARGS+=("USERNAME=${SE_USER_NAME}")
if [ -n "${SE_ORGANIZATION:-}" ]; then
  MSI_ARGS+=("ORGANIZATION=${SE_ORGANIZATION}" "COMPANYNAME=${SE_ORGANIZATION}")
fi
"$WINE" msiexec "${MSI_ARGS[@]}" \
  || echo "msiexec exited with code $? (often 103 under Wine despite success) - checking Edge.exe."
"$WINESERVER" -w
cp "$WINEPREFIX/drive_c/windows/temp/msi-install.log" "$SE_LOGS/msi-install.log" 2>/dev/null || true
rm -f "$DRIVE_S"

if [ -f "$SE_EXE" ]; then
  step "Build opengl32 wrapper for WineMetalGL 4.9.1"
  if [ ! -f "$SE_ROOT/opengl-wrapper/out/opengl32.dll" ] || [ ! -f "$SE_ROOT/opengl-wrapper/out/wmgl_opengl32.dll" ]; then
    "$SE_ROOT/opengl-wrapper/build.sh"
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
    if ! "$SE_ROOT/install-keyshot.sh"; then
      echo "Warning: KeyShot Studio installation failed (see $SE_LOGS/keyshot-install.log) - continuing without KeyShot. Retry later with ./install-keyshot.sh." >&2
    fi
  fi
  "$SE_ROOT/apply-config.sh"
  step "Done. Launch with: ./start.sh"
else
  echo "Edge.exe not found - see $SE_LOGS/msi-install.log" >&2
  exit 1
fi
