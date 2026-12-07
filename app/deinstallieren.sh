#!/usr/bin/env bash
# Uninstaller app "Solid Edge deinstallieren.app" (located in the bundle at Contents/MacOS/deinstallieren).
# Moves the main app ("Solid Edge 2026.app", contains Wine), the working folder (~/Library/Application Support/
# SolidEdge2026: Windows prefix with Solid Edge settings, stand.txt, start.log ...), and itself to the Trash
# (only in "installed" mode; in portable mode everything lives inside the app) –
# nothing is permanently deleted until you empty the Trash. User drawings in Documents/Desktop/Downloads
# (only symlinked in the Windows prefix) remain untouched.
# Which paths are meant is stored in Contents/Resources/pfade.txt (line 1: main app, line 2: working folder);
# this file is written by the launcher. If it is missing, the default paths apply.
# SE_OHNE_RUECKFRAGE=1: no dialogs – print list and messages to stdout without confirmation (for tests and scripts);
# if Solid Edge is still running, abort with exit 1. SE_DIALOG_AUFGEBEN=<seconds>: dialogs close automatically
# after this time (counts as "Cancel"; for tests only).
set -uo pipefail

# Started from an environment with WINEPREFIX set (e.g. Terminal)? Re-exec without it – otherwise the
# "is Solid Edge still running?" check below would mistake this script itself for Solid Edge (ps -E shows the launch env).
if [ -n "${WINEPREFIX+x}" ]; then exec env -u WINEPREFIX /bin/bash "$0" "$@"; fi

TITEL="Uninstall Solid Edge"
SELBST="$(cd "$(dirname "$0")/../.." && pwd)"
PFADE="$SELBST/Contents/Resources/pfade.txt"
STANDARD_DATA="$HOME/Library/Application Support/SolidEdge2026"
OHNE_RUECKFRAGE="${SE_OHNE_RUECKFRAGE:-}"

# --- Dialogs (always pass text via argv to AppleScript, never interpolate into source – because of quotes) ---------
# frage <text> <cancel-button> <ok-button>: returns 0 if the ok-button was chosen.
frage() {
  local antwort
  antwort="$(osascript - "$TITEL" "$1" "$2" "$3" "${SE_DIALOG_AUFGEBEN:-0}" 2>>"${TMPDIR:-/tmp}/solidedge-uninstall.log" <<'EOF'
on run argv
  set {titel, txt, nein, ja, aufgeben} to argv
  activate
  if (aufgeben as integer) > 0 then
    set r to display dialog txt with title titel buttons {nein, ja} default button 1 cancel button 1 with icon caution giving up after (aufgeben as integer)
    if gave up of r then return ""
  else
    set r to display dialog txt with title titel buttons {nein, ja} default button 1 cancel button 1 with icon caution
  end if
  return button returned of r
end run
EOF
)" || return 1
  [ "$antwort" = "$3" ]
}
# frage_weiter <text> <cancel-button> <ok-button>: like frage, but with the ok-button as default (for "Check Again").
frage_weiter() {
  local antwort
  antwort="$(osascript - "$TITEL" "$1" "$2" "$3" "${SE_DIALOG_AUFGEBEN:-0}" 2>/dev/null <<'EOF'
on run argv
  set {titel, txt, nein, ja, aufgeben} to argv
  if (aufgeben as integer) > 0 then
    set r to display dialog txt with title titel buttons {nein, ja} default button 2 cancel button 1 with icon caution giving up after (aufgeben as integer)
    if gave up of r then return ""
  else
    set r to display dialog txt with title titel buttons {nein, ja} default button 2 cancel button 1 with icon caution
  end if
  return button returned of r
end run
EOF
)" || return 1
  [ "$antwort" = "$3" ]
}
# meldung <text>: notice with "OK" (or to stdout when SE_OHNE_RUECKFRAGE is set).
meldung() {
  if [ -n "$OHNE_RUECKFRAGE" ]; then printf '%s\n' "$1"; return 0; fi
  osascript - "$TITEL" "$1" "${SE_DIALOG_AUFGEBEN:-0}" >/dev/null 2>&1 <<'EOF' || true
on run argv
  set {titel, txt, aufgeben} to argv
  if (aufgeben as integer) > 0 then
    display dialog txt with title titel buttons {"OK"} default button 1 giving up after (aufgeben as integer)
  else
    display dialog txt with title titel buttons {"OK"} default button 1
  end if
end run
EOF
}

# --- Determine and validate paths -----------------------------------------------------------------------------------
APP=""; DATA=""
if [ -f "$PFADE" ]; then
  APP="$(sed -n 1p "$PFADE")"
  DATA="$(sed -n 2p "$PFADE")"
fi
[ -n "$APP" ] || APP="$(dirname "$SELBST")/Solid Edge 2026.app"
[ -n "$DATA" ] || DATA="$STANDARD_DATA"
APP="${APP%/}"; DATA="${DATA%/}"

# Main app only if it is actually ours (.app containing the SolidEdge2026 launcher).
case "$APP" in
  /*.app) [ -f "$APP/Contents/MacOS/SolidEdge2026" ] && [ "$APP" != "$SELBST" ] || APP="" ;;
  *) APP="" ;;
esac

# Working folder only if it looks like ours and is not a general folder (Home, Library, / ...).
data_ok() {
  local echt home
  case "$1" in /?*) ;; *) return 1 ;; esac
  [ -d "$1" ] || return 1
  echt="$(cd "$1" 2>/dev/null && pwd -P)" || return 1
  home="$(cd "$HOME" 2>/dev/null && pwd -P)" || home="$HOME"
  case "$echt" in
    /|/Users|/Applications|/Library|/System|/Volumes|/private|/private/var|/private/tmp|/tmp) return 1 ;;
    "$home"|"$home/Library"|"$home/Library/Application Support"|"$home/Documents"|"$home/Desktop"|"$home/Downloads") return 1 ;;
  esac
  case "$home/" in "$echt/"*) return 1 ;; esac          # contains the Home folder
  [ "$echt" = "$(cd "$SELBST" && pwd -P)" ] && return 1
  [ -d "$1/prefix" ] || [ -f "$1/stand.txt" ] || [ -f "$1/start.log" ]
}
data_ok "$DATA" || DATA=""

# Display: ~ instead of Home folder.
anzeige() { case "$1" in "$HOME"/*) printf '~/%s' "${1#"$HOME"/}" ;; *) printf '%s' "$1" ;; esac; }
# Size in KB (du -sk) -> "13.2 GB", "712 MB" (decimal units like Finder).
groesse() {
  LC_ALL=C awk -v k="${1:-0}" 'BEGIN {
    b = k * 1024
    if (b >= 1e9) s = sprintf("%.1f GB", b / 1e9)
    else if (b >= 1e6) s = sprintf("%d MB", b / 1e6 + 0.5)
    else s = sprintf("%d KB", b / 1e3 + 0.5)
    print s }'
}

# Only include this uninstaller app itself if it can be moved (not on a DMG, not translocated by macOS).
SELBST_MIT=""
case "$SELBST" in
  */AppTranslocation/*|/Volumes/*) ;;
  *) [ -w "$(dirname "$SELBST")" ] && SELBST_MIT=1 ;;
esac

# --- Nothing found --------------------------------------------------------------------------------------------------
if [ -z "$APP" ] && [ -z "$DATA" ]; then
  TEXT="Solid Edge 2026 was not found – neither the app nor its working folder ($(anzeige "$STANDARD_DATA")). There is nothing to uninstall."
  if [ -n "$OHNE_RUECKFRAGE" ] || [ -z "$SELBST_MIT" ]; then meldung "$TEXT"; exit 0; fi
  frage "$TEXT

Move this uninstaller app to the Trash?" "Cancel" "Move to Trash" || exit 0
  ZIELE=("$SELBST")
else
  # --- Sizes (in parallel, the working folder has many files) and confirmation --------------------------------------
  TMP="$(mktemp -d "${TMPDIR:-/tmp}/se-deinst.XXXXXX")"
  [ -n "$APP" ]  && { du -sk "$APP"  2>/dev/null | tail -1 | cut -f1 > "$TMP/app";  } &
  [ -n "$DATA" ] && { du -sk "$DATA" 2>/dev/null | tail -1 | cut -f1 > "$TMP/data"; } &
  wait
  G_APP="$(groesse "$(cat "$TMP/app" 2>/dev/null)")"
  G_DATA="$(groesse "$(cat "$TMP/data" 2>/dev/null)")"
  rm -f "$TMP/app" "$TMP/data"; rmdir "$TMP" 2>/dev/null

  ZIELE=(); LISTE=""
  [ -n "$APP" ]  && { ZIELE+=("$APP");  LISTE+="• Solid Edge 2026 – $(anzeige "$APP") ($G_APP)"$'\n'; }
  [ -n "$DATA" ] && { ZIELE+=("$DATA"); LISTE+="• Windows environment with Solid Edge settings – $(anzeige "$DATA") ($G_DATA)"$'\n'; }
  [ -n "$SELBST_MIT" ] && { ZIELE+=("$SELBST"); LISTE+="• this uninstaller app"$'\n'; }

  TEXT="The following will be moved to the Trash:

${LISTE}
Your drawings in Documents, Desktop, and Downloads will be kept.
Everything goes to the Trash – it is only permanently removed when you empty the Trash."
  if [ -n "$OHNE_RUECKFRAGE" ]; then
    printf '%s\n' "$TEXT"
  else
    frage "$TEXT" "Cancel" "Move to Trash" || exit 0
  fi

  # --- Is Solid Edge still running from THIS working folder? (process environments, read-only – never terminate) ----
  laeuft() {
    [ -n "$DATA" ] || return 1
    local muster="WINEPREFIX=$DATA/prefix" echt mit_env ohne_env
    echt="WINEPREFIX=$(cd "$DATA" 2>/dev/null && pwd -P)/prefix"   # same folder without symlinks
    # Read the full process list first, then search: this prevents grep itself from appearing in the list, and
    # "grep -q" won't break a running ps pipe (with pipefail that would otherwise count as "not found").
    mit_env="$(ps -E -ww -U "$(id -u)" -o pid=,command= 2>/dev/null)"
    ohne_env="$(ps -ww -U "$(id -u)" -o command= 2>/dev/null)"
    # Match only at word boundary: followed by space, "/ ", or end of line (otherwise ".../prefix2" would also match) –
    # append a space to each line for this (literal search via index, pattern passed via ENVIRON instead of -v so
    # backslashes in the path are not interpreted). ps -E does not show the environment for all processes:
    # Windows programs overwrite that region with their Windows command line, Apple programs hide it.
    # It remains visible for wineserver, which stays running as long as any program in this Windows prefix is running.
    SE_M1="$muster" SE_M2="$echt" awk '
      { z = $0 " "
        if (index(z, ENVIRON["SE_M1"] " ") || index(z, ENVIRON["SE_M1"] "/ ") ||
            index(z, ENVIRON["SE_M2"] " ") || index(z, ENVIRON["SE_M2"] "/ ")) f = 1 }
      END { exit !f }' <<<"$mit_env" && return 0
    # Additionally: programs running directly from the working folder or using the app's Wine (wineserver, wine,
    # Edge.exe by Unix path; .../SolidEdge2026/wine for installations prior to Nov. 2026).
    grep -qF -e "$DATA/wine/" -e "$DATA/prefix/" ${APP:+-e "$APP/Contents/Resources/wine/" -e "$APP/Contents/Resources/MetalSharp-Wine-x86_64.app/"} <<<"$ohne_env"
  }
  while laeuft; do
    TEXT_L="Solid Edge is still running. Please quit Solid Edge (close all windows or File → Exit) and then click \"Check Again\"."
    if [ -n "$OHNE_RUECKFRAGE" ]; then echo "Solid Edge is still running. Please quit Solid Edge – nothing was removed."; exit 1; fi
    frage_weiter "$TEXT_L" "Cancel" "Check Again" || exit 0
    sleep 1
  done
fi

# --- Move to Trash: prefer /usr/bin/trash (no Finder Automation permission needed), fallback to Finder --------------
FEHLER=""
RC=0
if [ -x /usr/bin/trash ]; then
  FEHLER="$(/usr/bin/trash "${ZIELE[@]}" 2>&1)" || RC=$?
else
  RC=1
fi
if [ "$RC" -ne 0 ]; then
  REST=()
  for z in "${ZIELE[@]}"; do [ -e "$z" ] && REST+=("$z"); done
  if [ "${#REST[@]}" -gt 0 ]; then
    RC=0
    FEHLER="$(osascript - "${REST[@]}" 2>&1 >/dev/null <<'EOF'
on run argv
  set liste to {}
  repeat with p in argv
    set end of liste to ((POSIX file (contents of p)) as alias)
  end repeat
  tell application "Finder" to delete liste
end run
EOF
)" || RC=$?
    if [ "$RC" -ne 0 ]; then
      echo "Uninstall trash error: $FEHLER" >>"${TMPDIR:-/tmp}/solidedge-uninstall.log"
      REST2=()
      for z in "${REST[@]}"; do [ -e "$z" ] && REST2+=("$z"); done
      if [ "${#REST2[@]}" -gt 0 ]; then
        case "$FEHLER" in
          *-1743*|*"nicht berechtigt"*|*"Not authorized"*)
            GRUND="macOS did not allow the app to control Finder. Please allow Finder under System Settings → Privacy & Security → Automation for \"$TITEL\" and open the app again." ;;
          *)
            GRUND="Error: $FEHLER
If macOS denied access to Finder: System Settings → Privacy & Security → Automation → \"$TITEL\" → allow Finder." ;;
        esac
        LISTE_R=""; for z in "${REST2[@]}"; do LISTE_R+="• $(anzeige "$z")"$'\n'; done
        meldung "Solid Edge could not be moved to the Trash. Nothing was deleted.

$GRUND

Alternatively, drag these items to the Trash yourself in Finder:
$LISTE_R"
        exit 1
      fi
    fi
  fi
fi

if [ -z "$APP" ] && [ -z "$DATA" ]; then
  meldung "The uninstaller app is now in the Trash."
else
  meldung "Solid Edge 2026 is now in the Trash. It will only be permanently removed and free up disk space when you empty the Trash.
Your drawings in Documents, Desktop, and Downloads have been kept."
fi
exit 0
