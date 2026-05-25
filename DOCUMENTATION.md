# Deathclock — hardware & firmware notes

Living document of quirks discovered while bringing the watch up. Add to it
whenever a new gotcha bites.

## Hardware

### Components

- **MCU:** ATmega-family ATtiny85 (DIP-8, 8 KB flash, 512 B RAM, 8 GPIO incl.
  RESET).
- **RTC:** DS3231 module (I2C, addr 0x68). Has its own backup coin cell and
  on-board 4.7 kΩ I2C pull-ups.
- **Display:** 1.54" Waveshare V2 e-paper, 200×200, SSD1681 controller (panel
  model GDEH0154D67).
- **Power:** CR1220 3 V coin cell, 100 µF bulk cap across VCC/GND on the MCU
  side, 100 nF ceramic across VCC/GND right at the panel connector.

### Pin map (ATtiny85, all 5 GPIOs in use)

| Physical pin | Logical | Function                  |
| ------------ | ------- | ------------------------- |
| 1            | PB5     | RESET (ISP only)          |
| 2            | PB3     | Panel **DC**              |
| 3            | PB4     | Panel **BUSY** (input)    |
| 4            | GND     | GND                       |
| 5            | PB0     | RTC SDA / Panel **DIN** *(shared)* |
| 6            | PB1     | Panel **CS**              |
| 7            | PB2     | RTC SCL / Panel **CLK** *(shared)* |
| 8            | VCC     | 3 V                       |

PB0/PB2 are temporally shared: I2C-USI talks to the DS3231, then the
firmware tears USI down and the same pins drive bit-banged SPI to the panel.
The two devices never operate simultaneously.

### Panel RST

Tied directly to VCC. The SSD1681's internal power-on reset handles startup
fine; the external 10 kΩ + 100 nF RC we initially tried was unreliable in
practice and ate a part for no benefit.

If you ever do want a clean external reset, the RC topology is:

```
VCC ──[10 kΩ]──┬── panel RST
               │
              ═══ 100 nF
               │
              GND
```

Not in series — the resistor is the pull-up to VCC, the cap is parallel
between the RST node and GND.

### Panel BUSY

Wired to PB4 and polled. The SSD1681 drives BUSY **HIGH while working,
LOW when ready**. Leaving BUSY unconnected and using fixed delays "works"
but you waste time on the worst case and can't catch hangs. Polling with a
~5 s timeout catches both.

## Programming

### Toolchain

- `arduino-cli` (Homebrew) with `TinyCore:avr:x5`.
- FQBN: `TinyCore:avr:x5:chip=85,clock=8MHz_internal,bod=disable`.
- Programmer: UNO running `ArduinoISP/ArduinoISP.ino` with a **10 µF cap
  between UNO RESET and GND**. Without that cap, every `avrdude` invocation
  resets the UNO mid-handshake and you get `not in sync: resp=0xNN`.
- ISP wiring: UNO 10→ATtiny85 pin 1 (RESET), UNO 11→pin 5 (MOSI),
  UNO 12→pin 6 (MISO), UNO 13→pin 7 (SCK), UNO 5V→pin 8, UNO GND→pin 4.
- One-shot: `bash scripts/flash.sh`.

### ATtiny85 pin numbering gotcha

Pin numbering goes **counterclockwise from the notch/dot**, looking at the
top of the chip. Physical pin numbers are NOT the same as PBx logical names:

```
    ┌──U──┐
PB5 │1   8│ VCC
PB3 │2   7│ PB2
PB4 │3   6│ PB1
GND │4   5│ PB0
    └─────┘
```

`PB0..PB2` are pins 5/6/7 — easy to swap if you read the schematic too fast.
A signature-mismatch error during ISP (`expected signature ... is 1E 93 0B`)
almost always means a swapped or loose RESET/MOSI/MISO wire.

## SSD1681 driver

### Bit-banged SPI

Hardware SPI doesn't exist on the ATtiny85 (USI handles I2C instead). We
bit-bang in software using direct PORTB writes:

```c
static inline void spiByte(uint8_t v) {
  for (uint8_t i = 0; i < 8; i++) {
    PORTB &= ~M_CLK;
    if (v & 0x80) PORTB |= M_DIN;
    else          PORTB &= ~M_DIN;
    PORTB |= M_CLK;
    v <<= 1;
  }
}
```

`digitalWrite()` worked too but adds ~4 µs of jitter per call; direct port
writes are deterministic, atomic, and ~10× faster, which matters when
streaming 5000 bytes of image data.

### Init sequence (canonical)

Mimics Waveshare's official 1.54" V2 reference firmware. The order matters
in two places:

1. **SW reset (0x12) before anything else**, then wait for BUSY to fall.
2. **Explicit LUT load (`0x22 0xB1`, then `0x20` master activation, then
   wait BUSY) before the first image write.** Without this step the panel
   accepts commands, accepts data, refreshes — and displays meaningless
   noise. The LUT is required for the controller to know how to render
   pixels.

The full sequence:

| Command | Data           | What                          |
| ------- | -------------- | ----------------------------- |
| 0x12    | —              | SW reset (wait BUSY before & after) |
| 0x01    | C7 00 00       | Driver output ctl: 200 lines  |
| 0x11    | 01             | Data entry: X+, Y-            |
| 0x44    | 00 18          | RAM X range 0..24             |
| 0x45    | C7 00 00 00    | RAM Y range 199..0            |
| 0x3C    | 01             | Border waveform               |
| 0x18    | 80             | Internal temp sensor          |
| 0x22    | B1             | Load temp + LUT               |
| 0x20    | —              | Master activation (wait BUSY) |
| 0x4E    | 00             | RAM X counter = 0             |
| 0x4F    | C7 00          | RAM Y counter = 199           |

### The dual-buffer trap

SSD1681 has **two RAM buffers**: `0x24` (current image) and `0x26` (previous
image). The full-update refresh sequence transitions pixels based on the
*difference* between them. At power-on, `0x26` contains random data, so if
you only write to `0x24` the display looks like noise even though everything
else is working.

**Always write both buffers on a full refresh** (we write the same image to
both).

### Refresh

```
0x22  F7      // full-refresh sequence (load LUT + display)
0x20          // master activation
wait BUSY     // ~2 s
```

Then enter deep sleep (`0x10 0x01`) to drop panel current to ~0 µA between
updates.

### Display data convention

- `1 = white`, `0 = black` for the B/W buffer.
- Data is sent MSB-first; bit 7 of each byte is the leftmost pixel of an
  8-pixel horizontal group.
- 200 × 200 panel → 25 bytes per row → 5000 bytes per frame.

## Power notes

- Sleep current target: ~2 µA average (ATtiny85 power-down + DS3231 + panel
  deep sleep). 2 years on a 35 mAh CR1220.
- Refresh draws ~15 mA for ~2 s; CR1220 can't supply that directly, hence
  the 100 µF bulk cap.
- A 100 nF ceramic directly across the panel's VCC/GND is required for
  reliable SPI on breadboarded wiring. Without it you see per-byte bit
  errors that look exactly like the LUT-not-loaded symptom.

## Things that bit us during bring-up

| Symptom | Real cause |
| ------- | ---------- |
| `not in sync: resp=0x18` during upload | UNO 10 µF reset cap missing |
| `expected signature is 1E 93 0B` | Loose / swapped ISP wire (MISO on PB1) |
| Panel still shows old image after re-flash | Forgot to power-cycle; `display.hibernate()` from the previous sketch left the panel in deep sleep, which only wakes on a HW reset pulse |
| Panel never refreshes with RC reset network | Bad solder or wrong-value resistor on the 10 kΩ pull-up — RST below logic-high threshold. Easier fix: tie RST direct to VCC |
| Refresh runs, but image is random noise regardless of data | Missing explicit LUT load (`0x22 0xB1, 0x20, wait BUSY`) before first image write |
| Noise that *kinda* changes with input data | Only wrote to `0x24`; `0x26` still random. Write both buffers |
