#!/usr/bin/env bash
# Launches Solid Edge 2026 using MetalSharp Wine 17.0.
set -euo pipefail
source "$(dirname "$0")/env.sh"

[ -f "$SE_EXE" ] || { echo "Solid Edge is not installed yet - run ./setup.sh or ./install.sh first." >&2; exit 1; }

[ -x "$(dirname "$0")/apply-config.sh" ] && "$(dirname "$0")/apply-config.sh"

cd "$(dirname "$SE_EXE")"
echo "msync: ${SE_MSYNC_STATUS:-active} ($WINE_BIN)" >>"$SE_LOGS/start.log"
exec "$WINE" "$SE_EXE" "$@" >>"$SE_LOGS/start.log" 2>&1
