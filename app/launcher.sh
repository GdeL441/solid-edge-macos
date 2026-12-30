#!/usr/bin/env bash
# Launcher for "Solid Edge 2026.app" (MetalSharp Wine 17.0, invoked by Contents/MacOS/SolidEdge2026).
# The app bundle ships small so macOS verifies it quickly on first open. MetalSharp Wine 17.0 and the
# Windows prefix ("content", see build-dmg.sh) are adopted on first launch or update from:
#   ~/Library/Application Support/SolidEdge2026/new   (setup.sh / build-dmg.sh --app)
#   /Volumes/*/.solidedge-content                     (mounted DMG)
# Two modes (chosen on first launch, stored in Contents/Resources/mode.txt):
#   installed  MetalSharp Wine inside the app, Windows prefix/config/logs in ~/Library/Application Support/SolidEdge2026;
#              "Uninstall Solid Edge.app" is placed next to the app. Updates preserve settings.
#   portable   Everything inside the app (Contents/Resources/content). Updates reset the prefix.
# Env overrides: SE_MODE=installed|portable, SE_SETUP_ONLY=1, SE_DATA_DIR=<dir>.
set -euo pipefail

# Avoid spawning helper processes before the wait window is up (launcher runs under Rosetta).
cd "${0%/*}/.."; APP_CONTENTS="$PWD"
APP="${APP_CONTENTS%/*}"
RES="$APP_CONTENTS/Resources"
read_line() { local line=""; { IFS= read -r line || true; } < "$1" 2>/dev/null || true; printf '%s' "$line"; }

DATA="${SE_DATA_DIR:-$HOME/Library/Application Support/SolidEdge2026}"
MS_APP="$RES/MetalSharp-Wine-x86_64.app"
WINE_BIN="$MS_APP/Contents/MacOS"
BUILD_ID=""
if [ -f "$RES/build-id.txt" ]; then
  read -r BUILD_ID < "$RES/build-id.txt" || true
elif [ -f "$RES/stand.txt" ]; then
  read -r BUILD_ID < "$RES/stand.txt" || true
fi
read -r TEMPLATE_USER < "$RES/prefix-user.txt" || true
ME="${USER:-$(id -un)}"
UNINSTALL_APP="Uninstall Solid Edge.app"
LEGACY_UNINSTALL_APP="Solid Edge deinstallieren.app"

ALERTED=0
show_alert() {
  ALERTED=1
  osascript -e 'on run argv' -e 'display alert "Solid Edge 2026" message (item 1 of argv)' -e 'end run' "$1" \
    </dev/null >/dev/null 2>&1 || true
}
rotate_log() {
  local f="$1" sz
  [ -f "$f" ] || return 0
  sz="$(stat -f %z "$f" 2>/dev/null || echo 0)"
  [ "$sz" -gt 5242880 ] && mv -f "$f" "$f.1" || true
}
on_exit() {
  local rc=$?
  if [ "$rc" -ne 0 ] && [ "${ALERTED:-0}" = 0 ]; then
    [ -n "${WAIT_PID:-}" ] && kill "$WAIT_PID" 2>/dev/null || true
    echo "ERROR: launcher exited unexpectedly (exit $rc)" >&2
    if [ -z "${SE_SETUP_ONLY:-}" ]; then
      show_alert "Solid Edge failed to start (exit $rc).${LOG:+

See log: $LOG}"
    fi
  fi
}
trap on_exit EXIT
wrong_location() {
  show_alert "Solid Edge cannot be launched from here ($1).

Please drag \"Solid Edge 2026\" into the Applications folder in Finder first and open it from there. If you got the app from a DMG, keep the DMG open - the first launch copies the contents from it."
  exit 1
}

if [ "$HOSTTYPE" != x86_64 ] && ! arch -x86_64 /usr/bin/true 2>/dev/null; then
  show_alert "Rosetta 2 is missing. Please run in Terminal: softwareupdate --install-rosetta"
  exit 1
fi

case "$APP" in */AppTranslocation/*) wrong_location "the app is running from a read-only macOS translocation folder" ;; esac
{ [ -d "${APP%/*}/.solidedge-content" ] || [ -d "${APP%/*}/.solidedge-inhalt" ]; } && wrong_location "the app is still inside the DMG"

# Mode: saved mode.txt (or legacy modus.txt) > SE_MODE > existing install in DATA > prompt.
MODE=""
if [ -f "$RES/mode.txt" ]; then
  read -r MODE < "$RES/mode.txt" || true
elif [ -f "$RES/modus.txt" ]; then
  read -r _OLD_MODE < "$RES/modus.txt" || true
  case "$_OLD_MODE" in
    installiert) MODE=installed ;;
    portabel) MODE=portable ;;
  esac
  unset _OLD_MODE
fi
if [ "$MODE" != installed ] && [ "$MODE" != portable ]; then
  MODE=""
  case "${SE_MODE:-}" in installed|portable) MODE="$SE_MODE" ;; esac
  [ -z "$MODE" ] && [ -f "$DATA/prefix/.se-ready" ] && MODE=installed
  [ -z "$MODE" ] && [ -n "${SE_SETUP_ONLY:-}" ] && MODE=portable
fi
set_work_dir() {
  if [ "$MODE" = portable ]; then WORK_DIR="$RES/content"; else WORK_DIR="$DATA"; fi
  PREFIX="$WORK_DIR/prefix"
}
WORK_DIR=""; PREFIX=""
[ -n "$MODE" ] && set_work_dir

NEED_SETUP=0; CUR_BUILD_ID=""
if [ -n "$WORK_DIR" ]; then
  if [ -f "$WORK_DIR/build-id.txt" ]; then
    read -r CUR_BUILD_ID < "$WORK_DIR/build-id.txt" || true
  elif [ -f "$WORK_DIR/stand.txt" ]; then
    read -r CUR_BUILD_ID < "$WORK_DIR/stand.txt" || true
  fi
fi
if [ -z "$MODE" ] || [ ! -x "$WINE_BIN/wine" ] || [ ! -f "$PREFIX/.se-ready" ] || [ "$CUR_BUILD_ID" != "$BUILD_ID" ]; then
  NEED_SETUP=1
fi
SRC_DIR=""
if [ "$NEED_SETUP" = 1 ]; then
  for q in "$DATA/new" "$DATA/neu" /Volumes/*/.solidedge-content /Volumes/*/.solidedge-inhalt; do
    if [ -f "$q/build-id.txt" ] && [ "$(read_line "$q/build-id.txt")" = "$BUILD_ID" ]; then SRC_DIR="$q"; break; fi
    if [ -f "$q/stand.txt" ] && [ "$(read_line "$q/stand.txt")" = "$BUILD_ID" ]; then SRC_DIR="$q"; break; fi
  done
  if [ -z "$SRC_DIR" ] && ! { [ -n "$MODE" ] && [ -f "$PREFIX/.se-ready" ] && [ -x "$WINE_BIN/wine" ]; }; then
    show_alert "The app contents (MetalSharp Wine 17.0 and Windows environment) are missing for the first launch. If you got the app from a DMG: double-click the DMG file so it is mounted, then launch Solid Edge again. If you built it with setup.sh: run setup.sh again."
    exit 1
  fi
fi
if { [ "$NEED_SETUP" = 1 ] || [ "$MODE" = portable ]; } && [ ! -w "$RES" ]; then
  case "$APP" in
    /Volumes/*) wrong_location "the app is on a read-only volume" ;;
    *) wrong_location "the app bundle is not writable" ;;
  esac
fi

OPEN_EXISTING=0
if [ "${1:-}" = "--open-existing" ]; then
  OPEN_EXISTING=1
  shift
fi
CHOICE_FILE=""
if [ -n "$MODE" ]; then
  [ -d "$WORK_DIR" ] || mkdir -p "$WORK_DIR"
  LOG="$WORK_DIR/start.log"
  STATUS="$WORK_DIR/status.txt"
  [ "$OPEN_EXISTING" = 0 ] && rotate_log "$LOG"
else
  TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/solidedge-start.XXXXXX")"
  LOG="$TMP_DIR/start.log"
  STATUS="$TMP_DIR/status.txt"
  CHOICE_FILE="$TMP_DIR/choice.txt"
fi
exec >>"$LOG" 2>&1

if [ "$OPEN_EXISTING" = 0 ]; then
  : > "$STATUS"
fi
step()      { [ "$OPEN_EXISTING" = 0 ] && printf '⏳  %s\n' "$*" >> "$STATUS"; echo "--- $*"; }
done_step() { [ "$OPEN_EXISTING" = 0 ] && LC_ALL=C sed -i '' '$ s/^⏳/✓ /' "$STATUS" 2>/dev/null || true; }
[ "$OPEN_EXISTING" = 0 ] && echo "✓   macOS verified and launched the app" >> "$STATUS"

WAIT_PID=""
if [ "$OPEN_EXISTING" = 0 ] && [ -z "${SE_SETUP_ONLY:-}" ] && [ -f "$RES/wait-window.js" ]; then
  if [ "$NEED_SETUP" = 0 ]; then T1="Starting Solid Edge …"
  elif [ -n "$MODE" ] && [ -f "$PREFIX/.se-ready" ]; then T1="Updating Solid Edge …"
  else T1="Setting up Solid Edge for the first time …"; fi
  NATIVE=(); [ -d /Library/Apple/usr/libexec/oah ] && NATIVE=(arch -arm64)
  ${NATIVE[@]+"${NATIVE[@]}"} osascript -l JavaScript "$RES/wait-window.js" "$$" "$T1" "$STATUS" "$LOG" $CHOICE_FILE </dev/null >/dev/null 2>&1 &
  WAIT_PID=$!
fi
echo "=== $(date) Start (user $ME, app $APP, mode ${MODE:-pending}, work dir ${WORK_DIR:-pending})"

PROMPT_USER_NAME=""
PROMPT_USER_ORG=""
if [ -z "$MODE" ]; then
  if [ -z "$WAIT_PID" ]; then MODE=portable
  else
    echo "Prompting for mode (installed/portable) and user profile ..."
    while [ ! -s "$CHOICE_FILE" ]; do
      kill -0 "$WAIT_PID" 2>/dev/null || { ALERTED=1; echo "Wait window closed, no choice made - aborting."; exit 1; }
      sleep 0.2
    done
    {
      IFS= read -r MODE || true
      IFS= read -r PROMPT_USER_NAME || true
      IFS= read -r PROMPT_USER_ORG || true
    } < "$CHOICE_FILE"
    case "$MODE" in installed|portable) ;; *) echo "Cancelled."; exit 0 ;; esac
  fi
  echo "Selected: $MODE"
  set_work_dir
  mkdir -p "$WORK_DIR"
  rotate_log "$WORK_DIR/start.log"
  cat "$LOG" >> "$WORK_DIR/start.log"; cat "$STATUS" > "$WORK_DIR/status.txt"
  rm -f "$LOG" "$STATUS"
  ln -s "$WORK_DIR/start.log" "$LOG"; ln -s "$WORK_DIR/status.txt" "$STATUS"
  LOG="$WORK_DIR/start.log"; STATUS="$WORK_DIR/status.txt"
  exec >>"$LOG" 2>&1
  echo "Working folder: $WORK_DIR"
fi

copy_dir() {
  rm -rf "$2"
  local dst_parent; dst_parent="$(dirname "$2")"
  if [ "$(stat -f %d "$1")" = "$(stat -f %d "$dst_parent")" ] && cp -cR "$1" "$2" 2>/dev/null; then return 0; fi
  rm -rf "$2"
  local total="" du_pid="" size_tmp="" start_used="" prev_pct=0 rc=0
  if [ -f "$1.size-kb" ]; then
    read -r total < "$1.size-kb" || true
    case "$total" in ''|*[!0-9]*) total="" ;; esac
  fi
  if [ -z "$total" ]; then
    size_tmp="$(mktemp "${TMPDIR:-/tmp}/se-du.XXXXXX" 2>/dev/null || true)"
    if [ -n "$size_tmp" ]; then
      ( du -sk "$1" 2>/dev/null | cut -f1 > "$size_tmp" ) &
      du_pid=$!
    fi
  fi
  start_used="$(df -Pk "$dst_parent" 2>/dev/null | awk 'NR==2 {print $3}')"
  case "$start_used" in ''|*[!0-9]*) start_used="" ;; esac
  ditto "$1" "$2" & local pid=$!
  while kill -0 "$pid" 2>/dev/null; do
    sleep 3
    if [ -z "$total" ] && [ -n "$size_tmp" ] && [ -s "$size_tmp" ]; then
      read -r total < "$size_tmp" || true
      case "$total" in ''|*[!0-9]*) total="" ;; esac
    fi
    if [ -n "$total" ] && [ "$total" -gt 0 ] && [ -n "$start_used" ]; then
      local used_now; used_now="$(df -Pk "$dst_parent" 2>/dev/null | awk 'NR==2 {print $3}')"
      case "$used_now" in ''|*[!0-9]*) used_now="" ;; esac
      if [ -n "$used_now" ]; then
        local out line pct
        line="$(awk -v u="$used_now" -v s="$start_used" -v g="$total" -v p="$prev_pct" '
          BEGIN {
            k = u - s
            if (k < 0) k = 0
            if (k > g) k = g
            pct = int(100 * k / g)
            if (pct < p) pct = p
            printf "%d|copied: %.1f of %.1f GB (%d %%)\n", pct, k/1048576, g/1048576, pct
          }')"
        pct="${line%%|*}"
        out="${line#*|}"
        prev_pct="$pct"
        printf '%s\n' "$out"
      fi
    fi
  done
  wait "$pid" || rc=$?
  if [ -n "$du_pid" ]; then
    kill "$du_pid" 2>/dev/null || true
    wait "$du_pid" 2>/dev/null || true
  fi
  [ -n "$size_tmp" ] && rm -f "$size_tmp"
  return "$rc"
}
adopt_dir() {
  rm -rf "$2.tmp"
  if [ "$MOVE_SRC" = 1 ] && [ "$(stat -f %d "$1")" = "$(stat -f %d "$(dirname "$2")")" ]; then mv "$1" "$2.tmp"
  else copy_dir "$1" "$2.tmp"; fi
  xattr -dr com.apple.quarantine "$2.tmp" 2>/dev/null || true
}

find_profile() {
  local d n=""
  for d in "$1/drive_c/users/$TEMPLATE_USER" "$1/drive_c/users/$ME" "$1"/drive_c/users/*; do
    local bn="$(basename "$d")"
    [ -d "$d" ] && [ ! -L "$d" ] && [ "$bn" != Public ] && [ "$bn" != Default ] && [ "$bn" != "All Users" ] && { n="$bn"; break; }
  done
  echo "${n:-$TEMPLATE_USER}"
}

link_user_folders() {
  local udir pair win mac
  udir="$1/drive_c/users/$(find_profile "$1")"
  for pair in "Desktop:Desktop" "Documents:Documents" "Downloads:Downloads" "Music:Music" "Pictures:Pictures" "Videos:Movies"; do
    win="${pair%%:*}"; mac="${pair##*:}"
    if [ -L "$udir/$win" ] && [ "$(readlink "$udir/$win")" = "$HOME/$mac" ]; then continue; fi
    if [ -L "$udir/$win" ] || [ ! -e "$udir/$win" ]; then
      rm -f "$udir/$win"
      [ -d "$HOME/$mac" ] && ln -s "$HOME/$mac" "$udir/$win" || mkdir -p "$udir/$win"
      echo "C:\\users\\${udir##*/}\\$win -> ~/$mac"
    fi
  done
}

sanitize_win_user() {
  local s
  s="$(printf '%s' "$1" | LC_ALL=C tr -d '/\\:*?"<>|\000-\037' | LC_ALL=C sed -E 's/^[[:space:]]+//; s/[[:space:].]+$//')"
  case "$(printf '%s' "$s" | LC_ALL=C tr '[:upper:]' '[:lower:]')" in
    ""|"."|".."|"public"|"default"|"all users"|"con"|"prn"|"aux"|"nul"|com[1-9]|lpt[1-9])
      printf '' ;;
    *)
      printf '%s' "$s" ;;
  esac
}

apply_win_user_profile() {
  local prefix="$1" base_profile="$2" raw_name="$3"
  local users_dir="$prefix/drive_c/users"
  local win_user entry target bn
  win_user="$(sanitize_win_user "$raw_name")"
  if [ -d "$users_dir" ]; then
    for entry in "$users_dir"/*; do
      [ -L "$entry" ] || continue
      target="$(readlink "$entry" 2>/dev/null || true)"
      bn="$(basename "$entry")"
      if [ "$target" = "$base_profile" ] && [ "$bn" != "$win_user" ]; then
        rm -f "$entry"
      fi
    done
  fi
  if [ -n "$win_user" ] && [ "$win_user" != "$base_profile" ] && [ -d "$users_dir/$base_profile" ]; then
    if [ ! -e "$users_dir/$win_user" ] || [ -L "$users_dir/$win_user" ]; then
      ln -sfn "$base_profile" "$users_dir/$win_user"
    fi
  fi
  if [ -n "$win_user" ] && [ -d "$users_dir/$win_user" ]; then
    export WINEUSERNAME="$win_user" USER="$win_user"
  else
    export WINEUSERNAME="$base_profile" USER="$base_profile"
  fi
}

install_uninstaller() {
  local src="$RES/$UNINSTALL_APP" dst; dst="$(dirname "$APP")/$UNINSTALL_APP"
  [ -d "$src" ] || return 0
  if [ ! -w "$(dirname "$APP")" ]; then echo "Note: $(dirname "$APP") is not writable - skipping uninstaller app."; return 0; fi
  rm -rf "$(dirname "$APP")/$LEGACY_UNINSTALL_APP" "$dst.tmp"
  ditto "$src" "$dst.tmp"
  printf '%s\n%s\n' "$APP" "$DATA" > "$dst.tmp/Contents/Resources/paths.txt"
  xattr -dr com.apple.quarantine "$dst.tmp" 2>/dev/null || true
  rm -rf "$dst"; mv "$dst.tmp" "$dst"
  echo "Uninstaller app: $dst"
}

if [ "$NEED_SETUP" = 1 ] && [ -z "$SRC_DIR" ]; then
  echo "Contents for build $BUILD_ID not found - starting with existing installation."
  echo "$MODE" > "$RES/mode.txt"
  [ "$MODE" = installed ] && install_uninstaller
elif [ "$NEED_SETUP" = 1 ]; then
  echo "Contents: $SRC_DIR (build $BUILD_ID)"
  case "$SRC_DIR" in
    "$DATA/new"|"$DATA/neu") MOVE_SRC=1 ;;
    *) MOVE_SRC=0 ;;
  esac

  step "Copying MetalSharp Wine 17.0 into the app"
  if [ -d "$SRC_DIR/MetalSharp-Wine-x86_64.app" ]; then
    adopt_dir "$SRC_DIR/MetalSharp-Wine-x86_64.app" "$MS_APP"
    rm -rf "$MS_APP" "$RES/wine"
    mv "$MS_APP.tmp" "$MS_APP"
  fi
  done_step

  if [ ! -f "$PREFIX/.se-ready" ]; then
    if [ "$MOVE_SRC" = 1 ]; then
      step "Moving Windows environment with Solid Edge (first launch only)"
    else
      step "Copying Windows environment with Solid Edge from the DMG (~17 GB, first launch only) - keep the DMG mounted"
    fi
    adopt_dir "$SRC_DIR/prefix" "$PREFIX"
    chmod -R u+w "$PREFIX.tmp"
    done_step

    step "Linking Documents, Desktop, and Downloads folders with macOS"
    link_user_folders "$PREFIX.tmp"

    rm -rf "$PREFIX.tmp/dosdevices"
    mkdir -p "$PREFIX.tmp/dosdevices"
    ln -s ../drive_c "$PREFIX.tmp/dosdevices/c:"
    ln -s / "$PREFIX.tmp/dosdevices/z:"

    rm -rf "$PREFIX"
    mv "$PREFIX.tmp" "$PREFIX"
    touch "$PREFIX/.se-ready"
    echo "Prefix set up: $PREFIX"
    done_step
  else
    step "Updating graphics libraries (MetalSharp Wine 17.0 / Mullion / WineMetalGL 4.9.1)"
    PROG="drive_c/$(dirname "$(cat "$RES/edge-path.txt")")"
    rm -f "$PREFIX/$PROG/mesaogl32.dll" "$PREFIX/$PROG/libgallium_wgl.dll" "$PREFIX/$PROG/libglapi.dll"
    for f in "$PROG/opengl32.dll" "$PROG/wmgl_opengl32.dll" \
             drive_c/windows/system32/d2d1.dll drive_c/windows/system32/d3d11.dll drive_c/windows/system32/dxgi.dll \
             drive_c/windows/system32/d3d10core.dll drive_c/windows/system32/winemetal.dll \
             drive_c/windows/system32/winemetalgl.dll \
             drive_c/windows/syswow64/d3d11.dll drive_c/windows/syswow64/dxgi.dll \
             drive_c/windows/syswow64/d3d10core.dll drive_c/windows/syswow64/winemetal.dll; do
      if [ -f "$SRC_DIR/prefix/$f" ] && ! cmp -s "$SRC_DIR/prefix/$f" "$PREFIX/$f"; then
        mkdir -p "$(dirname "$PREFIX/$f")"
        cp "$SRC_DIR/prefix/$f" "$PREFIX/$f"; echo "updated: $f"
      fi
    done
    if [ -f "$PREFIX/drive_c/Program Files/KeyShot Studio/bin/keyshot.exe" ]; then
      rm -f "$PREFIX/drive_c/Program Files/KeyShot Studio/bin/mesaogl32.dll" \
            "$PREFIX/drive_c/Program Files/KeyShot Studio/bin/libgallium_wgl.dll" \
            "$PREFIX/drive_c/Program Files/KeyShot Studio/bin/libglapi.dll"
      for ksf in "drive_c/Program Files/KeyShot Studio/bin/opengl32.dll" \
                 "drive_c/Program Files/KeyShot Studio/bin/dwrite.dll" \
                 "drive_c/Program Files/KeyShot Studio/bin/qt.conf"; do
        if [ -f "$SRC_DIR/prefix/$ksf" ] && ! cmp -s "$SRC_DIR/prefix/$ksf" "$PREFIX/$ksf"; then
          cp "$SRC_DIR/prefix/$ksf" "$PREFIX/$ksf"
          echo "updated: $ksf"
        fi
      done
    elif [ -f "$SRC_DIR/prefix/drive_c/Program Files/KeyShot Studio/bin/keyshot.exe" ]; then
      mkdir -p "$PREFIX/drive_c/Program Files" "$PREFIX/drive_c/users/Public/Documents"
      copy_dir "$SRC_DIR/prefix/drive_c/Program Files/KeyShot Studio" "$PREFIX/drive_c/Program Files/KeyShot Studio"
      if [ -d "$SRC_DIR/prefix/drive_c/users/Public/Documents/KeyShot Studio" ] && \
         [ ! -d "$PREFIX/drive_c/users/Public/Documents/KeyShot Studio" ]; then
        copy_dir "$SRC_DIR/prefix/drive_c/users/Public/Documents/KeyShot Studio" "$PREFIX/drive_c/users/Public/Documents/KeyShot Studio"
      fi
      echo "installed: KeyShot Studio 2025.1"
    fi
    if [ ! -f "$PREFIX/drive_c/windows/system32/gecko/2.47.4/wine_gecko/xul.dll" ] && \
       [ -d "$SRC_DIR/prefix/drive_c/windows/system32/gecko" ]; then
      mkdir -p "$PREFIX/drive_c/windows/system32"
      cp -R "$SRC_DIR/prefix/drive_c/windows/system32/gecko" "$PREFIX/drive_c/windows/system32/"
      echo "updated: drive_c/windows/system32/gecko"
    fi
    for f in "$SRC_DIR/prefix/drive_c/windows/Fonts"/selawk*.ttf; do
      [ -f "$f" ] || continue
      bf="drive_c/windows/Fonts/$(basename "$f")"
      if [ ! -f "$PREFIX/$bf" ] || ! cmp -s "$f" "$PREFIX/$bf"; then
        mkdir -p "$PREFIX/drive_c/windows/Fonts"
        cp "$f" "$PREFIX/$bf"; echo "updated: $bf"
      fi
    done
    rm -f "$PREFIX/.se-config-state"
    done_step
  fi

  echo "$BUILD_ID" > "$WORK_DIR/build-id.txt"
  echo "$MODE" > "$RES/mode.txt"
  [ "$MOVE_SRC" = 1 ] && rm -rf "$SRC_DIR"
  if [ "$MODE" = installed ]; then
    [ -d "$DATA/wine" ] && { rm -rf "$DATA/wine"; echo "removed old $DATA/wine"; }
    install_uninstaller
  else
    rmdir "$DATA" 2>/dev/null || true
  fi
fi
[ "$NEED_SETUP" = 0 ] && link_user_folders "$PREFIX"

export PATH="$WINE_BIN:$PATH"
export WINEPREFIX="$PREFIX"

# Load user config.conf while preserving explicit caller overrides.
_OVR_PERF_PROFILE="${SE_PERF_PROFILE-}"
_OVR_RETINA_UI="${SE_RETINA_UI-}"
_OVR_DPI="${SE_DPI-}"
_OVR_RETINA_VP="${SE_RETINA_VIEWPORT-}"
_OVR_FAST_FINISH="${SE_FAST_FINISH-}"
_OVR_STANDARD="${SE_STANDARD-}"
_OVR_KEYSHOT_SCALE="${SE_KEYSHOT_SCALE-}"
_OVR_KEYSHOT_GPU="${SE_KEYSHOT_GPU-}"
_OVR_USER_NAME="${SE_USER_NAME-}"
_OVR_ORGANIZATION="${SE_ORGANIZATION-}"
_OVR_WINESERVER_PERSIST="${SE_WINESERVER_PERSIST-}"
_OVR_DEBUG="${SE_DEBUG-}"
CONF_FILE="$WORK_DIR/config.conf"
if [ ! -f "$CONF_FILE" ] && [ -f "$RES/config.conf.default" ]; then
  cp "$RES/config.conf.default" "$CONF_FILE"
fi
[ -f "$CONF_FILE" ] && source "$CONF_FILE"
[ -n "$_OVR_PERF_PROFILE" ] && SE_PERF_PROFILE="$_OVR_PERF_PROFILE"
[ -n "$_OVR_RETINA_UI" ] && SE_RETINA_UI="$_OVR_RETINA_UI"
[ -n "$_OVR_DPI" ] && SE_DPI="$_OVR_DPI"
[ -n "$_OVR_RETINA_VP" ] && SE_RETINA_VIEWPORT="$_OVR_RETINA_VP"
[ -n "$_OVR_FAST_FINISH" ] && SE_FAST_FINISH="$_OVR_FAST_FINISH"
[ -n "$_OVR_STANDARD" ] && SE_STANDARD="$_OVR_STANDARD"
[ -n "$_OVR_KEYSHOT_SCALE" ] && SE_KEYSHOT_SCALE="$_OVR_KEYSHOT_SCALE"
[ -n "$_OVR_KEYSHOT_GPU" ] && SE_KEYSHOT_GPU="$_OVR_KEYSHOT_GPU"
[ -n "$_OVR_USER_NAME" ] && SE_USER_NAME="$_OVR_USER_NAME"
[ -n "$_OVR_ORGANIZATION" ] && SE_ORGANIZATION="$_OVR_ORGANIZATION"
[ -n "$_OVR_WINESERVER_PERSIST" ] && SE_WINESERVER_PERSIST="$_OVR_WINESERVER_PERSIST"
[ -n "$_OVR_DEBUG" ] && SE_DEBUG="$_OVR_DEBUG"
[ -n "$PROMPT_USER_NAME" ] && SE_USER_NAME="$PROMPT_USER_NAME"
[ -n "$PROMPT_USER_ORG" ] && SE_ORGANIZATION="$PROMPT_USER_ORG"

export SE_USER_NAME="${SE_USER_NAME:-}"
export SE_ORGANIZATION="${SE_ORGANIZATION:-}"
if [ "$NEED_SETUP" = 1 ] && [ -f "$CONF_FILE" ] && { [ -n "$SE_USER_NAME" ] || [ -n "$SE_ORGANIZATION" ]; }; then
  python3 -I - "$CONF_FILE" "$SE_USER_NAME" "$SE_ORGANIZATION" <<'PY' || true
import re, sys
path, name, org = sys.argv[1], sys.argv[2], sys.argv[3]
def esc(v):
    return v.replace("\\", "\\\\").replace('"', '\\"')
text = open(path, encoding="utf-8").read()
for key, val in (("SE_USER_NAME", name), ("SE_ORGANIZATION", org)):
    if not val:
        continue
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

apply_win_user_profile "$PREFIX" "$(find_profile "$PREFIX")" "$SE_USER_NAME"

export SE_KEYSHOT_SCALE="${SE_KEYSHOT_SCALE:-2.5}"
export SE_KEYSHOT_GPU="${SE_KEYSHOT_GPU:-1}"
export SE_WINESERVER_PERSIST="${SE_WINESERVER_PERSIST:-300}"
export SE_PERF_PROFILE="${SE_PERF_PROFILE:-quality}"
case "$SE_PERF_PROFILE" in
  balanced)
    # Kept as a compatibility alias: 1x viewport scaling is unsupported on WineMetalGL.
    ;;
  fast)
    [ -z "${SE_DPI:-}" ] && SE_DPI=144
    ;;
esac
unset _OVR_PERF_PROFILE _OVR_RETINA_UI _OVR_DPI _OVR_RETINA_VP _OVR_FAST_FINISH _OVR_STANDARD _OVR_KEYSHOT_SCALE _OVR_KEYSHOT_GPU _OVR_USER_NAME _OVR_ORGANIZATION _OVR_WINESERVER_PERSIST _OVR_DEBUG PROMPT_USER_NAME PROMPT_USER_ORG

export SE_RETINA_UI="${SE_RETINA_UI:-1}"
export SE_DPI="${SE_DPI:-192}"
export SE_RETINA_VIEWPORT="${SE_RETINA_VIEWPORT:-1}"
export SE_FAST_FINISH="${SE_FAST_FINISH:-1}"
export SE_STANDARD="${SE_STANDARD:-ISO Metric}"

if [ "$SE_RETINA_UI" = "1" ]; then
  _KS_SCALE="${SE_KEYSHOT_SCALE:-2.5}"
  [ "$_KS_SCALE" = "auto" ] && _KS_SCALE="2.5"
else
  _KS_SCALE="1"
fi
unset QT_SCALE_FACTOR
export QT_ENABLE_HIGHDPI_SCALING=1
export QT_SCREEN_SCALE_FACTORS="${_KS_SCALE};${_KS_SCALE};${_KS_SCALE};${_KS_SCALE}"
export QT_SCALE_FACTOR_ROUNDING_POLICY="${QT_SCALE_FACTOR_ROUNDING_POLICY:-PassThrough}"
unset _KS_SCALE

# MetalSharp Wine 17.0 environment (synchronized with env.sh).
MS_CONTENTS="$MS_APP/Contents"
export SE_DEBUG="${SE_DEBUG:-0}"
if [ "$SE_DEBUG" = "1" ]; then
  export MEMDC_GL_DEBUG="${MEMDC_GL_DEBUG:-1}"
  export WINEDEBUG="${WINEDEBUG:--all,err+all}"
else
  export WINEDEBUG="${WINEDEBUG:--all}"
fi
export WINEMSYNC=1
export SE_MSYNC_STATUS=active
export GRAPHICS_BACKEND="dxmt"
export WINEDLLPATH="$MS_CONTENTS/lib/dxmt/x86_64-windows:$MS_CONTENTS/lib/dxmt/i386-windows:$MS_CONTENTS/lib/wine/x86_64-windows:$MS_CONTENTS/lib/wine/i386-windows"
export DYLD_FALLBACK_LIBRARY_PATH="$MS_CONTENTS/lib/dxmt/x86_64-unix:$MS_CONTENTS/lib/wine/x86_64-unix:$MS_CONTENTS/lib${DYLD_FALLBACK_LIBRARY_PATH:+:$DYLD_FALLBACK_LIBRARY_PATH}"
_MS_CACHE="$PREFIX/drive_c/windows/temp/metal-cache"
mkdir -p "$_MS_CACHE" 2>/dev/null || true
export MTL_SHADER_CACHE_PATH="${MTL_SHADER_CACHE_PATH:-$_MS_CACHE}"
export DXMT_METAL_CACHE_PATH="${DXMT_METAL_CACHE_PATH:-$_MS_CACHE}"
export MULLION_SHADER_CACHE_PATH="${MULLION_SHADER_CACHE_PATH:-$_MS_CACHE}"
unset MS_CONTENTS _MS_CACHE

export WINEMETALGL_EMULATE_MODES="${WINEMETALGL_EMULATE_MODES:-0}"
export WINEMETALGL_EXTENSIONS_LENGTH="${WINEMETALGL_EXTENSIONS_LENGTH:-0}"
export MEMDC_GL_HUD_VIEW="${MEMDC_GL_HUD_VIEW:-fix}"
export MEMDC_GL_OLEMENU="${MEMDC_GL_OLEMENU:-fix}"
export MEMDC_GL_FAST_FINISH="${MEMDC_GL_FAST_FINISH:-$SE_FAST_FINISH}"
export MEMDC_GL_RETINA_UI="${MEMDC_GL_RETINA_UI:-$SE_RETINA_UI}"
export MEMDC_GL_RETINA_VIEWPORT="${MEMDC_GL_RETINA_VIEWPORT:-$SE_RETINA_VIEWPORT}"
export FREETYPE_PROPERTIES="${FREETYPE_PROPERTIES:-truetype:interpreter-version=40}"

# KeyShot's GPU mode (docs/keyshot-gpu.md). The app has only our own files. What is translated from the installed KeyShot goes into
# a copy of them next to the Windows drive, never into the app. Any problem here means: KeyShot renders on the CPU.
KS_GPU_FILES="$RES/keyshot-gpu-files"
KS_GPU_WORK="$WORK_DIR/keyshot-gpu"
copy_keyshot_gpu() {
  if [ -f "$KS_GPU_WORK/build-id.txt" ] && [ "$(read_line "$KS_GPU_WORK/build-id.txt")" = "$BUILD_ID" ]; then return 0; fi
  rm -rf "$KS_GPU_WORK.tmp"
  cp -cR "$KS_GPU_FILES" "$KS_GPU_WORK.tmp" 2>/dev/null || { rm -rf "$KS_GPU_WORK.tmp"; cp -R "$KS_GPU_FILES" "$KS_GPU_WORK.tmp"; } || return 1
  # still good after most updates: prepare.sh compares what they were made from
  if [ -d "$KS_GPU_WORK/out/programs" ]; then mv "$KS_GPU_WORK/out/programs" "$KS_GPU_WORK.tmp/out/programs" || return 1; fi
  echo "$BUILD_ID" > "$KS_GPU_WORK.tmp/build-id.txt" || return 1
  rm -rf "$KS_GPU_WORK" && mv "$KS_GPU_WORK.tmp" "$KS_GPU_WORK"
}
KS_GPU_STEP=0
if [ "$OPEN_EXISTING" = 0 ] && [ "$SE_KEYSHOT_GPU" = 1 ] && [ -d "$KS_GPU_FILES" ] && \
   [ -f "$PREFIX/drive_c/Program Files/KeyShot Studio/bin/keyshot.exe" ] && \
   ! pgrep -qf 'KeyShot Studio[/\\]bin[/\\]keyshot\.exe'; then
  if xattr -r "$KS_GPU_FILES" 2>/dev/null | grep -q 'com\.apple\.quarantine'; then
    # macOS would block the libraries, with a warning in the middle of KeyShot's start
    echo "KeyShot GPU mode stays off: macOS has put the app's files in quarantine (downloaded or sent from another Mac)."
  elif copy_keyshot_gpu; then
    export SE_KEYSHOT_GPU_HOME="$KS_GPU_WORK"
    if [ ! -f "$KS_GPU_WORK/out/programs/source.txt" ]; then KS_GPU_STEP=1; step "Preparing KeyShot for the Mac's GPU (once)"; fi
  else
    echo "KeyShot GPU mode stays off: could not copy its files to $KS_GPU_WORK."
  fi
fi

if [ "$OPEN_EXISTING" = 0 ] && [ -x "$RES/apply-config.sh" ]; then
  WINE="$WINE_BIN/wine" WINESERVER="$WINE_BIN/wineserver" SE_APP_RESOURCES="$RES" "$RES/apply-config.sh"
fi
if [ "$KS_GPU_STEP" = 1 ]; then done_step; fi
unset SE_KEYSHOT_GPU_HOME

[ -n "${SE_SETUP_ONLY:-}" ] && { echo "Set up ($MODE)."; exit 0; }
unset SE_MODE SE_SETUP_ONLY

# "Solid Edge 2026" and "KeyShot" in the Dock instead of "wine" (dock-name.c). Called just before Wine starts Solid Edge.
use_dock_name() {
  local lib="$RES/dock-name.dylib"
  if [ "${SE_DOCK_NAME:-1}" != 0 ] && [ -f "$lib" ]; then
    bash "$RES/loader-names.sh" "$MS_APP" || echo "Note: loader-names.sh failed - the Dock may show \"wine\"."
    # Wine would not start if macOS blocked a quarantined library.
    xattr -d com.apple.quarantine "$lib" 2>/dev/null || true
    export DYLD_INSERT_LIBRARIES="$lib${DYLD_INSERT_LIBRARIES:+:$DYLD_INSERT_LIBRARIES}"
  fi
}

EDGE="$PREFIX/drive_c/$(cat "$RES/edge-path.txt")"
cd "$(dirname "$EDGE")"
WINE_ARGS=()
RAW_FILES=()
for arg in "$@"; do
  case "$arg" in
    -psn_*) continue ;;
  esac
  if [ "${arg#/}" != "$arg" ] && [ -e "$arg" ]; then
    RAW_FILES+=("$arg")
    WINE_ARGS+=("Z:${arg//\//\\}")
  else
    WINE_ARGS+=("$arg")
  fi
done
if [ "${#WINE_ARGS[@]}" -gt 0 ] && { [ "$OPEN_EXISTING" = 1 ] || pgrep -qf 'Program[/\\]Edge\.exe' 2>/dev/null; }; then
  echo "Opening in running Solid Edge: ${WINE_ARGS[*]}"
  use_dock_name
  if [ "${#RAW_FILES[@]}" -gt 0 ]; then
    for rf in "${RAW_FILES[@]}"; do
      case "$rf" in
        *.par|*.PAR|*.asm|*.ASM|*.dft|*.DFT|*.psm|*.PSM|*.pwd|*.PWD)
          "$WINE_BIN/wine" start /unix "$rf" || "$WINE_BIN/wine" "$EDGE" "Z:${rf//\//\\}" ;;
        *)
          "$WINE_BIN/wine" "$EDGE" "Z:${rf//\//\\}" ;;
      esac
    done
    exit 0
  fi
  exec "$WINE_BIN/wine" "$EDGE" "${WINE_ARGS[@]}"
fi
[ "${#WINE_ARGS[@]}" -gt 0 ] && echo "Opening on startup: ${WINE_ARGS[*]}"
if [ "${SE_WINESERVER_PERSIST:-0}" -gt 0 ] 2>/dev/null; then
  "$WINE_BIN/wineserver" -p"$SE_WINESERVER_PERSIST" >/dev/null 2>&1 || true
fi
echo "msync: ${SE_MSYNC_STATUS:-active} ($WINE_BIN)"
step "Starting MetalSharp Wine 17.0 and loading Solid Edge ..."
use_dock_name
exec "$WINE_BIN/wine" "$EDGE" ${WINE_ARGS[@]+"${WINE_ARGS[@]}"}
