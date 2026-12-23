#!/usr/bin/env bash
# Launches Solid Edge 2026 using MetalSharp Wine 17.0.
set -euo pipefail
source "$(dirname "$0")/env.sh"

# ./start.sh --profile: write to logs/start.log what the UI thread spends its time on (docs/ui-speed.md)
if [ "${1:-}" = "--profile" ]; then
  shift
  export MEMDC_GL_PROFILE=1 MEMDC_GL_PERF=1
fi

on_exit() {
  local rc=$?
  if [ "$rc" -ne 0 ]; then
    echo "Error: Solid Edge failed to start (exit $rc) - see output above and $SE_LOGS/start.log" >&2
  fi
}
trap on_exit EXIT

[ -f "$SE_EXE" ] || { echo "Solid Edge is not installed yet - run ./setup.sh or ./install.sh first." >&2; exit 1; }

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

BASE_PROFILE=""
for _d in "$WINEPREFIX/drive_c/users/${USER:-$(id -un)}" "$WINEPREFIX"/drive_c/users/*; do
  [ -d "$_d" ] && [ ! -L "$_d" ] || continue
  _bn="$(basename "$_d")"
  case "$_bn" in Public|Default|"All Users") continue ;; esac
  BASE_PROFILE="$_bn"
  break
done
[ -n "$BASE_PROFILE" ] && apply_win_user_profile "$WINEPREFIX" "$BASE_PROFILE" "${SE_USER_NAME:-}"
unset _d _bn BASE_PROFILE

[ -x "$(dirname "$0")/apply-config.sh" ] && "$(dirname "$0")/apply-config.sh"

if [ "${SE_WINESERVER_PERSIST:-0}" -gt 0 ] 2>/dev/null; then
  "$WINESERVER" -p"$SE_WINESERVER_PERSIST" >/dev/null 2>&1 || true
fi

cd "$(dirname "$SE_EXE")"
if [ -f "$SE_LOGS/start.log" ]; then
  _LOG_SZ="$(stat -f %z "$SE_LOGS/start.log" 2>/dev/null || echo 0)"
  [ "$_LOG_SZ" -gt 5242880 ] && mv -f "$SE_LOGS/start.log" "$SE_LOGS/start.log.1" || true
  unset _LOG_SZ
fi
echo "msync: ${SE_MSYNC_STATUS:-active} ($WINE_BIN)" >>"$SE_LOGS/start.log"
exec "$WINE" "$SE_EXE" "$@" >>"$SE_LOGS/start.log" 2>&1
