#!/usr/bin/env bash
# Flash an ATtiny85 sketch via UNO-as-ISP.
# Usage: flash.sh [sketch-name]
#   e.g. flash.sh watch_test  -> $ROOT/watch_test/watch_test.ino
#        flash.sh             -> $ROOT/deathclock.ino (default)
set -euo pipefail

ROOT="$HOME/Projects/deathclock"
NAME="${1:-deathclock}"

# Resolve <name> to a sketch path. Arduino sketches live either at the project
# root (root sketch) or in a subfolder of the same name.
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
FQBN="TinyCore:avr:x5:chip=85,clock=8MHz_internal,bod=disable"

arduino-cli compile --fqbn "$FQBN" "$SKETCH_DIR"

arduino-cli upload \
  --fqbn "$FQBN" \
  --programmer arduinoasisp \
  -p "$PORT" \
  "$SKETCH_DIR"
