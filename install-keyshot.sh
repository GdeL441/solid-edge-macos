#!/usr/bin/env bash
# Installs the bundled KeyShot Studio 2025.1 (14.0.1.2) from the Solid Edge 2026 installer
# inside $WINEPREFIX and normalizes the HKLM/HKCU SOFTWARE\Luxion detection keys.
#
# Usage:
#   ./install-keyshot.sh          # install if missing, then verify/repair registry keys
#   ./install-keyshot.sh --force  # re-run the silent installer even if keyshot.exe exists
set -euo pipefail
source "$(dirname "$0")/env.sh"

step() { printf '\n==> %s\n' "$*"; }

FORCE=0
for arg in "$@"; do
  case "$arg" in
    --force) FORCE=1 ;;
    *) echo "Unknown option: $arg" >&2; exit 2 ;;
  esac
done

if [ "${SE_INSTALL_KEYSHOT:-1}" = "0" ] && [ "$FORCE" = 0 ]; then
  echo "Skipping KeyShot installation (SE_INSTALL_KEYSHOT=0)."
  exit 0
fi

KS_INST="$SE_INSTALLER/ISSetupPrerequisites/Keyshot/keyshot_w64.exe"
KS_DIR="$WINEPREFIX/drive_c/Program Files/KeyShot Studio"
KS_BIN="$KS_DIR/bin"
KS_EXE="$KS_BIN/keyshot.exe"

if [ ! -f "$KS_EXE" ] || [ "$FORCE" = 1 ]; then
  if [ ! -f "$KS_INST" ]; then
    echo "KeyShot installer not found: $KS_INST" >&2
    echo "Make sure the Solid Edge 2026 installer has been extracted to $SE_INSTALLER." >&2
    exit 1
  fi

  step "Stop running Wine processes before installing KeyShot"
  if pgrep -qf 'Program[/\\]Edge\.exe'; then
    echo "Solid Edge is running - save your work and close it first." >&2
    exit 1
  fi
  "$WINESERVER" -k 2>/dev/null || true
  "$WINESERVER" -w 2>/dev/null || true

  LW_S="$WINEPREFIX/dosdevices/s:"
  cleanup() {
    rm -f "$LW_S"
  }
  trap cleanup EXIT
  ln -sfn "$SE_INSTALLER" "$LW_S"

  step "Install KeyShot Studio 2025.1 silently (this takes ~1–3 minutes)"
  "$WINE" 'S:\ISSetupPrerequisites\Keyshot\keyshot_w64.exe' /S /AllUsers /no-firewall-rules \
    2>&1 | tee "$SE_LOGS/keyshot-install.log" || true

  # Wait briefly for wineserver to settle, then terminate any lingering updater/daemon helpers
  # (lux_upd.exe, keyshot_daemon.exe, crashpad_handler.exe) that may keep wineserver open.
  sleep 2
  "$WINESERVER" -k 2>/dev/null || true
  "$WINESERVER" -w 2>/dev/null || true

  if [ ! -f "$KS_EXE" ]; then
    echo "KeyShot installation failed: $KS_EXE not found (see $SE_LOGS/keyshot-install.log)" >&2
    exit 1
  fi
  if [ ! -f "$KS_BIN/luxkeyshotlive6_64.so" ]; then
    echo "KeyShot LiveLink library missing: $KS_BIN/luxkeyshotlive6_64.so" >&2
    exit 1
  fi

  step "Verify KeyShot COM reader registrations"
  for dll in KeyShot-ih.dll SEReader.dll SEFacet.dll; do
    if [ -f "$KS_BIN/$dll" ]; then
      "$WINE" regsvr32 /s "C:\\Program Files\\KeyShot Studio\\bin\\$dll" >/dev/null 2>&1 || true
    fi
  done
  "$WINESERVER" -w 2>/dev/null || true
else
  step "KeyShot Studio already installed ($KS_EXE) – verifying registry keys"
fi

step "Normalize SOFTWARE\\Luxion registry keys for Solid Edge detection"
KS_VER_RAW="$("$WINE" reg query 'HKLM\SOFTWARE\Luxion' /v KeyShotVersion 2>/dev/null | awk '/KeyShotVersion/ { $1=$2=""; sub(/^[ \t]+/, ""); print; exit }' | tr -d '\r' || true)"
if [ -z "$KS_VER_RAW" ]; then
  KS_VER_RAW="$("$WINE" reg query 'HKCU\Software\Luxion' /v KeyShotVersion 2>/dev/null | awk '/KeyShotVersion/ { $1=$2=""; sub(/^[ \t]+/, ""); print; exit }' | tr -d '\r' || true)"
fi
KS_VER="${KS_VER_RAW:-KeyShot 14}"
echo "Detected KeyShotVersion: $KS_VER"

for hive in HKLM HKCU; do
  "$WINE" reg add "${hive}\\SOFTWARE\\Luxion" /v KeyShotVersion /t REG_SZ /d "$KS_VER" /f >/dev/null
  "$WINE" reg add "${hive}\\SOFTWARE\\Luxion" /v KeyShotActivePath /t REG_SZ /d 'C:\Program Files\KeyShot Studio\bin' /f >/dev/null
  "$WINE" reg add "${hive}\\SOFTWARE\\Luxion\\${KS_VER}" /v BinFolder /t REG_SZ /d 'C:\Program Files\KeyShot Studio\bin' /f >/dev/null
  "$WINE" reg add "${hive}\\SOFTWARE\\Luxion\\${KS_VER}" /v BinName /t REG_SZ /d 'C:\Program Files\KeyShot Studio\bin\keyshot.exe' /f >/dev/null
  "$WINE" reg add "${hive}\\SOFTWARE\\Luxion\\${KS_VER}" /v CurrentVersion /t REG_SZ /d '14.0.1.2' /f >/dev/null
  "$WINE" reg add "${hive}\\SOFTWARE\\Luxion\\${KS_VER}" /v LiveLinkPort /t REG_DWORD /d 3141 /f >/dev/null
done
"$WINESERVER" -w 2>/dev/null || true

step "KeyShot Studio 2025.1 ready"
