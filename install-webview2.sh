#!/usr/bin/env bash
# Silently installs the Microsoft Edge WebView2 Runtime (Evergreen Standalone x64) into the Wine prefix.
# Source: https://go.microsoft.com/fwlink/?linkid=2124701 (signed by Microsoft Corporation).
# Called by install.sh, but can also be run standalone later.
set -euo pipefail
source "$(dirname "$0")/env.sh"

WV2="$SE_ROOT/downloads/MicrosoftEdgeWebView2RuntimeInstallerX64.exe"
[ -f "$WV2" ] || { echo "Installer missing: $WV2" >&2; exit 1; }
if pgrep -qf 'Program[/\\]Edge\.exe'; then
  echo "Solid Edge is running - save your work and close it first." >&2
  exit 1
fi

# WebView2 (Chromium) only runs stably under Wine with a Windows 7 version setting and without the sandbox.
"$WINE" reg add "HKCU\\Software\\Wine\\AppDefaults\\msedgewebview2.exe" /v Version /t REG_SZ /d win7 /f >/dev/null
"$WINE" reg add "HKCU\\Environment" /v WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS /t REG_SZ /d "--no-sandbox" /f >/dev/null
# Solid Edge ignores WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS – Chromium flags only take effect via the
# WebView2 policy (finding from JustNotesa/solid-edge-wine-fixes).
WV2_SCALE="1"
if [ "${SE_RETINA_UI:-1}" = "1" ]; then
  WV2_SCALE="$(python3 -c 'import sys; print(f"{int(sys.argv[1])/96.0:g}")' "${SE_DPI:-192}")"
fi
WV2_ARGS="--no-sandbox --disable-gpu --disable-gpu-compositing --disable-direct-composition --disable-d3d11 --disable-software-rasterizer --num-raster-threads=4 --disable-background-networking --disable-component-update --disable-sync --disable-translate --disable-extensions --disable-default-apps --no-first-run --disable-features=msSmartScreenProtection,Translate,MediaRouter,OptimizationHints,CalculateNativeWinOcclusion --high-dpi-support=1 --force-device-scale-factor=$WV2_SCALE"
for h in HKCU HKLM; do
  "$WINE" reg add "$h\\Software\\Policies\\Microsoft\\Edge\\WebView2\\AdditionalBrowserArguments" /v Edge.exe /t REG_SZ /d "$WV2_ARGS" /f >/dev/null
done
# WebView2 draws via DirectComposition (CreateSwapChainForComposition), which can render blank
# under translated D3D11 layers. Use Wine's built-in Direct3D only for msedgewebview2.exe.
for f in d3d11 dxgi d2d1 d3d10core; do
  "$WINE" reg add "HKCU\\Software\\Wine\\AppDefaults\\msedgewebview2.exe\\DllOverrides" /v "$f" /t REG_SZ /d builtin /f >/dev/null
done

"$WINE" "$WV2" /silent /install >"$SE_LOGS/webview2-install.log" 2>&1 \
  || echo "WebView2 installer exited with code $? - see logs/webview2-install.log"

# Otherwise Edge update services keep running indefinitely (blocking "wineserver -w" and wasting CPU).
for svc in edgeupdate edgeupdatem MicrosoftEdgeElevationService; do
  "$WINE" reg add "HKLM\\System\\CurrentControlSet\\Services\\$svc" /v Start /t REG_DWORD /d 4 /f >/dev/null 2>&1 || true
done
"$WINE" reg delete "HKLM\\Software\\Microsoft\\Windows\\CurrentVersion\\Run" /v MicrosoftEdgeAutoLaunch /f >/dev/null 2>&1 || true
"$WINE" reg delete "HKLM\\Software\\Wow6432Node\\Microsoft\\Windows\\CurrentVersion\\Run" /v MicrosoftEdgeUpdate /f >/dev/null 2>&1 || true
"$WINESERVER" -k || true

APPDIR="$WINEPREFIX/drive_c/Program Files (x86)/Microsoft/EdgeWebView/Application"
if ls "$APPDIR"/*/msedgewebview2.exe >/dev/null 2>&1; then
  echo "WebView2 installed: $(ls "$APPDIR" | grep -E '^[0-9.]+$' | head -1)"
else
  echo "WebView2 not found under $APPDIR" >&2
  exit 1
fi
