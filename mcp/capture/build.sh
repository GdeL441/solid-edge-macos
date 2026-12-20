#!/usr/bin/env bash
# Builds secapture-v2.dll and secapture-inject.exe (mingw-w64, x86_64).
set -euo pipefail
cd "$(dirname "$0")"
CC=x86_64-w64-mingw32-gcc
"$CC" -shared -O2 -s -Wall -o secapture-v2.dll secapture.c -lgdi32 -luser32
"$CC" -O2 -s -Wall -municode -o secapture-inject.exe secapture-inject.c
echo "built: $(pwd)/secapture-v2.dll, secapture-inject.exe"
