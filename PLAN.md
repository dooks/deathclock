# Deathclock — single-chip watch firmware

Project root: `~/Projects/deathclock`.

## Context

A wearable e-ink watch that displays the fraction of life lived (Jan 14 1990 → Jan 14 2050, age 0 → 60), to 2 decimal places. The display is intentionally low-information: no seconds, no minutes, no hours — one number that updates ~once every two days.

Architecture (locked in):

- **Single ATtiny85** drives both the DS3231 RTC and the 1.54" e-ink panel via pin-sharing.
- **DS3231 (time already set)** The firmware only reads from it — never writes.
- **Daily refresh at midnight.** The 2-decimal display only changes every ~52 h (`60 yr / 10000 = 2.19 days`), so daily is more than enough.
- **CR1220** 3V main power for the watch.

## Architecture

### Pin map (ATtiny85, all 5 GPIOs used)

| Physical pin | Logical | Function                              |
| ------------ | ------- | ------------------------------------- |
| 1            | PB5     | RESET (ISP only)                      |
| 2            | PB3     | Panel **DC**                          |
| 3            | PB4     | Panel **BUSY** (input)                |
| 4            | GND     | GND                                   |
| 5            | PB0     | RTC SDA / Panel **DIN** *(shared)*    |
| 6            | PB1     | Panel **CS**                          |
| 7            | PB2     | RTC SCL / Panel **CLK** *(shared)*    |
| 8            | VCC     | 3 V                                   |

PB0/PB2 are **temporally shared**: USI-I2C reads the DS3231, the firmware then tears USI down and the same pins drive bit-banged SPI to the panel. The two devices never operate simultaneously.

### Panel RST

Tied directly to VCC. The SSD1681's internal POR handles startup. The original 10 kΩ + 100 nF RC reset network was dropped during bring-up — flaky in practice and unnecessary.

### Decoupling

A **100 nF ceramic across the panel's VCC↔GND** at the panel connector is required for reliable bit-banged SPI. Without it the data lines pick up enough noise to corrupt per-byte writes.

### Driver quirks (see [DOCUMENTATION.md](DOCUMENTATION.md))

Two non-obvious SSD1681 details that the bring-up uncovered:

1. **LUT must be loaded explicitly before the first image write** (`0x22 0xB1`, `0x20`, wait BUSY). Without this the panel accepts commands, accepts data, refreshes — and shows pure noise.
2. **Both RAM buffers (`0x24` and `0x26`) must be written** on every full refresh; the SSD1681 displays the diff between them and `0x26` powers up with random contents.

## File layout

All source lives at the project root next to `deathclock.ino`.

**Source (in tree, working):**
- [deathclock.ino](deathclock.ino) — main sketch (init + render + WDT sleep loop).
- [font.h](font.h) — auto-generated PROGMEM digit bitmaps (32×64 px).
- [scripts/gen_font.py](scripts/gen_font.py) — regenerates `font.h` from a system TTF (uses Pillow).
- [scripts/flash.sh](scripts/flash.sh) — compile + upload via UNO-as-ISP.

**Reference (don't modify):**
- [tiny_test/tiny_test.ino](tiny_test/tiny_test.ino) — proven ATtiny85 PWM baseline.
- [ArduinoISP/ArduinoISP.ino](ArduinoISP/ArduinoISP.ino) — UNO-as-ISP rig.
- [rtc_test/rtc_test.ino](rtc_test/rtc_test.ino) — Tests RTC module (and flashes the current time).

**Tooling:**
- `arduino-cli` (Homebrew) + `TinyCore:avr:x5` board package
- FQBN: `TinyCore:avr:x5:chip=85,clock=8MHz_internal,bod=disable`
- Programmer: `arduinoasisp`, port `/dev/cu.usbmodem101`

#### Power budget back-of-envelope

- Sleep (most of the time): ATtiny85 power-down + DS3231 active ≈ 1.5 µA
- WDT wakes (every 8 s, ~10 ms active each at 1 MHz): ~0.001 µA averaged
- Daily refresh: ~3 s × ~10 mA = 30 mC = 0.0083 mAh per day = 0.35 µA average
- **Total: ~2 µA average** → 35 mAh / 2 µA ≈ 2 years on CR1220

⚠️ **Risk flag: CR1220 pulse current.** CR1220 is rated for ~0.1 mA continuous and tolerates brief pulses up to ~5 mA. E-ink full refresh draws ~15–20 mA for ~2 s. The 100 µF bulk cap must supply most of that pulse.

## Status

Firmware is functionally complete on bench: ATtiny85 reads DS3231 over USI-I2C, computes the fraction, renders the four glyphs, refreshes the panel, and sleeps. Verified showing the correct value (~0.60) for 2026-05-25.

Remaining work is hardware: CR1220 power test, soldering off the breadboard, enclosure.

