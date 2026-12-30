#!/bin/bash
# Super 8 Scanner — flash the firmware on the Arduino Uno
#   ./flash_arduino.sh              (detects the Uno)
#   ./flash_arduino.sh /dev/cu.xxx  (explicit port)
set -euo pipefail
cd "$(dirname "$0")"

fail() { printf '\n\033[1;31m%s\033[0m\n' "$1"; exit 1; }

for b in /opt/homebrew/bin/brew /usr/local/bin/brew; do
    if [[ -x "$b" ]]; then eval "$("$b" shellenv)"; fi
done
command -v brew >/dev/null 2>&1 || fail "Homebrew is required: run ./install.sh first"

if ! command -v arduino-cli >/dev/null 2>&1; then
    echo "==> Installing arduino-cli"
    brew install arduino-cli
fi

echo "==> Preparing (Arduino AVR board + AccelStepper library)"
arduino-cli core update-index
arduino-cli core install arduino:avr
arduino-cli lib install AccelStepper

port="${1:-}"
if [[ -z "$port" ]]; then
    port="$(arduino-cli board list | awk '/arduino:avr:uno/ {print $1; exit}')"
    [[ -n "$port" ]] || port="$(ls /dev/cu.usbmodem* 2>/dev/null | head -1 || true)"
fi
[[ -n "$port" ]] || fail "No Arduino Uno found: plug it in over USB (and quit the Super8 Scanner app), then try again."

echo "==> Building and uploading to $port"
arduino-cli compile --upload -b arduino:avr:uno -p "$port" scanner_firmware

echo
echo "✅ Firmware installed on $port"
