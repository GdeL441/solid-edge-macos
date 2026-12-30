#!/usr/bin/env bash
# Sets up Solid Edge 2026 Community Edition on macOS using MetalSharp Wine 17.0.
#
#   ./setup.sh              set up, then launch with ./start.sh
#   ./setup.sh --app        also create "Solid Edge 2026.app" under /Applications (double-click to launch);
#                           prompts for mode: portable (default, self-contained) or installed
#   ./setup.sh --installed  or --portable: like --app, sets mode without prompting
#   ./setup.sh --name NAME  full name for Solid Edge document properties (prompted if blank)
#   ./setup.sh --org ORG    organization/university for Solid Edge metadata (optional, prompted if blank)
#   ./setup.sh --dmg        also build a DMG for your other Macs (do not redistribute publicly!)
#   ./setup.sh --rebuild    rebuild custom DLLs (d2d1.dll, opengl32.dll, KeyShot's dwrite.dll and GPU libraries) and init-se-printer.exe from source
#   ./setup.sh --clean      after --app, delete build files (installer copy, runtimes, prefix; app remains)
#   ./setup.sh --launch     launch the app or Solid Edge at the end
#
# Download the Solid Edge Community Edition installer from Siemens (free registration) and place the ZIP
# in this folder or ~/Downloads. Everything else is downloaded, built, and configured automatically.
# First-time duration: ~30-40 minutes (mostly .NET Framework 4.8). Safe to re-run.
set -euo pipefail
cd "$(dirname "$0")"
ROOT="$PWD"

METALSHARP_VER="17.0"
METALSHARP_ZIP="MetalSharp-Wine-${METALSHARP_VER}-x86_64.zip"
METALSHARP_URL="https://github.com/metalsharp/MetalSharp-Wine/releases/download/v${METALSHARP_VER}/${METALSHARP_ZIP}"
METALSHARP_SHA256="90d4d326346b6c9e8c1d094860b0e2b20d32c6ca48a918bf9761c71550833801"
GECKO_MSI="wine-gecko-2.47.4-x86_64.msi"
GECKO_URL="https://dl.winehq.org/wine/wine-gecko/2.47.4/${GECKO_MSI}"
GECKO_SHA256="e590b7d988a32d6aa4cf1d8aa3aa3d33766fdd4cf4c89c2dcc2095ecb28d066f"
# Intel's Open Image Denoise (Apache 2.0) for KeyShot's GPU mode (docs/keyshot-gpu.md)
OIDN_TGZ="oidn-2.5.0.arm64.macos.tar.gz"
OIDN_URL="https://github.com/RenderKit/oidn/releases/download/v2.5.0/${OIDN_TGZ}"
OIDN_SHA256="586142ec125de0bf5b01d3cc4c76985d4fafb0fc91e9f6562e32f3b669f86be5"
SIEMENS_URL="https://resources.sw.siemens.com/en-US/download-solid-edge-community-edition"

APP=0; DMG=0; REBUILD=0; CLEAN=0; LAUNCH=0; MODE=""
CLI_NAME_SET=0; CLI_NAME=""; CLI_ORG_SET=0; CLI_ORG=""
DATA="${SE_DATA_DIR:-$HOME/Library/Application Support/SolidEdge2026}"
while [ $# -gt 0 ]; do
  case "$1" in
    --app) APP=1 ;;
    --dmg) DMG=1 ;;
    --rebuild) REBUILD=1 ;;
    --clean) CLEAN=1 ;;
    --launch) LAUNCH=1 ;;
    --installed) MODE=installed; APP=1 ;;
    --portable) MODE=portable; APP=1 ;;
    --name=*) CLI_NAME="${1#--name=}"; CLI_NAME_SET=1 ;;
    --name) [ $# -ge 2 ] || { echo "Missing value for --name" >&2; exit 2; }; shift; CLI_NAME="$1"; CLI_NAME_SET=1 ;;
    --org=*) CLI_ORG="${1#--org=}"; CLI_ORG_SET=1 ;;
    --org) [ $# -ge 2 ] || { echo "Missing value for --org" >&2; exit 2; }; shift; CLI_ORG="$1"; CLI_ORG_SET=1 ;;
    -h|--help) sed -n '2,18p' "$0"; exit 0 ;;
    *) echo "Unknown option: $1 (see ./setup.sh --help)" >&2; exit 2 ;;
  esac
  shift
done

step()     { printf '\n\033[1;34m==> %s\033[0m\n' "$*"; }
ok()       { printf '    \033[32m✓\033[0m %s\n' "$*"; }
fail()     { printf '\n\033[1;31mError:\033[0m %s\n' "$*" >&2; exit 1; }
download() { # download <url> <dest>
  [ -s "$2" ] && return 0
  curl -fL --retry 3 --progress-bar -o "$2.part" "$1" && mv "$2.part" "$2"
}

mkdir -p downloads runtime/gecko logs

# ---------------------------------------------------------------- App mode (prompt upfront)
if [ "$APP" = 1 ] && [ -z "$MODE" ]; then
  if [ -f "$DATA/prefix/.se-ready" ]; then
    MODE=installed
  elif [ -t 0 ]; then
    cat <<PROMPT

    How should the app be set up?
      1) Portable (recommended): everything goes inside Solid Edge 2026.app - deleting the app removes
         Solid Edge and all dependencies completely. Drawings in your Mac folders remain untouched.
         After copying to another Mac, the first launch takes longer while macOS scans the bundle.
      2) Installed: MetalSharp Wine goes inside the app, while the Windows prefix and settings live in
         ~/Library/Application Support/SolidEdge2026. Updating the app preserves your settings.
         "Uninstall Solid Edge" is placed next to the app.
PROMPT
    while :; do
      printf '    Choice [1]: '
      read -r a || a=""
      case "$a" in ""|1|p|P|portable) MODE=portable; break ;; 2|i|I|installed) MODE=installed; break ;; esac
    done
  else
    MODE=portable
  fi
fi

# ---------------------------------------------------------------- User profile (name & organization)
CFG_USER_NAME=""
CFG_ORG=""
CFG_INSTALL_KEYSHOT=""
if [ -f config.conf ]; then
  { IFS= read -r CFG_USER_NAME; IFS= read -r CFG_ORG; IFS= read -r CFG_INSTALL_KEYSHOT; } < <(python3 -I - config.conf <<'PY'
import re, sys
text = open(sys.argv[1], encoding="utf-8").read()
def get(key):
    m = re.search(rf'^{key}="((?:\\.|[^"\\])*)"', text, re.M)
    if m:
        return re.sub(r'\\(.)', r'\1', m.group(1))
    m = re.search(rf'^{key}=([^\s#]+)', text, re.M)
    return m.group(1) if m else ""
print(get("SE_USER_NAME").replace("\t", " "))
print(get("SE_ORGANIZATION").replace("\t", " "))
print(get("SE_INSTALL_KEYSHOT"))
PY
) || true
fi
if [ -z "${SE_INSTALL_KEYSHOT+x}" ] && [ -n "$CFG_INSTALL_KEYSHOT" ]; then
  SE_INSTALL_KEYSHOT="$CFG_INSTALL_KEYSHOT"
fi
if [ "$CLI_NAME_SET" = 1 ]; then
  SE_USER_NAME="$CLI_NAME"
elif [ -z "${SE_USER_NAME+x}" ]; then
  SE_USER_NAME="$CFG_USER_NAME"
fi
if [ "$CLI_ORG_SET" = 1 ]; then
  SE_ORGANIZATION="$CLI_ORG"
elif [ -z "${SE_ORGANIZATION+x}" ]; then
  SE_ORGANIZATION="$CFG_ORG"
fi
if [ -t 0 ] && [ "$CLI_NAME_SET" = 0 ] && [ -z "$SE_USER_NAME" ]; then
  DEFAULT_FULL_NAME="$(id -F 2>/dev/null || true)"
  echo ""
  echo "    Solid Edge user profile (used for document Author/Owner and Company metadata):"
  printf '    Full name [%s] (Enter to accept, - to skip): ' "$DEFAULT_FULL_NAME"
  read -r _NAME_IN || _NAME_IN=""
  if [ "$_NAME_IN" = "-" ]; then
    SE_USER_NAME=""
  elif [ -n "$_NAME_IN" ]; then
    SE_USER_NAME="$_NAME_IN"
  else
    SE_USER_NAME="$DEFAULT_FULL_NAME"
  fi
  if [ "$CLI_ORG_SET" = 0 ] && [ -z "$SE_ORGANIZATION" ]; then
    printf '    Organization (e.g. KU Leuven, optional) []: '
    read -r _ORG_IN || _ORG_IN=""
    SE_ORGANIZATION="$_ORG_IN"
  fi
  unset _NAME_IN _ORG_IN DEFAULT_FULL_NAME
elif [ -n "$SE_USER_NAME" ] || [ -n "$SE_ORGANIZATION" ]; then
  ok "User profile: ${SE_USER_NAME:-<blank>}${SE_ORGANIZATION:+ ($SE_ORGANIZATION)}"
fi
export SE_USER_NAME="${SE_USER_NAME:-}"
export SE_ORGANIZATION="${SE_ORGANIZATION:-}"
if [ -f config.conf ]; then
  python3 -I - config.conf "$SE_USER_NAME" "$SE_ORGANIZATION" <<'PY'
import re, sys
path, name, org = sys.argv[1], sys.argv[2], sys.argv[3]
def esc(v):
    return v.replace("\\", "\\\\").replace('"', '\\"')
text = open(path, encoding="utf-8").read()
for key, val in (("SE_USER_NAME", name), ("SE_ORGANIZATION", org)):
    line = f'{key}="{esc(val)}"'
    if re.search(rf'^{key}=.*$', text, re.M):
        text = re.sub(rf'^{key}=.*$', lambda _, l=line: l, text, count=1, flags=re.M)
    else:
        if text and not text.endswith("\n"):
            text += "\n"
        text += line + "\n"
open(path, "w", encoding="utf-8").write(text)
PY
fi

# ---------------------------------------------------------------- 1. Check Mac
step "Check Mac"
[ "$(uname -s)" = Darwin ] || fail "This script is for macOS."
if [ "$(uname -m)" = arm64 ]; then
  if ! arch -x86_64 /usr/bin/true 2>/dev/null; then
    echo "    Rosetta 2 is missing - installing now (accepting the Apple license)."
    softwareupdate --install-rosetta --agree-to-license || sudo softwareupdate --install-rosetta --agree-to-license
  fi
  ok "Apple Silicon with Rosetta 2"
else
  ok "Intel Mac (untested, but should work)"
fi
FREE_GB=$(df -g "$ROOT" | awk 'NR==2 {print $4}')
MIN_GB=45
[ "${SE_INSTALL_KEYSHOT:-1}" = "0" ] && MIN_GB=35
[ "$FREE_GB" -ge "$MIN_GB" ] || fail "Not enough disk space: ${FREE_GB} GB free, at least ${MIN_GB} GB required (65 GB recommended)."
ok "${FREE_GB} GB free"

# ---------------------------------------------------------------- 2. Tools
step "Tools (Homebrew)"
command -v brew >/dev/null || fail "Homebrew is missing. Install: https://brew.sh - then re-run ./setup.sh."
MISSING=()
for p in winetricks mingw-w64; do
  brew list --formula "$p" >/dev/null 2>&1 || MISSING+=("$p")
done
if [ ${#MISSING[@]} -gt 0 ]; then brew install "${MISSING[@]}"; fi
ok "winetricks, mingw-w64"

# ---------------------------------------------------------------- 3. Solid Edge Installer
step "Solid Edge Installer"
MSI="installer/Solid Edge/Siemens Solid Edge 2026.msi"
if [ ! -f "$MSI" ]; then
  find_zip() { ls -t "$ROOT"/Solid_Edge_Community*.zip "$ROOT"/Solid_Edge_Student*.zip "$HOME"/Downloads/Solid_Edge_Community*.zip "$HOME"/Downloads/Solid_Edge_Student*.zip 2>/dev/null | head -1 || true; }
  ZIP="$(find_zip)"
  if [ -z "$ZIP" ]; then
    cat <<NOTICE

    Your turn (one-time, free):
      1. The Siemens page will open in your browser. Register and download
         "Solid Edge Community Edition" (Solid_Edge_Community_2026_...zip, ~5 GB).
      2. Leave the file in your "Downloads" folder.
    This window waits and continues automatically once the download completes (cancel: Ctrl+C).
NOTICE
    open "$SIEMENS_URL" 2>/dev/null || true
    printf '    Waiting for download '
    until ZIP="$(find_zip)"; [ -n "$ZIP" ]; do printf '.'; sleep 10; done
    PREV_SIZE=-1
    while :; do
      CUR_SIZE=$(stat -f %z "$ZIP" 2>/dev/null || echo 0)
      if ! ls "$ZIP".crdownload "$ZIP".download "$ZIP".part >/dev/null 2>&1 && [ "$CUR_SIZE" = "$PREV_SIZE" ] && [ "$CUR_SIZE" -gt 1000000000 ]; then break; fi
      PREV_SIZE=$CUR_SIZE; printf '.'; sleep 20
    done
    echo " ✓"
  fi
  echo "    Extracting $(basename "$ZIP") ..."
  mkdir -p installer
  unzip -q -o "$ZIP" -d installer
  [ -f "$MSI" ] || fail "$(basename "$ZIP") does not contain \"Solid Edge/Siemens Solid Edge 2026.msi\" - wrong version?"
fi
ok "Installer ready"

# ---------------------------------------------------------------- 4. MetalSharp Wine 17.0 & Wine Gecko 2.47.4
step "MetalSharp Wine ${METALSHARP_VER} & Wine Gecko 2.47.4"
NEED_MS_DL=0
[ ! -x "runtime/MetalSharp-Wine-x86_64.app/Contents/MacOS/wine" ] && [ ! -s "downloads/$METALSHARP_ZIP" ] && NEED_MS_DL=1
NEED_GECKO_DL=0
[ ! -s "runtime/gecko/$GECKO_MSI" ] && NEED_GECKO_DL=1

GECKO_DL_PID=""
if [ "$NEED_GECKO_DL" = 1 ]; then
  if [ "$NEED_MS_DL" = 1 ]; then
    echo "    Downloading Wine Gecko 2.47.4 in parallel with MetalSharp Wine ${METALSHARP_VER} ..."
    ( curl -fsSL --retry 3 -o "runtime/gecko/$GECKO_MSI.part" "$GECKO_URL" && mv "runtime/gecko/$GECKO_MSI.part" "runtime/gecko/$GECKO_MSI" ) &
    GECKO_DL_PID=$!
  else
    download "$GECKO_URL" "runtime/gecko/$GECKO_MSI"
  fi
fi

if [ ! -x "runtime/MetalSharp-Wine-x86_64.app/Contents/MacOS/wine" ]; then
  download "$METALSHARP_URL" "downloads/$METALSHARP_ZIP"
  ACTUAL_SHA="$(shasum -a 256 "downloads/$METALSHARP_ZIP" | awk '{print $1}')"
  if [ "$ACTUAL_SHA" != "$METALSHARP_SHA256" ]; then
    [ -n "$GECKO_DL_PID" ] && { kill "$GECKO_DL_PID" 2>/dev/null || true; wait "$GECKO_DL_PID" 2>/dev/null || true; }
    mv -f "downloads/$METALSHARP_ZIP" "downloads/$METALSHARP_ZIP.bad"
    fail "Checksum mismatch for $METALSHARP_ZIP (got $ACTUAL_SHA, expected $METALSHARP_SHA256; moved to downloads/$METALSHARP_ZIP.bad - re-run ./setup.sh)"
  fi
  TMP_DIR="$(mktemp -d "$ROOT/runtime/.ms.XXXX")"
  ditto -x -k "downloads/$METALSHARP_ZIP" "$TMP_DIR"
  MS_SRC="$(find "$TMP_DIR" -maxdepth 2 -name 'MetalSharp-Wine-x86_64.app' -type d | head -1)"
  if [ -z "$MS_SRC" ]; then
    [ -n "$GECKO_DL_PID" ] && { kill "$GECKO_DL_PID" 2>/dev/null || true; wait "$GECKO_DL_PID" 2>/dev/null || true; }
    fail "Archive $METALSHARP_ZIP does not contain MetalSharp-Wine-x86_64.app"
  fi
  rm -rf "runtime/MetalSharp-Wine-x86_64.app"
  mv "$MS_SRC" "runtime/MetalSharp-Wine-x86_64.app"
  rm -rf "$TMP_DIR"
  xattr -dr com.apple.quarantine "runtime/MetalSharp-Wine-x86_64.app" 2>/dev/null || true
fi
ok "MetalSharp Wine ${METALSHARP_VER} ready"

if [ -n "$GECKO_DL_PID" ]; then
  wait "$GECKO_DL_PID" || fail "Failed to download Wine Gecko 2.47.4 ($GECKO_URL)"
fi
GECKO_ACTUAL_SHA="$(shasum -a 256 "runtime/gecko/$GECKO_MSI" | awk '{print $1}')"
if [ "$GECKO_ACTUAL_SHA" != "$GECKO_SHA256" ]; then
  mv -f "runtime/gecko/$GECKO_MSI" "runtime/gecko/$GECKO_MSI.bad"
  fail "Checksum mismatch for $GECKO_MSI (got $GECKO_ACTUAL_SHA, expected $GECKO_SHA256; moved to runtime/gecko/$GECKO_MSI.bad - re-run ./setup.sh)"
fi
ok "Wine Gecko ready"

# KeyShot's GPU mode: optional, so nothing here stops the setup. Without Intel's denoiser KeyShot uses its own.
KS_GPU=0
if [ "$(uname -m)" = arm64 ] && [ "${SE_INSTALL_KEYSHOT:-1}" = 1 ] && [ "$(bash -c 'source ./env.sh; echo "$SE_KEYSHOT_GPU"')" = 1 ]; then KS_GPU=1; fi
OIDN_DIR="keyshot-gpu/out/oidn"
if [ "$KS_GPU" = 1 ] && [ "$(cat "$OIDN_DIR/.sha256" 2>/dev/null || true)" != "$OIDN_SHA256" ]; then
  if ! download "$OIDN_URL" "downloads/$OIDN_TGZ"; then
    echo "    Warning: could not download Intel Open Image Denoise - KeyShot will denoise on the CPU. Run ./setup.sh again to retry." >&2
  elif [ "$(shasum -a 256 "downloads/$OIDN_TGZ" | awk '{print $1}')" != "$OIDN_SHA256" ]; then
    mv -f "downloads/$OIDN_TGZ" "downloads/$OIDN_TGZ.bad"
    echo "    Warning: checksum mismatch for $OIDN_TGZ (moved to downloads/$OIDN_TGZ.bad) - KeyShot will denoise on the CPU." >&2
  else
    rm -rf "$OIDN_DIR" "$OIDN_DIR.new"; mkdir -p "$OIDN_DIR.new"
    if tar -xzf "downloads/$OIDN_TGZ" -C "$OIDN_DIR.new" --strip-components 1; then
      echo "$OIDN_SHA256" >"$OIDN_DIR.new/.sha256"; mv "$OIDN_DIR.new" "$OIDN_DIR"
      ok "Intel Open Image Denoise 2.5.0 ready"
    else
      rm -rf "$OIDN_DIR.new"; echo "    Warning: could not unpack $OIDN_TGZ - KeyShot will denoise on the CPU." >&2
    fi
  fi
fi

# ---------------------------------------------------------------- 5. Custom DLLs & helper tools (built from source)
step "Build custom DLLs (d2d1.dll, opengl32.dll, dwrite.dll) and init-se-printer.exe"
needs_build() { # needs_build <target> <source...>
  local target="$1"; shift
  [ "$REBUILD" = 1 ] || [ ! -f "$target" ] && return 0
  local src
  for src in "$@"; do
    [ -e "$src" ] && [ "$src" -nt "$target" ] && return 0
  done
  return 1
}
BUILD_LOG_DIR="$(mktemp -d "${TMPDIR:-/tmp}/se-build.XXXXXX")"
PID_D2D1=""; PID_GL=""; PID_KSF=""; PID_KSG=""; PID_PRN=""
if needs_build d2d1-build/out/d2d1.dll d2d1-build/build.sh d2d1-build/patches/*.patch; then
  D2D1_ARGS=()
  [ "$REBUILD" = 1 ] && D2D1_ARGS+=(--clean)
  ./d2d1-build/build.sh ${D2D1_ARGS[@]+"${D2D1_ARGS[@]}"} >"$BUILD_LOG_DIR/d2d1.log" 2>&1 &
  PID_D2D1=$!
fi
if [ ! -f opengl-wrapper/out/wmgl_opengl32.dll ] || \
   needs_build opengl-wrapper/out/opengl32.dll opengl-wrapper/build.sh opengl-wrapper/gen-def.py opengl-wrapper/*.c opengl-wrapper/*.h; then
  ./opengl-wrapper/build.sh >"$BUILD_LOG_DIR/opengl.log" 2>&1 &
  PID_GL=$!
fi
if needs_build keyshot-fonts/out/dwrite.dll keyshot-fonts/build.sh keyshot-fonts/dwrite.c; then
  ./keyshot-fonts/build.sh >"$BUILD_LOG_DIR/dwrite.log" 2>&1 &
  PID_KSF=$!
fi
if [ "$KS_GPU" = 1 ] && { needs_build keyshot-gpu/out/cudart64_12.dll keyshot-gpu/build.sh keyshot-gpu/src/*.* || \
   { [ -f "$OIDN_DIR/.sha256" ] && [ ! -f keyshot-gpu/out/ksgpu-denoise ]; }; }; then
  ./keyshot-gpu/build.sh >"$BUILD_LOG_DIR/ksgpu.log" 2>&1 &
  PID_KSG=$!
fi
if needs_build tools/init-se-printer.exe tools/init-se-printer.c; then
  PRN_CC=(x86_64-w64-mingw32-gcc)
  if [ "${SE_NO_CCACHE:-0}" != "1" ] && command -v ccache >/dev/null 2>&1; then
    PRN_CC=(ccache x86_64-w64-mingw32-gcc)
  fi
  "${PRN_CC[@]}" -O2 -s -Wall -municode -o tools/init-se-printer.exe tools/init-se-printer.c -lwinspool -lgdi32 \
    >"$BUILD_LOG_DIR/printer.log" 2>&1 &
  PID_PRN=$!
fi
BUILD_RC=0
if [ -n "$PID_D2D1" ]; then
  wait "$PID_D2D1" || BUILD_RC=1
  echo "    --- d2d1.dll build ---"
  cat "$BUILD_LOG_DIR/d2d1.log"
fi
if [ -n "$PID_GL" ]; then
  wait "$PID_GL" || BUILD_RC=1
  echo "    --- opengl32.dll build ---"
  cat "$BUILD_LOG_DIR/opengl.log"
fi
if [ -n "$PID_KSF" ]; then
  wait "$PID_KSF" || BUILD_RC=1
  echo "    --- dwrite.dll (KeyShot) build ---"
  cat "$BUILD_LOG_DIR/dwrite.log"
fi
if [ -n "$PID_KSG" ]; then
  wait "$PID_KSG" || echo "    Warning: the build for KeyShot's GPU mode failed - KeyShot will render on the CPU." >&2
  echo "    --- KeyShot GPU mode build ---"
  cat "$BUILD_LOG_DIR/ksgpu.log"
fi
if [ -n "$PID_PRN" ]; then
  wait "$PID_PRN" || BUILD_RC=1
  echo "    --- init-se-printer.exe build ---"
  cat "$BUILD_LOG_DIR/printer.log"
fi
rm -rf "$BUILD_LOG_DIR"
[ "$BUILD_RC" = 0 ] || fail "One or more custom binary builds failed (see output above)."
./app/build-dock-name.sh || echo "    Warning: app/build-dock-name.sh failed - the Dock may show \"wine\"." >&2
ok "Custom binaries ready"

# ---------------------------------------------------------------- 6. Install Solid Edge
step "Install Solid Edge"
source ./env.sh
if [ -f "$SE_EXE" ]; then
  if [ "${SE_INSTALL_KEYSHOT:-1}" = "1" ] && \
     [ ! -f "$WINEPREFIX/drive_c/Program Files/KeyShot Studio/bin/keyshot.exe" ] && \
     [ -x ./install-keyshot.sh ] && \
     [ -f "$SE_INSTALLER/ISSetupPrerequisites/Keyshot/keyshot_w64.exe" ]; then
    step "Retry KeyShot Studio 2025.1 installation"
    ./install-keyshot.sh || echo "    Warning: KeyShot Studio installation failed (see logs/keyshot-install.log) - continuing without KeyShot." >&2
  fi
  ok "Already installed ($WINEPREFIX) - refreshing config"
  ./apply-config.sh
else
  echo "    This will take a while (~30 min). Logs: logs/"
  ./install.sh 2>&1 | tee logs/install.log
  [ -f "$SE_EXE" ] || fail "Installation failed - see logs/install.log"
  ok "Installed"
fi

# ---------------------------------------------------------------- 7. App / DMG
if [ "$APP" = 1 ]; then
  step "Create app under /Applications"
  ./build-dmg.sh --app
fi
if [ "$DMG" = 1 ]; then
  step "Build DMG"
  ./build-dmg.sh
fi

APP_PATH=""
for d in ${SE_APP_DIR:+"$SE_APP_DIR"} /Applications "$HOME/Applications"; do
  [ -d "$d/Solid Edge 2026.app" ] && { APP_PATH="$d/Solid Edge 2026.app"; break; }
done

if [ -n "$APP_PATH" ] && [ -d "$DATA/new" ]; then
  MODE="${MODE:-portable}"
  step "Set up app (mode: $MODE)"
  if [ "$MODE" = portable ]; then
    [ -f "$DATA/prefix/.se-ready" ] && echo "    Note: the previous Windows environment in $DATA remains untouched."
    WORK_DIR="$APP_PATH/Contents/Resources/content"
  else
    WORK_DIR="$DATA"
  fi
  tail_log() {
    local n=0 cur
    [ -f "$1" ] && n=$(wc -l < "$1")
    while :; do
      if [ -f "$1" ] && cur=$(wc -l < "$1") && [ "$cur" -gt "$n" ]; then
        tail -n +$((n + 1)) "$1" | head -n $((cur - n)) | sed 's/^/    /'
        n=$cur
      fi
      sleep 1
    done
  }
  tail_log "$WORK_DIR/start.log" & TAIL_PID=$!
  open -n -W --env SE_SETUP_ONLY=1 --env SE_MODE="$MODE" ${SE_DATA_DIR:+--env SE_DATA_DIR="$SE_DATA_DIR"} \
    ${SE_USER_NAME:+--env SE_USER_NAME="$SE_USER_NAME"} ${SE_ORGANIZATION:+--env SE_ORGANIZATION="$SE_ORGANIZATION"} "$APP_PATH" || true
  sleep 1.2; kill "$TAIL_PID" 2>/dev/null; wait "$TAIL_PID" 2>/dev/null || true
  [ -x "$APP_PATH/Contents/Resources/MetalSharp-Wine-x86_64.app/Contents/MacOS/wine" ] && [ -f "$WORK_DIR/prefix/.se-ready" ] \
    || fail "App setup failed - see $WORK_DIR/start.log"
  if [ "$MODE" = portable ]; then
    ok "Everything inside $APP_PATH"
  else
    ok "MetalSharp Wine in the app, Windows prefix in $DATA, \"Uninstall Solid Edge\" next to the app"
  fi
fi

if [ "$CLEAN" = 1 ] && [ -n "$APP_PATH" ]; then
  step "Clean up (the app contains everything it needs)"
  rm -rf installer runtime prefix build d2d1-build/work downloads/*.zip downloads/*.tar.* logs/*.log
  ok "Build files deleted; you can also delete the Siemens download in \"Downloads\""
fi

step "Done"
if [ "$LAUNCH" = 1 ]; then
  if [ -n "$APP_PATH" ]; then open "$APP_PATH"; else (./start.sh </dev/null >/dev/null 2>&1 &); fi
  echo "    Solid Edge is starting..."
fi
cat <<EOF
    Launch Solid Edge:  $([ -n "$APP_PATH" ] && echo "\"Solid Edge 2026\" in Applications" || echo "./start.sh")
    Files:              "Documents", "Desktop", "Downloads" = your Mac folders; drive Z: = entire Mac disk
    Keyboard:           Cmd acts as Ctrl (Cmd+C/V/Z/S), right Option = Alt
    Documentation:      README.md, docs/dmg-guide.md, logs/
EOF
