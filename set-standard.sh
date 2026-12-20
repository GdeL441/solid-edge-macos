#!/usr/bin/env bash
# Switches Solid Edge's default templates to $SE_STANDARD (default from env.sh: "ISO Metric").
# Solid Edge must be closed for this (values are stored in HKCU; Solid Edge overwrites them on exit).
set -euo pipefail
source "$(dirname "$0")/env.sh"

if ps -axo command= | grep -q '[P]rogram/Edge.exe'; then
  echo "Solid Edge is still running - please close it first." >&2
  exit 1
fi

TPL_WIN='C:\Program Files\Siemens\Solid Edge 2026\Template'
TPL_UNIX="$WINEPREFIX/drive_c/Program Files/Siemens/Solid Edge 2026/Template"
lower="$(echo "$SE_STANDARD" | tr '[:upper:]' '[:lower:]')"
[ -d "$TPL_UNIX/$SE_STANDARD" ] || { echo "Template folder missing: $TPL_UNIX/$SE_STANDARD" >&2; exit 1; }

KEY='HKCU\Software\Siemens\Solid Edge\Version 226\Global\Templates'
set_reg() { "$WINE" reg add "$KEY" /v "$1" /t REG_SZ /d "$2" /f >/dev/null; }

set_reg Standard          "$SE_STANDARD"
set_reg PartTradTemplate  "$TPL_WIN\\$SE_STANDARD\\$lower part.par"
set_reg AsmTradTemplate   "$TPL_WIN\\$SE_STANDARD\\$lower assembly.asm"
set_reg DraftTemplate     "$TPL_WIN\\$SE_STANDARD\\$lower draft.dft"
set_reg PsmTradTemplate   "$TPL_WIN\\$SE_STANDARD\\$lower sheet metal.psm"
set_reg WeldAsmTemplate   "$TPL_WIN\\$SE_STANDARD\\$lower weldment.asm"
if [ -f "$TPL_UNIX/Symbol/$lower symbol.dft" ]; then
  set_reg DraftSymbolTemplate "$TPL_WIN\\Symbol\\$lower symbol.dft"
fi
"$WINESERVER" -w
echo "Standard set to $SE_STANDARD."
