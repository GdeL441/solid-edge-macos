#!/usr/bin/env bash
# One-command installation of Solid Edge 2026 Community Edition on macOS (MetalSharp Wine 17.0):
#
#   curl -fsSL https://raw.githubusercontent.com/GdeL441/solid-edge-macos/main/install-online.sh | bash
#
# Flow: install Homebrew and Rosetta 2 if needed, download this project to ~/solid-edge-macos,
# open the Siemens download page and wait until the installer ZIP is in "Downloads",
# then install Solid Edge, place "Solid Edge 2026" in Applications, clean up, and launch.
# Environment variables:
#   SE_REPO   GitHub owner/repo (default: GdeL441/solid-edge-macos)
#   SE_BRANCH Git branch (default: main)
#   SE_DIR    Target folder (default: ~/solid-edge-macos)
set -euo pipefail

main() {
  REPO="${SE_REPO:-GdeL441/solid-edge-macos}"
  BRANCH="${SE_BRANCH:-main}"
  TARGET="${SE_DIR:-$HOME/solid-edge-macos}"

  step() { printf '\n\033[1;34m==> %s\033[0m\n' "$*"; }
  fail() { printf '\n\033[1;31mError:\033[0m %s\n' "$*" >&2; exit 1; }

  [ "$(uname -s)" = Darwin ] || fail "macOS only."
  { exec </dev/tty; } 2>/dev/null || true

  step "Homebrew"
  if ! command -v brew >/dev/null; then
    for b in /opt/homebrew/bin/brew /usr/local/bin/brew; do [ -x "$b" ] && eval "$("$b" shellenv)" && break; done
  fi
  if ! command -v brew >/dev/null; then
    echo "    Installing Homebrew (you will be prompted once for your Mac password) ..."
    /bin/bash -c "$(curl -fsSL https://raw.githubusercontent.com/Homebrew/install/HEAD/install.sh)"
    for b in /opt/homebrew/bin/brew /usr/local/bin/brew; do [ -x "$b" ] && eval "$("$b" shellenv)" && break; done
    command -v brew >/dev/null || fail "Homebrew installation failed."
  fi
  echo "    ✓ $(brew --version | head -1)"

  step "Download project to $TARGET"
  if [ -d "$TARGET/.git" ] && command -v git >/dev/null; then
    git -C "$TARGET" pull -q --ff-only || echo "    (Update skipped - local changes?)"
  else
    mkdir -p "$TARGET"
    curl -fsSL "https://codeload.github.com/$REPO/tar.gz/refs/heads/$BRANCH" | tar -xz -C "$TARGET" --strip-components 1
  fi
  [ -x "$TARGET/setup.sh" ] || fail "setup.sh missing in $TARGET"

  cd "$TARGET"
  exec ./setup.sh --app --clean --launch
}

main "$@"; exit $?
