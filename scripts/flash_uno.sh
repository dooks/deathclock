#!/usr/bin/env bash
# Flash a sketch directly to an Arduino UNO (no ISP).
# Usage: flash_uno.sh [sketch-name]
#   e.g. flash_uno.sh rtc_seed  -> $ROOT/rtc_seed/rtc_seed.ino
#        flash_uno.sh           -> $ROOT/watch_test/watch_test.ino (default)
set -euo pipefail

ROOT="$HOME/Projects/deathclock"
NAME="${1:-watch_test}"

if   [[ -f "$ROOT/$NAME/$NAME.ino" ]]; then
  SKETCH="$ROOT/$NAME/$NAME.ino"
elif [[ -f "$ROOT/$NAME.ino"        ]]; then
  SKETCH="$ROOT/$NAME.ino"
else
  echo "error: no sketch found for '$NAME' (looked in $ROOT/$NAME/$NAME.ino and $ROOT/$NAME.ino)" >&2
  exit 1
fi

SKETCH_DIR="$(cd "$(dirname "$SKETCH")" && pwd)"

PORT=${PORT:-/dev/cu.usbmodem2101}
FQBN="arduino:avr:uno"

arduino-cli compile --fqbn "$FQBN" "$SKETCH_DIR"

arduino-cli upload \
  --fqbn "$FQBN" \
  -p "$PORT" \
  "$SKETCH_DIR"
