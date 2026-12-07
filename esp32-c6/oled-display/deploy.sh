#!/usr/bin/env bash
# Install an app on the ESP32-C6 as main.py (runs on every boot), with the drivers.
# Usage: ./deploy.sh [gif.py|scroll.py|main.py] [/dev/cu.usbmodemXXXX]
#
# The GIF collection is gifs/*.gif. Each GIF is converted to a .bin frame file
# (only when missing or older than the GIF), .bin files whose GIF is gone are
# deleted, and the board's set of .bin files is made to match.
set -euo pipefail
cd "$(dirname "$0")"
export PATH="$PWD/../.venv/bin:$PATH"   # mpremote + python from the project venv
APP="${1:-gif.py}"
PORT="${2:-$(ls /dev/cu.usbmodem* 2>/dev/null | head -1)}"
PY="${PY:-../.venv/bin/python}"
CONVERT_OPTS="${CONVERT_OPTS:---crop}"
[ -f "$APP" ] || { echo "no such app: $APP" >&2; exit 1; }
[ -n "$PORT" ] || { echo "no /dev/cu.usbmodem* found: is the cable in the socket labelled USB?" >&2; exit 1; }
mp() { mpremote connect "$PORT" "$@"; }

# 1. convert gifs/*.gif -> *.bin (stale or missing ones only)
shopt -s nullglob
wanted=()
for gif in gifs/*.gif; do
  name=$(basename "${gif%.gif}")
  bin="$name.bin"
  wanted+=("$bin")
  if [ ! -f "$bin" ] || [ "$gif" -nt "$bin" ]; then
    echo "converting $gif"
    "$PY" -I tools/gif2oled.py "$gif" "$bin" $CONVERT_OPTS
  fi
done
for bin in *.bin; do
  keep=0
  for w in "${wanted[@]}"; do [ "$w" = "$bin" ] && keep=1; done
  [ $keep = 1 ] || { echo "removing $bin (no gifs/${bin%.bin}.gif)"; rm "$bin"; }
done
[ ${#wanted[@]} -gt 0 ] || echo "warning: no GIFs in gifs/, the player will have nothing to show"

# 2. sync the collection to the board
mp mkdir :/lib 2>/dev/null || true
on_board=$(mp ls : | awk '/\.bin$/ {print $2}')
for f in $on_board; do
  [ -f "$f" ] || { echo "removing $f from the board"; mp rm ":$f"; }
done
for f in *.bin; do
  mp cp "$f" ":$f"
done

# 3. install the app and restart
mp cp lib/ssd1306.py :/lib/ssd1306.py + \
   cp lib/sh1106.py :/lib/sh1106.py + \
   cp display.py :display.py + \
   cp "$APP" :main.py + \
   reset
echo "installed $APP as main.py on $PORT"
