#!/bin/bash
# Super 8 Scanner — installation on macOS
#   ./install.sh
# Installs the dependencies with Homebrew, builds the app and copies it to Applications.
set -euo pipefail
cd "$(dirname "$0")"

step() { printf '\n\033[1;34m==> %s\033[0m\n' "$1"; }
fail() { printf '\n\033[1;31m%s\033[0m\n' "$1"; exit 1; }

[[ "$(uname)" == "Darwin" ]] || fail "This project only runs on macOS."

# 1. Apple command line tools (compiler, git)
if ! xcode-select -p >/dev/null 2>&1; then
    step "Installing the Apple developer tools"
    xcode-select --install || true
    fail "Finish the installation in the window that just opened, then run ./install.sh again"
fi

# 2. Homebrew
for b in /opt/homebrew/bin/brew /usr/local/bin/brew; do
    if [[ -x "$b" ]]; then eval "$("$b" shellenv)"; fi
done
if ! command -v brew >/dev/null 2>&1; then
    step "Installing Homebrew (it will ask for your Mac password)"
    /bin/bash -c "$(curl -fsSL https://raw.githubusercontent.com/Homebrew/install/HEAD/install.sh)"
    for b in /opt/homebrew/bin/brew /usr/local/bin/brew; do
        if [[ -x "$b" ]]; then eval "$("$b" shellenv)"; fi
    done
    command -v brew >/dev/null 2>&1 || fail "Homebrew could not be installed."
fi

# 3. Dependencies
step "Installing the dependencies (Qt, CMake, FFmpeg, LibRaw), this may take a few minutes"
brew install qt cmake ffmpeg libraw

# 4. Build
if [[ ! -f pc/third_party/SonyCrSDK/lib/libCr_Core.dylib ]]; then
    printf '\n\033[1;33mSony SDK not found in pc/third_party/SonyCrSDK: only the simulated camera will be available.\033[0m\n'
fi
step "Building the app"
cmake -S pc -B pc/build -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$(brew --prefix qt)"
cmake --build pc/build -j"$(sysctl -n hw.ncpu)"

# 5. Install
dest="/Applications"
[[ -w "$dest" ]] || { dest="$HOME/Applications"; mkdir -p "$dest"; }
step "Installing in $dest"
rm -rf "$dest/Super8Scanner.app"
ditto pc/build/Super8Scanner.app "$dest/Super8Scanner.app"

cat <<EOF

✅ Super8 Scanner is installed: $dest/Super8Scanner.app
   (Launchpad or Spotlight: "Super8Scanner")

Before plugging in the Sony FX2:
  • Network › PC Remote Function › PC Remote: On, connection method USB
  • USB Streaming: Off
  • Close Image Capture and Photos

Arduino: to flash the firmware, plug in the Uno, then run ./flash_arduino.sh

EOF

open "$dest/Super8Scanner.app"
