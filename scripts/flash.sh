#!/usr/bin/env bash
# Flash the ATtiny85 via UNO-as-ISP.
set -euo pipefail

cd "$HOME/Projects/deathclock"

PORT=${PORT:-/dev/cu.usbmodem101}
FQBN="TinyCore:avr:x5:chip=85,clock=8MHz_internal,bod=disable"

arduino-cli compile --fqbn "$FQBN" .

arduino-cli upload \
  --fqbn "$FQBN" \
  --programmer arduinoasisp \
  -p "$PORT" \
  .
