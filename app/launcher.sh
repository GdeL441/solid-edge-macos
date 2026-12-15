#!/usr/bin/env bash
# Launcher for "Solid Edge 2026.app" (located in the bundle at Contents/MacOS/SolidEdge2026).
# The app is shipped small (on first open, macOS verifies every byte in the bundle – with 13 GB that takes over a
# minute with no progress UI). Wine and the Windows environment ("Inhalt", see build-dmg.sh) are copied in by the
# launcher on first launch or after an update: from ~/Library/Application Support/SolidEdge2026/neu (setup.sh) or
# from the mounted DMG (/Volumes/*/.solidedge-inhalt). Anything added to the bundle afterward is not re-verified by macOS.
# Two modes, chosen on first launch (buttons in the wait window, saved in Contents/Resources/modus.txt):
#   installiert  Wine inside the app (Contents/Resources/wine), Windows environment (prefix = Solid Edge settings),
#                start.log and status.txt in the working folder ~/Library/Application Support/SolidEdge2026;
#                "Solid Edge deinstallieren.app" is placed next to the app. Updates preserve settings.
#   portabel     everything inside the app (Wine as above, prefix and logs in Contents/Resources/inhalt) – nothing
#                is left outside. An update (new app) brings a fresh Windows environment.
# During startup, a small wait window (warten.js) shows that work is in progress; it closes as soon as
# Solid Edge displays its first window.
# Environment variables: SE_MODUS=installiert|portabel skips the prompt (setup.sh, tests);
# SE_NUR_EINRICHTEN=1 set up only, do not launch (setup.sh); SE_DATA_DIR alternate working folder (tests).
set -euo pipefail

# Until the wait window is up, avoid spawning helper processes wherever possible: the launcher runs under Rosetta,
# where every process launch costs noticeable time (hence read/cd/${...} instead of cat/dirname/pwd).
cd "${0%/*}/.."; APP_CONTENTS="$PWD"
APP="${APP_CONTENTS%/*}"
RES="$APP_CONTENTS/Resources"
lies() { local z=""; { IFS= read -r z || true; } < "$1" 2>/dev/null || true; printf '%s' "$z"; }   # first line

# Working folder (installed mode) can be overridden via env var (for tests).
DATA="${SE_DATA_DIR:-$HOME/Library/Application Support/SolidEdge2026}"
if [ -x "$RES/MetalSharp-Wine-x86_64.app/Contents/MacOS/wine" ]; then
  WINE_BIN="$RES/MetalSharp-Wine-x86_64.app/Contents/MacOS"
else
  WINE_BIN="$RES/wine/bin"
fi
read -r STAND < "$RES/stand.txt" || true
read -r TEMPLATE_USER < "$RES/prefix-user.txt" || true
ME="${USER:-$(id -un)}"
DEINST="Solid Edge deinstallieren.app"

meldung() {   # pass text via argv so quotes in the text do not break AppleScript
  osascript -e 'on run argv' -e 'display alert "Solid Edge 2026" message (item 1 of argv)' -e 'end run' "$1" \
    </dev/null >/dev/null 2>&1 || true
}
falscher_ort() {
  meldung "Solid Edge cannot be launched from here ($1).

Please drag \"Solid Edge 2026\" into the Applications folder in Finder first and open it from there. If you got the app from a DMG, keep the DMG open – the first launch copies the contents from it."
  exit 1
}

if [ "$HOSTTYPE" != x86_64 ] && ! arch -x86_64 /usr/bin/true 2>/dev/null; then   # if running under Rosetta, it is present
  meldung "Rosetta 2 is missing. Please run in Terminal: softwareupdate --install-rosetta"
  exit 1
fi

# Running directly from the DMG or from App Translocation (a downloaded app that has not been moved) will not work:
# the launcher cannot write anything into the app there.
case "$APP" in */AppTranslocation/*) falscher_ort "the app is running from a read-only macOS translocation folder" ;; esac
[ -d "${APP%/*}/.solidedge-inhalt" ] && falscher_ort "the app is still inside the DMG"

# Mode: saved in app > SE_MODUS > existing installation in working folder (including older ones without mode) > ask.
MODUS=""; [ -f "$RES/modus.txt" ] && { read -r MODUS < "$RES/modus.txt" || true; }
if [ "$MODUS" != installiert ] && [ "$MODUS" != portabel ]; then
  MODUS=""
  case "${SE_MODUS:-}" in installiert|portabel) MODUS="$SE_MODUS" ;; esac
  [ -z "$MODUS" ] && [ -f "$DATA/prefix/.se-ready" ] && MODUS=installiert
  [ -z "$MODUS" ] && [ -n "${SE_NUR_EINRICHTEN:-}" ] && MODUS=portabel
fi
arbeit_setzen() {
  if [ "$MODUS" = portabel ]; then ARBEIT="$RES/inhalt"; else ARBEIT="$DATA"; fi
  PREFIX="$ARBEIT/prefix"
}
ARBEIT=""; PREFIX=""
[ -n "$MODUS" ] && arbeit_setzen

# Is everything present and matching this app? Otherwise contents need to be copied/updated.
NOETIG=0; ASTAND=""
[ -n "$ARBEIT" ] && [ -f "$ARBEIT/stand.txt" ] && { read -r ASTAND < "$ARBEIT/stand.txt" || true; }
if [ -z "$MODUS" ] || [ ! -x "$WINE_BIN/wine" ] || [ ! -f "$PREFIX/.se-ready" ] \
   || [ "$ASTAND" != "$STAND" ]; then NOETIG=1; fi
QUELLE=""
if [ "$NOETIG" = 1 ]; then
  for q in "$DATA/neu" /Volumes/*/.solidedge-inhalt; do
    [ -f "$q/stand.txt" ] && [ "$(lies "$q/stand.txt")" = "$STAND" ] && { QUELLE="$q"; break; }
  done
  if [ -z "$QUELLE" ] && ! { [ -n "$MODUS" ] && [ -f "$PREFIX/.se-ready" ] \
                             && { [ -x "$WINE_BIN/wine" ] || [ -x "$DATA/wine/bin/wine" ]; }; }; then
    meldung "The app contents (Windows environment with Solid Edge) are missing for the first launch. If you got the app from a DMG: double-click the DMG file so it is mounted, then launch Solid Edge again. If you built it with setup.sh: run setup.sh again."
    exit 1
  fi
fi
if { [ "$NOETIG" = 1 ] || [ "$MODUS" = portabel ]; } && [ ! -w "$RES" ]; then
  case "$APP" in /Volumes/*) falscher_ort "the app is on a read-only volume" ;;
                 *) falscher_ort "the app bundle is not writable" ;; esac
fi

# Log and status for the wait window. If mode is not chosen yet, use a temporary folder first – after the choice
# both move to the working folder, leaving symlinks in the temporary folder for the window (it cleans them up at the end).
OPEN_EXISTING=0
if [ "${1:-}" = "--open-existing" ]; then
  OPEN_EXISTING=1
  shift
fi
WAHL=""
if [ -n "$MODUS" ]; then
  [ -d "$ARBEIT" ] || mkdir -p "$ARBEIT"; LOG="$ARBEIT/start.log"; STATUS="$ARBEIT/status.txt"
else
  ZW="$(mktemp -d "${TMPDIR:-/tmp}/solidedge-start.XXXXXX")"
  LOG="$ZW/start.log"; STATUS="$ZW/status.txt"; WAHL="$ZW/wahl.txt"
fi
exec >>"$LOG" 2>&1

# Status: one line per step, "⏳" running, "✓" done.
if [ "$OPEN_EXISTING" = 0 ]; then
  : > "$STATUS"
fi
schritt() { [ "$OPEN_EXISTING" = 0 ] && printf '⏳  %s\n' "$*" >> "$STATUS"; echo "--- $*"; }
fertig()  { [ "$OPEN_EXISTING" = 0 ] && LC_ALL=C sed -i '' '$ s/^⏳/✓ /' "$STATUS" 2>/dev/null || true; }
[ "$OPEN_EXISTING" = 0 ] && echo "✓   macOS verified and launched the app" >> "$STATUS"

# Wait window. After exec below, $$ remains the PID of Edge.exe – that is how the window knows when to close.
FENSTER=""
if [ "$OPEN_EXISTING" = 0 ] && [ -z "${SE_NUR_EINRICHTEN:-}" ] && [ -f "$RES/warten.js" ]; then
  if [ "$NOETIG" = 0 ]; then T1="Starting Solid Edge …"
  elif [ -n "$MODUS" ] && [ -f "$PREFIX/.se-ready" ]; then T1="Updating Solid Edge …"
  else T1="Setting up Solid Edge for the first time …"; fi
  # Launch natively, not under Rosetta like this launcher: starts faster, and the choice buttons
  # (ObjC.registerSubclass) hang indefinitely under Rosetta.
  NATIV=(); [ -d /Library/Apple/usr/libexec/oah ] && NATIV=(arch -arm64)   # oah = Rosetta, Apple Silicon only
  ${NATIV[@]+"${NATIV[@]}"} osascript -l JavaScript "$RES/warten.js" "$$" "$T1" "$STATUS" "$LOG" $WAHL </dev/null >/dev/null 2>&1 &
  FENSTER=$!
fi
echo "=== $(date) Start (user $ME, app $APP, mode ${MODUS:-pending}, working folder ${ARBEIT:-pending})"

# Ask for mode (buttons in the wait window).
if [ -z "$MODUS" ]; then
  if [ -z "$FENSTER" ]; then MODUS=portabel
  else
    echo "Prompting for mode (installiert/portabel) …"
    while [ ! -s "$WAHL" ]; do
      kill -0 "$FENSTER" 2>/dev/null || { echo "Wait window closed, no choice made – aborting."; exit 1; }
      sleep 0.2
    done
    MODUS="$(cat "$WAHL")"
    case "$MODUS" in installiert|portabel) ;; *) echo "Cancelled."; exit 0 ;; esac
  fi
  echo "Selected: $MODUS"
  arbeit_setzen
  mkdir -p "$ARBEIT"
  cat "$LOG" >> "$ARBEIT/start.log"; cat "$STATUS" > "$ARBEIT/status.txt"
  rm -f "$LOG" "$STATUS"
  ln -s "$ARBEIT/start.log" "$LOG"; ln -s "$ARBEIT/status.txt" "$STATUS"
  LOG="$ARBEIT/start.log"; STATUS="$ARBEIT/status.txt"
  exec >>"$LOG" 2>&1
  echo "Working folder: $ARBEIT"
fi

# Copy folder while writing progress to output. On the same volume, use an APFS clone (instant).
kopieren() {   # source target
  rm -rf "$2"
  if [ "$(stat -f %d "$1")" = "$(stat -f %d "$(dirname "$2")")" ] && cp -cR "$1" "$2" 2>/dev/null; then return 0; fi
  rm -rf "$2"
  local gesamt; gesamt="$(du -sk "$1" | cut -f1)"
  ditto "$1" "$2" & local pid=$!
  while kill -0 "$pid" 2>/dev/null; do
    sleep 2
    awk -v k="$(du -sk "$2" 2>/dev/null | cut -f1)" -v g="$gesamt" \
      'BEGIN { if (g > 0) printf "copied: %.1f of %.1f GB (%d %%)\n", k/1048576, g/1048576, 100*k/g }'
  done
  wait "$pid"
}
# Adopt folder: move from neu/ (just a rename on the same volume), otherwise copy. First to .tmp, then
# rename – so an interrupted launch leaves nothing half-done.
uebernehmen() {   # source target
  rm -rf "$2.tmp"
  if [ "$VERSCHIEBEN" = 1 ] && [ "$(stat -f %d "$1")" = "$(stat -f %d "$(dirname "$2")")" ]; then mv "$1" "$2.tmp"
  else kopieren "$1" "$2.tmp"; fi
  # A copy from a downloaded DMG carries the quarantine attribute – remove it for our own copy.
  xattr -dr com.apple.quarantine "$2.tmp" 2>/dev/null || true
}

# Name of the Windows user profile in the prefix (drive_c/users/<name>): the existing profile folder (for
# installations prior to Nov. 2026, the Mac username), otherwise the name from the template ("user"). Wine receives it
# at launch (USER, WINEUSERNAME) – so the Mac username never needs to appear anywhere inside the Windows prefix.
profil() {   # prefix
  local d n=""
  for d in "$1/drive_c/users/$TEMPLATE_USER" "$1/drive_c/users/$ME" "$1"/drive_c/users/*; do
    local bn="$(basename "$d")"
    [ -d "$d" ] && [ ! -L "$d" ] && [ "$bn" != Public ] && [ "$bn" != Default ] && [ "$bn" != "All Users" ] && { n="$bn"; break; }
  done
  echo "${n:-$TEMPLATE_USER}"
}

# Point profile folder links (Desktop, Documents ...) to the current Mac user's home folder. Also run on every
# launch: a portable app can run on another Mac or under a different user.
ordner_verknuepfen() {   # prefix
  local udir pair win mac
  udir="$1/drive_c/users/$(profil "$1")"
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

# Place "Solid Edge deinstallieren.app" next to the app (installed mode only). Pass the paths along.
deinstaller_anlegen() {
  local quelle="$RES/$DEINST" ziel; ziel="$(dirname "$APP")/$DEINST"
  [ -d "$quelle" ] || return 0
  if [ ! -w "$(dirname "$APP")" ]; then echo "Note: $(dirname "$APP") is not writable – skipping uninstaller app."; return 0; fi
  rm -rf "$ziel.tmp"
  ditto "$quelle" "$ziel.tmp"
  printf '%s\n%s\n' "$APP" "$DATA" > "$ziel.tmp/Contents/Resources/pfade.txt"
  xattr -dr com.apple.quarantine "$ziel.tmp" 2>/dev/null || true
  rm -rf "$ziel"; mv "$ziel.tmp" "$ziel"
  echo "Uninstaller app: $ziel"
}

if [ "$NOETIG" = 1 ] && [ -z "$QUELLE" ]; then
  # No matching contents, but a working installation exists: continue with it. Old layout (Wine in working folder):
  # move Wine into the app.
  echo "Contents for build $STAND not found – starting with existing installation."
  if [ ! -x "$WINE_BIN/wine" ]; then
    schritt "Moving Wine into the app"
    VERSCHIEBEN=1; uebernehmen "$DATA/wine" "$RES/wine"; rm -rf "$RES/wine"; mv "$RES/wine.tmp" "$RES/wine"
    fertig
  fi
  echo "$MODUS" > "$RES/modus.txt"
  [ "$MODUS" = installiert ] && deinstaller_anlegen
elif [ "$NOETIG" = 1 ]; then
  echo "Contents: $QUELLE (build $STAND)"
  [ "$QUELLE" = "$DATA/neu" ] && VERSCHIEBEN=1 || VERSCHIEBEN=0

  schritt "Copying Wine (Windows compatibility layer for Mac) into the app"
  if [ -d "$QUELLE/MetalSharp-Wine-x86_64.app" ]; then
    uebernehmen "$QUELLE/MetalSharp-Wine-x86_64.app" "$RES/MetalSharp-Wine-x86_64.app"
    rm -rf "$RES/MetalSharp-Wine-x86_64.app" "$RES/wine"; mv "$RES/MetalSharp-Wine-x86_64.app.tmp" "$RES/MetalSharp-Wine-x86_64.app"
    WINE_BIN="$RES/MetalSharp-Wine-x86_64.app/Contents/MacOS"
  else
    uebernehmen "$QUELLE/wine" "$RES/wine"
    rm -rf "$RES/wine"; mv "$RES/wine.tmp" "$RES/wine"
    WINE_BIN="$RES/wine/bin"
  fi
  fertig

  if [ ! -f "$PREFIX/.se-ready" ]; then
    if [ "$VERSCHIEBEN" = 1 ]; then
      schritt "Moving Windows environment with Solid Edge (first launch only)"
    else
      schritt "Copying Windows environment with Solid Edge from the DMG (~17 GB, first launch only, several minutes) – keep the DMG open until done"
    fi
    uebernehmen "$QUELLE/prefix" "$PREFIX"
    chmod -R u+w "$PREFIX.tmp"
    fertig

    schritt "Linking Documents, Desktop, and Downloads folders with macOS"
    ordner_verknuepfen "$PREFIX.tmp"

    # Drives: only C: and Z: (= /).
    rm -rf "$PREFIX.tmp/dosdevices"
    mkdir -p "$PREFIX.tmp/dosdevices"
    ln -s ../drive_c "$PREFIX.tmp/dosdevices/c:"
    ln -s / "$PREFIX.tmp/dosdevices/z:"

    rm -rf "$PREFIX"
    mv "$PREFIX.tmp" "$PREFIX"
    touch "$PREFIX/.se-ready"
    echo "Prefix set up: $PREFIX"
    fertig
  else
    # App update: only copy our own graphics DLLs into the existing prefix
    # (everything else – settings, documents – remains untouched).
    schritt "Updating graphics libraries (GPU via Metal)"
    PROG="drive_c/$(dirname "$(cat "$RES/edge-path.txt")")"
    for f in "$PROG/opengl32.dll" "$PROG/mesaogl32.dll" "$PROG/libgallium_wgl.dll" "$PROG/libglapi.dll" \
             drive_c/windows/system32/d2d1.dll drive_c/windows/system32/d3d11.dll drive_c/windows/system32/dxgi.dll \
             drive_c/windows/system32/d3d10core.dll drive_c/windows/system32/winemetal.dll \
             drive_c/windows/system32/winemetalgl.dll \
             drive_c/windows/syswow64/d3d11.dll drive_c/windows/syswow64/dxgi.dll \
             drive_c/windows/syswow64/d3d10core.dll drive_c/windows/syswow64/winemetal.dll; do
      if [ -f "$QUELLE/prefix/$f" ] && ! cmp -s "$QUELLE/prefix/$f" "$PREFIX/$f"; then
        mkdir -p "$(dirname "$PREFIX/$f")"
        cp "$QUELLE/prefix/$f" "$PREFIX/$f"; echo "updated: $f"
      fi
    done
    if [ -f "$PREFIX/drive_c/Program Files/KeyShot Studio/bin/keyshot.exe" ]; then
      for ksf in "drive_c/Program Files/KeyShot Studio/bin/opengl32.dll" \
                 "drive_c/Program Files/KeyShot Studio/bin/qt.conf"; do
        if [ -f "$QUELLE/prefix/$ksf" ] && ! cmp -s "$QUELLE/prefix/$ksf" "$PREFIX/$ksf"; then
          cp "$QUELLE/prefix/$ksf" "$PREFIX/$ksf"
          echo "updated: $ksf"
        fi
      done
    elif [ -f "$QUELLE/prefix/drive_c/Program Files/KeyShot Studio/bin/keyshot.exe" ]; then
      mkdir -p "$PREFIX/drive_c/Program Files" "$PREFIX/drive_c/users/Public/Documents"
      kopieren "$QUELLE/prefix/drive_c/Program Files/KeyShot Studio" "$PREFIX/drive_c/Program Files/KeyShot Studio"
      if [ -d "$QUELLE/prefix/drive_c/users/Public/Documents/KeyShot Studio" ] && \
         [ ! -d "$PREFIX/drive_c/users/Public/Documents/KeyShot Studio" ]; then
        kopieren "$QUELLE/prefix/drive_c/users/Public/Documents/KeyShot Studio" "$PREFIX/drive_c/users/Public/Documents/KeyShot Studio"
      fi
      echo "installed: KeyShot Studio 2025.1"
    fi
    if [ ! -f "$PREFIX/drive_c/windows/system32/gecko/2.47.4/wine_gecko/xul.dll" ] && \
       [ -d "$QUELLE/prefix/drive_c/windows/system32/gecko" ]; then
      mkdir -p "$PREFIX/drive_c/windows/system32"
      cp -R "$QUELLE/prefix/drive_c/windows/system32/gecko" "$PREFIX/drive_c/windows/system32/"
      echo "updated: drive_c/windows/system32/gecko"
    fi
    for f in "$QUELLE/prefix/drive_c/windows/Fonts"/selawk*.ttf; do
      [ -f "$f" ] || continue
      bf="drive_c/windows/Fonts/$(basename "$f")"
      if [ ! -f "$PREFIX/$bf" ] || ! cmp -s "$f" "$PREFIX/$bf"; then
        mkdir -p "$PREFIX/drive_c/windows/Fonts"
        cp "$f" "$PREFIX/$bf"; echo "updated: $bf"
      fi
    done
    rm -f "$PREFIX/.se-config-state"
    fertig
  fi

  echo "$STAND" > "$ARBEIT/stand.txt"
  echo "$MODUS" > "$RES/modus.txt"
  [ "$VERSCHIEBEN" = 1 ] && rm -rf "$DATA/neu"
  if [ "$MODUS" = installiert ]; then
    # Old layout: Wine was in the working folder – now inside the app.
    [ -d "$DATA/wine" ] && { rm -rf "$DATA/wine"; echo "removed old $DATA/wine"; }
    deinstaller_anlegen
  else
    rmdir "$DATA" 2>/dev/null || true   # portable: nothing remains outside the app (only if empty)
  fi
fi
[ "$NOETIG" = 0 ] && ordner_verknuepfen "$PREFIX"   # fast when everything is already set up

export PATH="$WINE_BIN:$PATH"
export WINEPREFIX="$PREFIX"
# Windows user = profile in prefix, not the Mac name. Wine's ntdll reads the name from USER (WINEUSERNAME is
# derived from it automatically and only passed to the Windows side) – set both.
WINEUSERNAME="$(profil "$PREFIX")"; export WINEUSERNAME USER="$WINEUSERNAME"

# Load user config.conf (preserving explicit CLI overrides), apply Retina/Selawik/backend settings if changed.
_OVR_PERF_PROFILE="${SE_PERF_PROFILE-}"
_OVR_RETINA_UI="${SE_RETINA_UI-}"
_OVR_DPI="${SE_DPI-}"
_OVR_RETINA_VP="${SE_RETINA_VIEWPORT-}"
_OVR_FAST_FINISH="${SE_FAST_FINISH-}"
_OVR_GL_BACKEND="${SE_GL_BACKEND-}"
_OVR_D3D_BACKEND="${SE_D3D_BACKEND-}"
_OVR_VULKAN_ICD="${SE_VULKAN_ICD-}"
_OVR_KEYSHOT_SCALE="${SE_KEYSHOT_SCALE-}"
CONF_FILE="$ARBEIT/config.conf"
if [ ! -f "$CONF_FILE" ] && [ -f "$RES/config.conf.default" ]; then
  cp "$RES/config.conf.default" "$CONF_FILE"
fi
[ -f "$CONF_FILE" ] && source "$CONF_FILE"
[ -n "$_OVR_PERF_PROFILE" ] && SE_PERF_PROFILE="$_OVR_PERF_PROFILE"
[ -n "$_OVR_RETINA_UI" ] && SE_RETINA_UI="$_OVR_RETINA_UI"
[ -n "$_OVR_DPI" ] && SE_DPI="$_OVR_DPI"
[ -n "$_OVR_RETINA_VP" ] && SE_RETINA_VIEWPORT="$_OVR_RETINA_VP"
[ -n "$_OVR_FAST_FINISH" ] && SE_FAST_FINISH="$_OVR_FAST_FINISH"
[ -n "$_OVR_GL_BACKEND" ] && SE_GL_BACKEND="$_OVR_GL_BACKEND"
[ -n "$_OVR_D3D_BACKEND" ] && SE_D3D_BACKEND="$_OVR_D3D_BACKEND"
[ -n "$_OVR_VULKAN_ICD" ] && SE_VULKAN_ICD="$_OVR_VULKAN_ICD"
[ -n "$_OVR_KEYSHOT_SCALE" ] && SE_KEYSHOT_SCALE="$_OVR_KEYSHOT_SCALE"

export SE_KEYSHOT_SCALE="${SE_KEYSHOT_SCALE:-2.5}"
export SE_PERF_PROFILE="${SE_PERF_PROFILE:-quality}"
case "$SE_PERF_PROFILE" in
  balanced)
    [ -z "$_OVR_RETINA_VP" ] && SE_RETINA_VIEWPORT=0
    ;;
  fast)
    [ -z "$_OVR_RETINA_VP" ] && SE_RETINA_VIEWPORT=0
    [ -z "$_OVR_DPI" ] && SE_DPI=144
    ;;
esac
unset _OVR_PERF_PROFILE _OVR_RETINA_UI _OVR_DPI _OVR_RETINA_VP _OVR_FAST_FINISH _OVR_GL_BACKEND _OVR_D3D_BACKEND _OVR_VULKAN_ICD _OVR_KEYSHOT_SCALE

export SE_RETINA_UI="${SE_RETINA_UI:-1}"
export SE_DPI="${SE_DPI:-192}"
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
export SE_RETINA_VIEWPORT="${SE_RETINA_VIEWPORT:-1}"
export SE_FAST_FINISH="${SE_FAST_FINISH:-1}"
if [ -x "$RES/MetalSharp-Wine-x86_64.app/Contents/MacOS/wine" ]; then
  export SE_GL_BACKEND="${SE_GL_BACKEND:-winemetalgl}"
  export SE_D3D_BACKEND="${SE_D3D_BACKEND:-mullion}"
  _MS_CONTENTS="$RES/MetalSharp-Wine-x86_64.app/Contents"
  case "$SE_D3D_BACKEND" in
    mullion|dxmt)
      export GRAPHICS_BACKEND="dxmt"
      export WINEDLLPATH="$_MS_CONTENTS/lib/dxmt/x86_64-windows:$_MS_CONTENTS/lib/dxmt/i386-windows:$_MS_CONTENTS/lib/wine/x86_64-windows:$_MS_CONTENTS/lib/wine/i386-windows"
      export DYLD_FALLBACK_LIBRARY_PATH="$_MS_CONTENTS/lib/dxmt/x86_64-unix:$_MS_CONTENTS/lib/wine/x86_64-unix:$_MS_CONTENTS/lib${DYLD_FALLBACK_LIBRARY_PATH:+:$DYLD_FALLBACK_LIBRARY_PATH}"
      ;;
    vkd3d-dxvk|dxvk)
      export GRAPHICS_BACKEND="vkd3d"
      export WINEDLLPATH="$_MS_CONTENTS/share/metalsharp/vkd3d/dxvk/x86_64-windows:$_MS_CONTENTS/share/metalsharp/vkd3d/dxvk/i386-windows:$_MS_CONTENTS/lib/wine/x86_64-windows:$_MS_CONTENTS/lib/wine/i386-windows"
      export DYLD_FALLBACK_LIBRARY_PATH="$_MS_CONTENTS/lib/moltenvk-vkmt:$_MS_CONTENTS/lib/wine/x86_64-unix:$_MS_CONTENTS/lib${DYLD_FALLBACK_LIBRARY_PATH:+:$DYLD_FALLBACK_LIBRARY_PATH}"
      ;;
  esac
  _MS_CACHE="$PREFIX/drive_c/windows/temp/metal-cache"
  mkdir -p "$_MS_CACHE" 2>/dev/null || true
  export MTL_SHADER_CACHE_PATH="${MTL_SHADER_CACHE_PATH:-$_MS_CACHE}"
  export DXMT_METAL_CACHE_PATH="${DXMT_METAL_CACHE_PATH:-$_MS_CACHE}"
  unset _MS_CONTENTS _MS_CACHE
else
  export SE_GL_BACKEND="${SE_GL_BACKEND:-mesa}"
  export SE_D3D_BACKEND="${SE_D3D_BACKEND:-dxvk}"
fi
export SE_VULKAN_ICD="${SE_VULKAN_ICD:-moltenvk}"
if [ "$SE_VULKAN_ICD" = "kosmickrisp" ] && [ -f "$RES/kosmickrisp/kosmickrisp_mesa_icd.json" ]; then
  export VK_DRIVER_FILES="$RES/kosmickrisp/kosmickrisp_mesa_icd.json"
fi
export WINEDEBUG="${WINEDEBUG:--all}"
# Enable Mach-semaphore sync (WINEMSYNC) only when the active Wine runtime's ntdll.so supports it.
_MSYNC_STAMP="$PREFIX/.se-msync-cap"
_MSYNC_CACHED=""
[ -f "$_MSYNC_STAMP" ] && read -r _MSYNC_CACHED < "$_MSYNC_STAMP" || true
if [ "$_MSYNC_CACHED" = "$WINE_BIN:active" ]; then
  export WINEMSYNC=1 SE_MSYNC_STATUS=active
elif [ "$_MSYNC_CACHED" = "$WINE_BIN:unavailable" ]; then
  unset WINEMSYNC WINEESYNC
  export SE_MSYNC_STATUS=unavailable
elif LC_ALL=C grep -a -Eq 'WINEMSYNC|WINEUSYNC|WINEWFUSYNC' "$WINE_BIN/../lib/wine/x86_64-unix/ntdll.so" 2>/dev/null; then
  export WINEMSYNC=1 SE_MSYNC_STATUS=active
  printf '%s\n' "$WINE_BIN:active" > "$_MSYNC_STAMP" 2>/dev/null || true
else
  unset WINEMSYNC WINEESYNC
  export SE_MSYNC_STATUS=unavailable
  printf '%s\n' "$WINE_BIN:unavailable" > "$_MSYNC_STAMP" 2>/dev/null || true
fi
unset _MSYNC_STAMP _MSYNC_CACHED
export GALLIUM_DRIVER="${GALLIUM_DRIVER:-zink}"   # 3D view on GPU (Mesa-Zink), llvmpipe = CPU
# opengl32 wrapper (opengl-wrapper/): adapt view.dvx view table to Wine's CRITICAL_SECTION semantics
# (otherwise no HUD: no view cube, no selection rectangle). See README for switches.
export MEMDC_GL_HUD_VIEW="${MEMDC_GL_HUD_VIEW:-fix}"
# Wine's OleSetMenuDescriptor returns E_FAIL on the second removal -> "Close Sketch" aborts (docs/skizze-schliessen.md).
export MEMDC_GL_OLEMENU="${MEMDC_GL_OLEMENU:-fix}"
export MEMDC_GL_FAST_FINISH="${MEMDC_GL_FAST_FINISH:-$SE_FAST_FINISH}"
export MEMDC_GL_RETINA_UI="${MEMDC_GL_RETINA_UI:-$SE_RETINA_UI}"
export MEMDC_GL_RETINA_VIEWPORT="${MEMDC_GL_RETINA_VIEWPORT:-$SE_RETINA_VIEWPORT}"
export WINEMETALGL_EMULATE_MODES="${WINEMETALGL_EMULATE_MODES:-0}"
export WINEMETALGL_EXTENSIONS_LENGTH="${WINEMETALGL_EXTENSIONS_LENGTH:-0}"
export MVK_CONFIG_LOG_LEVEL="${MVK_CONFIG_LOG_LEVEL:-1}"
export MVK_CONFIG_SYNCHRONOUS_QUEUE_SUBMITS="${MVK_CONFIG_SYNCHRONOUS_QUEUE_SUBMITS:-0}"
export MVK_CONFIG_ALLOW_METAL_FENCES="${MVK_CONFIG_ALLOW_METAL_FENCES:-1}"
export MVK_CONFIG_ALLOW_METAL_EVENTS="${MVK_CONFIG_ALLOW_METAL_EVENTS:-1}"
export MVK_CONFIG_FAST_MATH_ENABLED="${MVK_CONFIG_FAST_MATH_ENABLED:-1}"
export MVK_CONFIG_SHOULD_MAXIMIZE_CONCURRENT_COMPILATION="${MVK_CONFIG_SHOULD_MAXIMIZE_CONCURRENT_COMPILATION:-1}"
export MVK_CONFIG_PREALLOCATE_DESCRIPTORS="${MVK_CONFIG_PREALLOCATE_DESCRIPTORS:-1}"
export DXVK_ASYNC="${DXVK_ASYNC:-1}"
export DXVK_LOG_LEVEL="${DXVK_LOG_LEVEL:-none}"
export DXVK_LOG_PATH="${DXVK_LOG_PATH:-none}"
export DXVK_CONFIG_FILE="${DXVK_CONFIG_FILE:-$RES/dxvk.conf}"
export ZINK_DESCRIPTORS="${ZINK_DESCRIPTORS:-lazy}"
export FREETYPE_PROPERTIES="${FREETYPE_PROPERTIES:-truetype:interpreter-version=40}"

if [ "$OPEN_EXISTING" = 0 ] && [ -x "$RES/apply-config.sh" ]; then
  WINE="$WINE_BIN/wine" WINESERVER="$WINE_BIN/wineserver" SE_APP_RESOURCES="$RES" "$RES/apply-config.sh"
fi

# Dock name "Solid Edge 2026" instead of "wine" (app/wine-umbenennen.sh): only for unsigned Wine Staging
# (MetalSharp-Wine-x86_64.app is notarized and resolves lib/dxmt relative to lib/wine/x86_64-unix).
if [ "$OPEN_EXISTING" = 0 ] && [ -x "$RES/wine-umbenennen.sh" ] && [ -w "$RES/wine/lib/wine" ] \
   && { [ ! -L "$RES/wine/lib/wine/x86_64-unix" ] || ! cmp -s "$RES/Wine-Info.plist" "$RES/wine/lib/wine/Solid Edge 2026.app/Info.plist"; }; then
  "$RES/wine-umbenennen.sh" "$RES/wine" "$RES/Wine-Info.plist" "$RES/AppIcon.icns" && echo "Dock name configured"
fi
[ -n "${SE_NUR_EINRICHTEN:-}" ] && { echo "Set up ($MODUS)."; exit 0; }
unset SE_MODUS SE_NUR_EINRICHTEN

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
    win_arg="Z:${arg//\//\\}"
    WINE_ARGS+=("$win_arg")
  else
    WINE_ARGS+=("$arg")
  fi
done
# If Solid Edge is already running and files were opened from Finder, forward via ShellExecute/DDE or Edge.exe.
if [ "${#WINE_ARGS[@]}" -gt 0 ] && { [ "$OPEN_EXISTING" = 1 ] || pgrep -qf 'Program[/\\]Edge\.exe' 2>/dev/null; }; then
  echo "Opening in running Solid Edge: ${WINE_ARGS[*]}"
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
echo "msync: ${SE_MSYNC_STATUS:-unavailable} ($WINE_BIN)"
schritt "Starting Windows environment (Wine) and loading Solid Edge – the Solid Edge splash screen will follow shortly"
exec "$WINE_BIN/wine" "$EDGE" ${WINE_ARGS[@]+"${WINE_ARGS[@]}"}
