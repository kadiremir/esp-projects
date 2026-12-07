#!/usr/bin/env bash
# Install the weather app on the ESP32-C6 as main.py (runs on every boot).
# Usage: ./deploy.sh [/dev/cu.usbmodemXXXX]
# Wi-Fi credentials come from ../micropython-apps/secrets.py (not in git).
set -euo pipefail
cd "$(dirname "$0")"
export PATH="$PWD/../../.venv/bin:$PATH"   # mpremote from the project venv, if present
PORT="${1:-$(ls /dev/cu.usbmodem* 2>/dev/null | head -1)}"
[ -n "$PORT" ] || { echo "no /dev/cu.usbmodem* found: is the cable in the socket labelled USB?" >&2; exit 1; }
SECRETS=../micropython-apps/secrets.py
[ -f "$SECRETS" ] || { echo "missing $SECRETS: copy secrets.example.py and fill in your Wi-Fi" >&2; exit 1; }
mp() { mpremote connect "$PORT" "$@"; }

mp mkdir :/lib 2>/dev/null || true
mp cp lib/ssd1306.py :/lib/ssd1306.py + \
   cp lib/sh1106.py :/lib/sh1106.py + \
   cp display.py :display.py + \
   cp "$SECRETS" :secrets.py + \
   cp main.py :main.py + \
   reset
echo "installed weather app as main.py on $PORT"
