#!/usr/bin/env bash
# Uninstaller app "Uninstall Solid Edge.app" (Contents/MacOS/uninstall).
# Moves the main app ("Solid Edge 2026.app"), the working folder (~/Library/Application Support/SolidEdge2026),
# and itself to the Trash (installed mode only; in portable mode everything lives inside the app).
# User drawings in Documents/Desktop/Downloads (only symlinked in the prefix) remain untouched.
# Paths are stored in Contents/Resources/paths.txt (line 1: app, line 2: working folder).
# Env: SE_NO_PROMPT=1 (non-interactive stdout mode), SE_DIALOG_TIMEOUT=<seconds> (auto-cancel for tests).
set -uo pipefail

if [ -n "${WINEPREFIX+x}" ]; then exec env -u WINEPREFIX /bin/bash "$0" "$@"; fi

TITLE="Uninstall Solid Edge"
SELF="$(cd "$(dirname "$0")/../.." && pwd)"
PATHS_FILE="$SELF/Contents/Resources/paths.txt"
[ -f "$PATHS_FILE" ] || PATHS_FILE="$SELF/Contents/Resources/pfade.txt"
DEFAULT_DATA="$HOME/Library/Application Support/SolidEdge2026"
NO_PROMPT="${SE_NO_PROMPT:-}"

ask() {
  local answer
  answer="$(osascript - "$TITLE" "$1" "$2" "$3" "${SE_DIALOG_TIMEOUT:-0}" 2>>"${TMPDIR:-/tmp}/solidedge-uninstall.log" <<'EOF'
on run argv
  set {dlgTitle, txt, btnNo, btnYes, timeoutSec} to argv
  activate
  if (timeoutSec as integer) > 0 then
    set r to display dialog txt with title dlgTitle buttons {btnNo, btnYes} default button 1 cancel button 1 with icon caution giving up after (timeoutSec as integer)
    if gave up of r then return ""
  else
    set r to display dialog txt with title dlgTitle buttons {btnNo, btnYes} default button 1 cancel button 1 with icon caution
  end if
  return button returned of r
end run
EOF
)" || return 1
  [ "$answer" = "$3" ]
}

ask_continue() {
  local answer
  answer="$(osascript - "$TITLE" "$1" "$2" "$3" "${SE_DIALOG_TIMEOUT:-0}" 2>/dev/null <<'EOF'
on run argv
  set {dlgTitle, txt, btnNo, btnYes, timeoutSec} to argv
  if (timeoutSec as integer) > 0 then
    set r to display dialog txt with title dlgTitle buttons {btnNo, btnYes} default button 2 cancel button 1 with icon caution giving up after (timeoutSec as integer)
    if gave up of r then return ""
  else
    set r to display dialog txt with title dlgTitle buttons {btnNo, btnYes} default button 2 cancel button 1 with icon caution
  end if
  return button returned of r
end run
EOF
)" || return 1
  [ "$answer" = "$3" ]
}

notify() {
  if [ -n "$NO_PROMPT" ]; then printf '%s\n' "$1"; return 0; fi
  osascript - "$TITLE" "$1" "${SE_DIALOG_TIMEOUT:-0}" >/dev/null 2>&1 <<'EOF' || true
on run argv
  set {dlgTitle, txt, timeoutSec} to argv
  if (timeoutSec as integer) > 0 then
    display dialog txt with title dlgTitle buttons {"OK"} default button 1 giving up after (timeoutSec as integer)
  else
    display dialog txt with title dlgTitle buttons {"OK"} default button 1
  end if
end run
EOF
}

APP=""; DATA=""
if [ -f "$PATHS_FILE" ]; then
  APP="$(sed -n 1p "$PATHS_FILE")"
  DATA="$(sed -n 2p "$PATHS_FILE")"
fi
[ -n "$APP" ] || APP="$(dirname "$SELF")/Solid Edge 2026.app"
[ -n "$DATA" ] || DATA="$DEFAULT_DATA"
APP="${APP%/}"; DATA="${DATA%/}"

case "$APP" in
  /*.app) [ -f "$APP/Contents/MacOS/SolidEdge2026" ] && [ "$APP" != "$SELF" ] || APP="" ;;
  *) APP="" ;;
esac

data_ok() {
  local real_dir home_dir
  case "$1" in /?*) ;; *) return 1 ;; esac
  [ -d "$1" ] || return 1
  real_dir="$(cd "$1" 2>/dev/null && pwd -P)" || return 1
  home_dir="$(cd "$HOME" 2>/dev/null && pwd -P)" || home_dir="$HOME"
  case "$real_dir" in
    /|/Users|/Applications|/Library|/System|/Volumes|/private|/private/var|/private/tmp|/tmp) return 1 ;;
    "$home_dir"|"$home_dir/Library"|"$home_dir/Library/Application Support"|"$home_dir/Documents"|"$home_dir/Desktop"|"$home_dir/Downloads") return 1 ;;
  esac
  case "$home_dir/" in "$real_dir/"*) return 1 ;; esac
  [ "$real_dir" = "$(cd "$SELF" && pwd -P)" ] && return 1
  [ -d "$1/prefix" ] || [ -f "$1/build-id.txt" ] || [ -f "$1/stand.txt" ] || [ -f "$1/start.log" ]
}
data_ok "$DATA" || DATA=""

display_path() { case "$1" in "$HOME"/*) printf '~/%s' "${1#"$HOME"/}" ;; *) printf '%s' "$1" ;; esac; }
format_size() {
  LC_ALL=C awk -v k="${1:-0}" 'BEGIN {
    b = k * 1024
    if (b >= 1e9) s = sprintf("%.1f GB", b / 1e9)
    else if (b >= 1e6) s = sprintf("%d MB", b / 1e6 + 0.5)
    else s = sprintf("%d KB", b / 1e3 + 0.5)
    print s }'
}

INCLUDE_SELF=""
case "$SELF" in
  */AppTranslocation/*|/Volumes/*) ;;
  *) [ -w "$(dirname "$SELF")" ] && INCLUDE_SELF=1 ;;
esac

if [ -z "$APP" ] && [ -z "$DATA" ]; then
  TEXT="Solid Edge 2026 was not found - neither the app nor its working folder ($(display_path "$DEFAULT_DATA")). There is nothing to uninstall."
  if [ -n "$NO_PROMPT" ] || [ -z "$INCLUDE_SELF" ]; then notify "$TEXT"; exit 0; fi
  ask "$TEXT

Move this uninstaller app to the Trash?" "Cancel" "Move to Trash" || exit 0
  TARGETS=("$SELF")
else
  TMP="$(mktemp -d "${TMPDIR:-/tmp}/se-uninstall.XXXXXX")"
  [ -n "$APP" ]  && { du -sk "$APP"  2>/dev/null | tail -1 | cut -f1 > "$TMP/app";  } &
  [ -n "$DATA" ] && { du -sk "$DATA" 2>/dev/null | tail -1 | cut -f1 > "$TMP/data"; } &
  wait
  APP_SIZE="$(format_size "$(cat "$TMP/app" 2>/dev/null)")"
  DATA_SIZE="$(format_size "$(cat "$TMP/data" 2>/dev/null)")"
  rm -f "$TMP/app" "$TMP/data"; rmdir "$TMP" 2>/dev/null

  TARGETS=(); LIST=""
  [ -n "$APP" ]          && { TARGETS+=("$APP");  LIST+="• Solid Edge 2026 - $(display_path "$APP") ($APP_SIZE)"$'\n'; }
  [ -n "$DATA" ]         && { TARGETS+=("$DATA"); LIST+="• Windows environment with Solid Edge settings - $(display_path "$DATA") ($DATA_SIZE)"$'\n'; }
  [ -n "$INCLUDE_SELF" ] && { TARGETS+=("$SELF"); LIST+="• this uninstaller app"$'\n'; }

  TEXT="The following will be moved to the Trash:

${LIST}
Your drawings in Documents, Desktop, and Downloads will be kept.
Everything goes to the Trash - it is only permanently removed when you empty the Trash."
  if [ -n "$NO_PROMPT" ]; then
    printf '%s\n' "$TEXT"
  else
    ask "$TEXT" "Cancel" "Move to Trash" || exit 0
  fi

  is_running() {
    [ -n "$DATA" ] || return 1
    local pat="WINEPREFIX=$DATA/prefix" real_pat with_env no_env
    real_pat="WINEPREFIX=$(cd "$DATA" 2>/dev/null && pwd -P)/prefix"
    with_env="$(ps -E -ww -U "$(id -u)" -o pid=,command= 2>/dev/null)"
    no_env="$(ps -ww -U "$(id -u)" -o command= 2>/dev/null)"
    SE_M1="$pat" SE_M2="$real_pat" awk '
      { line = $0 " "
        if (index(line, ENVIRON["SE_M1"] " ") || index(line, ENVIRON["SE_M1"] "/ ") ||
            index(line, ENVIRON["SE_M2"] " ") || index(line, ENVIRON["SE_M2"] "/ ")) f = 1 }
      END { exit !f }' <<<"$with_env" && return 0
    grep -qF -e "$DATA/prefix/" ${APP:+-e "$APP/Contents/Resources/MetalSharp-Wine-x86_64.app/"} <<<"$no_env"
  }
  if [ -n "$DATA" ] && [ -n "$APP" ] && [ -x "$APP/Contents/Resources/MetalSharp-Wine-x86_64.app/Contents/MacOS/wineserver" ]; then
    if ! ps axo command= 2>/dev/null | grep -qE 'Program[/\\]Edge\.exe|KeyShot Studio[/\\]bin[/\\]keyshot\.exe'; then
      WINEPREFIX="$DATA/prefix" "$APP/Contents/Resources/MetalSharp-Wine-x86_64.app/Contents/MacOS/wineserver" -k >/dev/null 2>&1 || true
      sleep 0.5
    fi
  fi
  while is_running; do
    TEXT_RUN="Solid Edge is still running. Please quit Solid Edge (close all windows or File -> Exit) and then click \"Check Again\"."
    if [ -n "$NO_PROMPT" ]; then echo "Solid Edge is still running. Please quit Solid Edge - nothing was removed."; exit 1; fi
    ask_continue "$TEXT_RUN" "Cancel" "Check Again" || exit 0
    sleep 1
  done
fi

ERR=""
RC=0
if [ -x /usr/bin/trash ]; then
  ERR="$(/usr/bin/trash "${TARGETS[@]}" 2>&1)" || RC=$?
else
  RC=1
fi
if [ "$RC" -ne 0 ]; then
  REM=()
  for t in "${TARGETS[@]}"; do [ -e "$t" ] && REM+=("$t"); done
  if [ "${#REM[@]}" -gt 0 ]; then
    RC=0
    ERR="$(osascript - "${REM[@]}" 2>&1 >/dev/null <<'EOF'
on run argv
  set itemsList to {}
  repeat with p in argv
    set end of itemsList to ((POSIX file (contents of p)) as alias)
  end repeat
  tell application "Finder" to delete itemsList
end run
EOF
)" || RC=$?
    if [ "$RC" -ne 0 ]; then
      echo "Uninstall trash error: $ERR" >>"${TMPDIR:-/tmp}/solidedge-uninstall.log"
      REM2=()
      for t in "${REM[@]}"; do [ -e "$t" ] && REM2+=("$t"); done
      if [ "${#REM2[@]}" -gt 0 ]; then
        case "$ERR" in
          *-1743*|*"Not authorized"*)
            REASON="macOS did not allow the app to control Finder. Please allow Finder under System Settings -> Privacy & Security -> Automation for \"$TITLE\" and open the app again." ;;
          *)
            REASON="Error: $ERR
If macOS denied access to Finder: System Settings -> Privacy & Security -> Automation -> \"$TITLE\" -> allow Finder." ;;
        esac
        LIST_R=""; for t in "${REM2[@]}"; do LIST_R+="• $(display_path "$t")"$'\n'; done
        notify "Solid Edge could not be moved to the Trash. Nothing was deleted.

$REASON

Alternatively, drag these items to the Trash yourself in Finder:
$LIST_R"
        exit 1
      fi
    fi
  fi
fi

if [ -z "$APP" ] && [ -z "$DATA" ]; then
  notify "The uninstaller app is now in the Trash."
else
  notify "Solid Edge 2026 is now in the Trash. It will only be permanently removed and free up disk space when you empty the Trash.
Your drawings in Documents, Desktop, and Downloads have been kept."
fi
exit 0
