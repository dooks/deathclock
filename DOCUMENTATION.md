# Deathclock — hardware & firmware notes

Living document of quirks discovered while bringing the watch up. Add to it
whenever a new gotcha bites.

## Hardware

### Components

- **Microcontroller:** tinyAVR-family ATtiny85 (DIP-8, 8 KB flash, 512 B RAM, 6 GPIO incl RESET).
- **RTC:** DS3231 module (I2C, addr 0x68). Has its own backup coin cell and on-board 4.7 kΩ I2C pull-ups.
- **Display:** 1.54" Waveshare V2 e-paper, 200×200, SSD1681 controller (panel model GDEH0154D67).
- **Power:** VCC 3 V source. A 100 µF electrolytic across VCC/GND on the ATtiny85 side acts as a local energy reservoir — it charges from the 3 V source during idle and discharges into the panel during the ~15 mA, ~2 s refresh burst, holding VCC steady when the source alone can't keep up. A 100 nF ceramic across VCC/GND right at the panel connector handles the high-frequency switching noise the electrolytic is too slow to filter.

### PCB Map

```
                     ATtiny85 (DIP-8)
                    ┌──────────────┐
           (RESET) ─┤1            8├──── VCC ──┬──── +3 V
                    │              │           │
   BTN ─ GND       ─┤2            7├───────────┼──┬─ DS3231 SCL
                    │              │           │  └─ Panel CS
   Panel DC        ─┤3            6├───────────┼──── Panel CLK
                    │              │           │
           GND     ─┤4            5├───────────┼──┬─ DS3231 SDA
                    └──────────────┘           │  └─ Panel DIN
                                               │
                             100 µF reservoir ─┤
                             across VCC/GND    │
                             near ATtiny85    GND

                          100 nF ceramic across
                          panel VCC/GND at the connector

   Pin 2 has the ATtiny85 internal pullup enabled; the button shorts it
   to GND when pressed. Panel BUSY is left unconnected.
```

Pins 5 and 7 are overloaded between the DS3231 (USI in I2C mode) and the
panel (bit-banged SPI); see [Pin map](#pin-map-attiny85-all-5-gpios-in-use).

### Display map (SSD1681)

| Pin  | Color (wire) | Function                                              |
| ---- | ------------ | ----------------------------------------------------- |
| BUSY | PURPLE       | Busy status output — left unconnected; firmware uses worst-case fixed delays |
| RST  | WHITE        | Active-low hardware reset; tied to VCC (see below)    |
| DC   | GREEN        | Data/Command select (HIGH = data, LOW = command)      |
| CS   | ORANGE       | SPI chip select, active low (overloaded with DS3231 SCL on pin 7) |
| CLK  | YELLOW       | SPI clock                                             |
| DIN  | BLUE         | SPI data in / MOSI (overloaded with DS3231 SDA on pin 5) |
| GND  | GND          | Ground                                                |
| VCC  | GRAY         | 3 V supply; 100 nF ceramic to GND right at the connector |

### Pin map (ATtiny85, all 5 GPIOs in use)

| Physical pin | Display      | RTC | Other                  |
| ------------ | ------------ | --- | ---------------------- |
| 1            |              |     | UNUSED (RESET)         |
| 2            |              |     | **BTN** (active LOW)   |
| 3            | DC (Green)   |     |                        |
| 4            |              |     | GND                    |
| 5            | DIN (Blue)   | SDA | Overloaded             |
| 6            | CLK (Yellow) |     |                        |
| 7            | CS (Orange)  | SCL | Overloaded             |
| 8            |              |     | VCC (3 V)              |

Pins 5 and 7 are overloaded: USI (in I2C mode) talks to the DS3231 over
SDA/SCL, then the firmware tears USI down and the same pins drive bit-banged
SPI to the panel — DIN (overloaded with SDA on pin 5) and CS (overloaded
with SCL on pin 7). The two devices never operate simultaneously. The
overlap is forced by the ATtiny85 USI hardware, which pins SDA to PB0
(pin 5) and SCL to PB2 (pin 7).

### Hard-refresh button (pin 2)

Momentary switch from pin 2 to GND, relying on the ATtiny85 internal pullup —
no external resistor needed. Idle reads HIGH, pressed reads LOW. The
corresponding pin-change interrupt is unmasked so a press fires
`PCINT0_vect`, which both wakes the MCU from power-down sleep and latches a
`hardRefreshRequested` flag. The next redraw consumes the flag and uses the
SSD1681 full-LUT update sequence (`0x22 0xF7`) instead of the fast (`0xC7`)
path, which clears any ghosting accumulated by repeated fast refreshes.

The ISR only sets the flag when pin 2 reads LOW, so the release edge (which
also fires PCINT0) is harmless. No software debounce — the full refresh
itself takes ~2 s, so by the time the loop is ready to consume another
press, contact bounce is long over.

### Panel BUSY (not used)

The SSD1681 BUSY line is left unconnected. Dropping it freed a GPIO for the
button, and we replaced polling with worst-case fixed delays:

| Wait point                             | Constant            | Value   |
| -------------------------------------- | ------------------- | ------- |
| After SW reset (`0x12`)                | `WAIT_RESET_MS`     | 20 ms   |
| After LUT load (`0x22 B1` + `0x20`)    | `WAIT_LUT_LOAD_MS`  | 2200 ms |
| After fast refresh (`0x22 C7` + `0x20`)| `WAIT_FAST_MS`      | 1000 ms |
| After full refresh (`0x22 F7` + `0x20`)| `WAIT_FULL_MS`      | 2500 ms |

These are SSD1681 datasheet / Waveshare reference timings padded ~25%.
You trade ~500 ms per refresh (vs. polling) for one freed GPIO and the
loss of hang detection — acceptable since the panel doesn't hang in
practice and we have a button to force a redraw if it ever does.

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

1. **SW reset (0x12) before anything else**, then wait ~20 ms.
2. **Explicit LUT load (`0x22 0xB1`, then `0x20` master activation, then
   wait ~2.2 s) before the first image write.** Without this step the panel
   accepts commands, accepts data, refreshes — and displays meaningless
   noise. The LUT is required for the controller to know how to render
   pixels.

The full sequence:

| Command | Data           | What                          |
| ------- | -------------- | ----------------------------- |
| 0x12    | —              | SW reset (delay ~20 ms after)       |
| 0x01    | C7 00 00       | Driver output ctl: 200 lines  |
| 0x11    | 01             | Data entry: X+, Y-            |
| 0x44    | 00 18          | RAM X range 0..24             |
| 0x45    | C7 00 00 00    | RAM Y range 199..0            |
| 0x3C    | 01             | Border waveform               |
| 0x18    | 80             | Internal temp sensor          |
| 0x22    | B1             | Load temp + LUT               |
| 0x20    | —              | Master activation (delay ~2.2 s)    |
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
0x22  C7      // fast refresh (LUT + display), used for routine redraws
              //   or
0x22  F7      // full refresh (temp + OSC + LUT), used on hard refresh
0x20          // master activation
delay ~1 s    // fast   (WAIT_FAST_MS)
delay ~2.5 s  // full   (WAIT_FULL_MS)
```

Then enter deep sleep (`0x10 0x01`) to drop panel current to ~0 µA between
updates.

### Display data convention

- `1 = white`, `0 = black` for the B/W buffer.
- Data is sent MSB-first; bit 7 of each byte is the leftmost pixel of an
  8-pixel horizontal group.
- 200 × 200 panel → 25 bytes per row → 5000 bytes per frame.

## Power notes

- Sleep current target: ~2 µA average (ATtiny85 power-down + DS3231 + panel deep sleep).
- Refresh draws ~15 mA for ~2 s. The 3 V source can't deliver that step on its own without VCC sagging, so the 100 µF electrolytic at the ATtiny85 sits topped up during idle and dumps charge into the rail when the panel kicks in — sized for ~30 mC of headroom over the burst (15 mA × 2 s) with margin for the inrush at the start of the refresh.
- A 100 nF ceramic directly across the panel's VCC/GND is required for
  reliable SPI on breadboarded wiring. Without it you see per-byte bit
  errors that look exactly like the LUT-not-loaded symptom.

## Things that bit us during bring-up

| Symptom | Real cause |
| ------- | ---------- |
| `not in sync: resp=0x18` during upload | UNO 10 µF reset cap missing |
| `expected signature is 1E 93 0B` | Loose / swapped ISP wire (MISO on pin 6) |
| Panel still shows old image after re-flash | Forgot to power-cycle; `display.hibernate()` from the previous sketch left the panel in deep sleep, which only wakes on a HW reset pulse |
| Panel never refreshes with RC reset network | Bad solder or wrong-value resistor on the 10 kΩ pull-up — RST below logic-high threshold. Easier fix: tie RST direct to VCC |
| Refresh runs, but image is random noise regardless of data | Missing explicit LUT load (`0x22 0xB1, 0x20`, delay ~2.2 s) before first image write |
| Noise that *kinda* changes with input data | Only wrote to `0x24`; `0x26` still random. Write both buffers |
