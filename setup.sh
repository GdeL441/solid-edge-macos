#!/usr/bin/env bash
# Sets up Solid Edge 2026 Community Edition on this Mac – one command, fully automated.
#
#   ./setup.sh                 set up, then launch with ./start.sh
#   ./setup.sh --app           also create "Solid Edge 2026.app" under /Applications (double-click to launch);
#                              asks for the mode: portable (default, everything inside the app) or installed
#   ./setup.sh --portabel      or --installiert: like --app, sets mode without prompting
#   ./setup.sh --dmg           also build a DMG for your other Macs (do not redistribute publicly!)
#   ./setup.sh --selbst-bauen  build the two custom DLLs from source instead of downloading from GitHub Release
#   ./setup.sh --aufraeumen    after --app, delete build files (installer copy, runtimes, prefix; app remains)
#   ./setup.sh --starten       launch the app or Solid Edge at the end
#
# What you need to do yourself: download the Solid Edge installer from Siemens (free registration) and place
# the ZIP file in this folder or ~/Downloads. The script downloads and installs everything else.
# First-time duration: approx. 30–40 minutes (mostly .NET Framework). Safe to re-run – completed steps
# are skipped.
set -euo pipefail
cd "$(dirname "$0")"
ROOT="$PWD"

RELEASE="https://github.com/JustNotesa/solid-edge-macos/releases/latest/download"   # always the latest release
WINE_URL="https://github.com/Gcenx/macOS_Wine_builds/releases/download/11.18/wine-staging-11.18-osx64.tar.xz"
DXVK_NAME="dxvk-macOS-async-v1.10.3-20230507"
DXVK_URL="https://github.com/Gcenx/DXVK-macOS/releases/download/v1.10.3-20230507/$DXVK_NAME.tar.gz"
SIEMENS_URL="https://resources.sw.siemens.com/en-US/download-solid-edge-community-edition"

APP=0; DMG=0; SELBST=0; AUFRAEUMEN=0; STARTEN=0; MODUS=""
DATA="${SE_DATA_DIR:-$HOME/Library/Application Support/SolidEdge2026}"   # app working folder (installed mode)
for a in "$@"; do
  case "$a" in
    --app) APP=1 ;;
    --dmg) DMG=1 ;;
    --selbst-bauen) SELBST=1 ;;
    --aufraeumen) AUFRAEUMEN=1 ;;
    --starten) STARTEN=1 ;;
    --installiert) MODUS=installiert; APP=1 ;;
    --portabel) MODUS=portabel; APP=1 ;;
    -h|--help) sed -n '2,17p' "$0"; exit 0 ;;
    *) echo "Unknown option: $a (see ./setup.sh --help)" >&2; exit 2 ;;
  esac
done

schritt() { printf '\n\033[1;34m==> %s\033[0m\n' "$*"; }
ok()      { printf '    \033[32m✓\033[0m %s\n' "$*"; }
fehler()  { printf '\n\033[1;31mError:\033[0m %s\n' "$*" >&2; exit 1; }
laden()   { # laden <url> <dest>
  [ -s "$2" ] && return 0
  curl -fL --retry 3 --progress-bar -o "$2.part" "$1" && mv "$2.part" "$2"
}

mkdir -p downloads runtime logs

# ---------------------------------------------------------------- App mode (ask right at the start, then
# everything runs unattended)
if [ "$APP" = 1 ] && [ -z "$MODUS" ]; then
  if [ -f "$DATA/prefix/.se-ready" ]; then
    MODUS=installiert   # existing installation: update, settings are preserved
  elif [ -t 0 ]; then
    cat <<FRAGE

    How should the app be set up?
      1) Portable (recommended): everything goes inside Solid Edge 2026.app – deleting the app removes Solid Edge
         and all dependencies completely. Drawings in your Mac folders remain untouched.
         After copying to another Mac, the first launch takes a long time (macOS scans all 13 GB).
      2) Installed: Wine goes into the app, the Windows environment with your Solid Edge settings goes into
         ~/Library/Application Support/SolidEdge2026. Updating the app preserves your settings.
         To remove it, "Solid Edge deinstallieren" is placed next to the app.
FRAGE
    while :; do
      printf '    Choice [1]: '
      read -r a || a=""
      case "$a" in ""|1|p|P|portabel) MODUS=portabel; break ;; 2|i|I|installiert) MODUS=installiert; break ;; esac
    done
  else
    MODUS=portabel
  fi
fi

# ---------------------------------------------------------------- 1. Check Mac
schritt "Check Mac"
[ "$(uname -s)" = Darwin ] || fehler "This script is for macOS."
if [ "$(uname -m)" = arm64 ]; then
  if ! arch -x86_64 /usr/bin/true 2>/dev/null; then
    echo "    Rosetta 2 is missing – installing now (accepting the Apple license)."
    softwareupdate --install-rosetta --agree-to-license || sudo softwareupdate --install-rosetta --agree-to-license
  fi
  ok "Apple Silicon with Rosetta 2"
else
  ok "Intel Mac (untested, but should work)"
fi
FREI=$(df -g "$ROOT" | awk 'NR==2 {print $4}')
MIN_GB=40
[ "${SE_INSTALL_KEYSHOT:-1}" = "0" ] && MIN_GB=35
[ "$FREI" -ge "$MIN_GB" ] || fehler "Not enough disk space: $FREI GB free, at least $MIN_GB GB required (65 GB recommended)."
ok "$FREI GB free"

# ---------------------------------------------------------------- 2. Tools
schritt "Tools (Homebrew)"
command -v brew >/dev/null || fehler "Homebrew is missing. Install: https://brew.sh – then re-run ./setup.sh."
FEHLT=()
for p in winetricks p7zip; do brew list --formula "$p" >/dev/null 2>&1 || FEHLT+=("$p"); done
[ "$SELBST" = 1 ] && { brew list --formula mingw-w64 >/dev/null 2>&1 || FEHLT+=(mingw-w64); }
if [ ${#FEHLT[@]} -gt 0 ]; then brew install "${FEHLT[@]}"; fi
ok "winetricks, 7z$([ "$SELBST" = 1 ] && echo ", mingw-w64")"

# ---------------------------------------------------------------- 3. Solid Edge Installer
schritt "Solid Edge Installer"
MSI="installer/Solid Edge/Siemens Solid Edge 2026.msi"
if [ ! -f "$MSI" ]; then
  zip_suchen() { ls -t "$ROOT"/Solid_Edge_Community*.zip "$ROOT"/Solid_Edge_Student*.zip "$HOME"/Downloads/Solid_Edge_Community*.zip "$HOME"/Downloads/Solid_Edge_Student*.zip 2>/dev/null | head -1 || true; }
  ZIP="$(zip_suchen)"
  if [ -z "$ZIP" ]; then
    cat <<HINWEIS

    Your turn – one-time, free:
      1. The Siemens page will open in your browser shortly. Register there and
         download "Solid Edge Community Edition" (file "Solid_Edge_Community_2026_….zip", approx. 5 GB).
      2. Simply leave the file in your "Downloads" folder.
    This window will wait and continue automatically once the download finishes (cancel: Ctrl+C).
HINWEIS
    open "$SIEMENS_URL" 2>/dev/null || true
    printf '    Waiting for download '
    until ZIP="$(zip_suchen)"; [ -n "$ZIP" ]; do printf '.'; sleep 10; done
    # Done when the size stays constant for 20 s and no partial download (.crdownload/.download/.part) is next to it.
    alt=-1
    while :; do
      gr=$(stat -f %z "$ZIP" 2>/dev/null || echo 0)
      if ! ls "$ZIP".crdownload "$ZIP".download "$ZIP".part >/dev/null 2>&1 && [ "$gr" = "$alt" ] && [ "$gr" -gt 1000000000 ]; then break; fi
      alt=$gr; printf '.'; sleep 20
    done
    echo " ✓"
  fi
  echo "    Extracting $(basename "$ZIP") …"
  mkdir -p installer
  unzip -q -o "$ZIP" -d installer
  [ -f "$MSI" ] || fehler "$(basename "$ZIP") does not contain \"Solid Edge/Siemens Solid Edge 2026.msi\" – wrong version?"
fi
ok "Installer ready"

# ---------------------------------------------------------------- 4. Wine and DXVK
schritt "Wine Staging 11.18 (portable, Gcenx)"
if [ ! -x "runtime/Wine Staging.app/Contents/Resources/wine/bin/wine" ]; then
  laden "$WINE_URL" downloads/wine-staging-11.18-osx64.tar.xz
  T="$(mktemp -d "$ROOT/runtime/.wine.XXXX")"
  tar -xJf downloads/wine-staging-11.18-osx64.tar.xz -C "$T"
  W="$(find "$T" -maxdepth 2 -name '*.app' -type d | head -1)"
  [ -n "$W" ] || fehler "Wine archive does not contain an .app"
  rm -rf "runtime/Wine Staging.app" && mv "$W" "runtime/Wine Staging.app" && rm -rf "$T"
  xattr -dr com.apple.quarantine "runtime/Wine Staging.app" 2>/dev/null || true
fi
ok "Wine ready"

schritt "DXVK-macOS 1.10.3"
if [ ! -f "runtime/dxvk/$DXVK_NAME/x64/d3d11.dll" ]; then
  laden "$DXVK_URL" "downloads/$DXVK_NAME.tar.gz"
  mkdir -p runtime/dxvk
  tar -xzf "downloads/$DXVK_NAME.tar.gz" -C runtime/dxvk
  [ -f "runtime/dxvk/$DXVK_NAME/x64/d3d11.dll" ] || fehler "DXVK archive has an unexpected structure"
fi
ok "DXVK ready"

# ---------------------------------------------------------------- 5. The two custom DLLs
schritt "Custom DLLs (d2d1 with SVG/shared device, opengl32 wrapper)"
mkdir -p d2d1-build/out opengl-wrapper/out
if [ "$SELBST" = 1 ]; then
  [ -f d2d1-build/out/d2d1.dll ] || ./d2d1-build/build.sh
  # The wrapper is built automatically by install-opengl.sh as soon as mingw-w64 is present.
  ok "will be built from source"
else
  laden "$RELEASE/SHA256SUMS" downloads/SHA256SUMS.release
  for f in d2d1.dll opengl32.dll; do
    laden "$RELEASE/$f" "downloads/$f"
    soll="$(awk -v f="$f" '$2==f {print $1}' downloads/SHA256SUMS.release)"
    ist="$(shasum -a 256 "downloads/$f" | awk '{print $1}')"
    [ -n "$soll" ] && [ "$soll" = "$ist" ] || fehler "Checksum mismatch for $f – delete download (downloads/$f) and try again."
  done
  cp downloads/d2d1.dll d2d1-build/out/d2d1.dll
  cp downloads/opengl32.dll opengl-wrapper/out/opengl32.dll
  ok "pre-built binaries downloaded from GitHub Release (source code is in this project)"
fi

# ---------------------------------------------------------------- 6. Installation
schritt "Install Solid Edge"
source ./env.sh
if [ -f "$SE_EXE" ]; then
  ok "already installed ($WINEPREFIX) – skipped. To reinstall: delete the prefix/ folder."
else
  echo "    This will take a while (~30 min). Logs: logs/"
  ./install.sh 2>&1 | tee logs/install.log
  [ -f "$SE_EXE" ] || fehler "Installation failed – see logs/install.log"
  ok "installed"
fi

# ---------------------------------------------------------------- 7. App / DMG
if [ "$APP" = 1 ]; then
  schritt "Create app under /Applications"
  ./build-dmg.sh --app
fi
if [ "$DMG" = 1 ]; then
  schritt "Build DMG"
  ./build-dmg.sh
fi

APP_PFAD=""
for d in ${SE_APP_ZIEL:+"$SE_APP_ZIEL"} /Applications "$HOME/Applications"; do [ -d "$d/Solid Edge 2026.app" ] && { APP_PFAD="$d/Solid Edge 2026.app"; break; }; done

# build-dmg.sh --app places Wine and the Windows environment into …/SolidEdge2026/neu; adopt it right away (otherwise
# this happens on first launch). Open the app via macOS (open) instead of running the launcher directly: this way
# macOS verifies it on first open while it is still small – only afterwards is the content moved into the bundle.
if [ -n "$APP_PFAD" ] && [ -d "$DATA/neu" ]; then
  MODUS="${MODUS:-portabel}"
  schritt "Set up app (mode: $MODUS)"
  if [ "$MODUS" = portabel ]; then
    [ -f "$DATA/prefix/.se-ready" ] && echo "    Note: the previous Windows environment in $DATA remains untouched (no longer needed)."
    ARBEIT="$APP_PFAD/Contents/Resources/inhalt"
  else
    ARBEIT="$DATA"
  fi
  # Tail the app's start.log so progress is visible in the terminal.
  mitlesen() {
    local n=0 z
    [ -f "$1" ] && n=$(wc -l < "$1")
    while :; do
      if [ -f "$1" ] && z=$(wc -l < "$1") && [ "$z" -gt "$n" ]; then
        tail -n +$((n + 1)) "$1" | head -n $((z - n)) | sed 's/^/    /'; n=$z
      fi
      sleep 1
    done
  }
  mitlesen "$ARBEIT/start.log" & MITLESEN=$!
  open -n -W --env SE_NUR_EINRICHTEN=1 --env SE_MODUS="$MODUS" ${SE_DATA_DIR:+--env SE_DATA_DIR="$SE_DATA_DIR"} "$APP_PFAD" \
    || true
  sleep 1.2; kill "$MITLESEN" 2>/dev/null; wait "$MITLESEN" 2>/dev/null || true
  { [ -x "$APP_PFAD/Contents/Resources/wine/bin/wine" ] || [ -x "$APP_PFAD/Contents/Resources/MetalSharp-Wine-x86_64.app/Contents/MacOS/wine" ]; } && [ -f "$ARBEIT/prefix/.se-ready" ] \
    || fehler "App setup failed – see $ARBEIT/start.log"
  if [ "$MODUS" = portabel ]; then ok "everything inside $APP_PFAD"
  else ok "Wine in the app, Windows environment in $DATA, \"Solid Edge deinstallieren\" next to the app"; fi
fi

if [ "$AUFRAEUMEN" = 1 ] && [ -n "$APP_PFAD" ]; then
  schritt "Clean up (the app contains everything it needs)"
  rm -rf installer runtime prefix build downloads/*.tar.* logs/*.log
  ok "Build files deleted; you can also delete the Siemens download in \"Downloads\""
fi

schritt "Done"
if [ "$STARTEN" = 1 ]; then
  if [ -n "$APP_PFAD" ]; then open "$APP_PFAD"; else (./start.sh </dev/null >/dev/null 2>&1 &); fi
  echo "    Solid Edge is starting: first a small progress window, then Solid Edge's splash screen."
fi
cat <<EOF
    Launch Solid Edge:    $([ -n "$APP_PFAD" ] && echo "\"Solid Edge 2026\" in Applications" || echo "./start.sh")
    Files:                in Solid Edge dialogs, "Documents", "Desktop", "Downloads" = your Mac folders,
                          drive Z: = entire Mac disk
    Keyboard:             Cmd acts as Ctrl (Cmd+C/V/Z/S), right Option = Alt
    Troubleshooting:      README.md, ANLEITUNG-DMG.md (Troubleshooting section), logs/
EOF
