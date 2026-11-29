#!/usr/bin/env bash
# Launches Solid Edge 2026 in the Wine environment.
set -euo pipefail
source "$(dirname "$0")/env.sh"

[ -f "$SE_EXE" ] || { echo "Solid Edge is not installed yet – run ./install.sh first." >&2; exit 1; }

[ -x "$(dirname "$0")/apply-config.sh" ] && "$(dirname "$0")/apply-config.sh"

cd "$(dirname "$SE_EXE")"
echo "msync: ${SE_MSYNC_STATUS:-unavailable} ($WINE_BIN)" >>"$SE_LOGS/start.log"
exec "$WINE" "$SE_EXE" "$@" >>"$SE_LOGS/start.log" 2>&1
