#!/usr/bin/env bash
# One-command installation of Solid Edge 2026 Community Edition on macOS:
#
#   curl -fsSL https://raw.githubusercontent.com/JustNotesa/solid-edge-macos/main/install-online.sh | bash
#
# Flow: install Homebrew and Rosetta 2 if needed (prompts once for your Mac password), download this project
# to ~/solid-edge-macos, open the Siemens download page and wait until the installer is in "Downloads",
# then install Solid Edge, place "Solid Edge 2026" in Applications, clean up, and launch.
# Environment variables: SE_ZIEL (project folder, default ~/solid-edge-macos), SE_ZWEIG (Git branch, default main).
set -euo pipefail

main() {
  REPO="JustNotesa/solid-edge-macos"
  ZWEIG="${SE_ZWEIG:-main}"
  ZIEL="${SE_ZIEL:-$HOME/solid-edge-macos}"

  schritt() { printf '\n\033[1;34m==> %s\033[0m\n' "$*"; }
  fehler()  { printf '\n\033[1;31mError:\033[0m %s\n' "$*" >&2; exit 1; }

  [ "$(uname -s)" = Darwin ] || fehler "macOS only."
  # Read keyboard input (password) from the terminal when invoked via "curl … | bash". Only possible here because bash
  # reads the script itself from stdin – once inside a function, it has already been read completely.
  { exec </dev/tty; } 2>/dev/null || true

  schritt "Homebrew"
  if ! command -v brew >/dev/null; then
    for b in /opt/homebrew/bin/brew /usr/local/bin/brew; do [ -x "$b" ] && eval "$("$b" shellenv)" && break; done
  fi
  if ! command -v brew >/dev/null; then
    echo "    Installing Homebrew (you will be prompted once for your Mac password) …"
    /bin/bash -c "$(curl -fsSL https://raw.githubusercontent.com/Homebrew/install/HEAD/install.sh)"
    for b in /opt/homebrew/bin/brew /usr/local/bin/brew; do [ -x "$b" ] && eval "$("$b" shellenv)" && break; done
    command -v brew >/dev/null || fehler "Homebrew installation failed."
  fi
  echo "    ✓ $(brew --version | head -1)"

  schritt "Download project to $ZIEL"
  if [ -d "$ZIEL/.git" ] && command -v git >/dev/null; then
    git -C "$ZIEL" pull -q --ff-only || echo "    (Update skipped – local changes?)"
  else
    # Without Git: download archive or extract on top when re-run (updates scripts while keeping
    # already downloaded runtimes and the existing installation intact)
    mkdir -p "$ZIEL"
    curl -fsSL "https://codeload.github.com/$REPO/tar.gz/refs/heads/$ZWEIG" | tar -xz -C "$ZIEL" --strip-components 1
  fi
  [ -x "$ZIEL/setup.sh" ] || fehler "setup.sh missing in $ZIEL"

  cd "$ZIEL"
  exec ./setup.sh --app --aufraeumen --starten
}

main "$@"; exit $?
