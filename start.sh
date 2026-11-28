#!/usr/bin/env bash
# Launches Solid Edge 2026 in the Wine environment.
set -euo pipefail
source "$(dirname "$0")/env.sh"

[ -f "$SE_EXE" ] || { echo "Solid Edge is not installed yet – run ./install.sh first." >&2; exit 1; }

cd "$(dirname "$SE_EXE")"
exec "$WINE" "$SE_EXE" "$@" >>"$SE_LOGS/start.log" 2>&1
