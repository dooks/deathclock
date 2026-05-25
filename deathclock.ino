// Deathclock — ATtiny85 + DS3231 + 1.54" SSD1681 e-ink.
// Shows percent of life lived (Jan 14 1990 -> Jan 14 2050) as "NN.NN%".
// Wakes on WDT every 8s, redraws once per calendar day.
//
// Pin map (5 GPIO, temporal sharing):
//   PB0 = SDA (RTC) / DIN (panel)
//   PB1 = CS  (panel)
//   PB2 = SCL (RTC) / CLK (panel)
//   PB3 = DC   (panel)
//   PB4 = BUSY (panel, input)
// Panel RST is tied directly to VCC; SSD1681 internal POR handles startup.

#include <Wire.h>
#include <RTClib.h>
#include <avr/sleep.h>
#include <avr/wdt.h>
#include <avr/interrupt.h>
#include <avr/power.h>
#include "font.h"

// ---- Pins -----------------------------------------------------------------
static const uint8_t PIN_DIN  = 0;  // PB0
static const uint8_t PIN_CS   = 1;  // PB1
static const uint8_t PIN_CLK  = 2;  // PB2
static const uint8_t PIN_DC   = 3;  // PB3
static const uint8_t PIN_BUSY = 4;  // PB4

// ---- Life span ------------------------------------------------------------
static const uint16_t BIRTH_Y = 1990;
static const uint8_t  BIRTH_M = 1;
static const uint8_t  BIRTH_D = 14;
static const uint16_t DEATH_Y = 2050;
static const uint8_t  DEATH_M = 1;
static const uint8_t  DEATH_D = 14;

// ---- Panel ----------------------------------------------------------------
static const uint16_t DISP_W       = 200;
static const uint16_t DISP_H       = 200;
static const uint8_t  DISP_W_BYTES = DISP_W / 8;  // 25
static const uint16_t BUSY_TIMEOUT_MS = 5000;     // safety cap if BUSY never falls

// Layout: "NN.NN%" — six Waveshare Font24 glyphs (17x24), centered on 200x200.
static const uint8_t GLYPH_X0 = (DISP_W - 6 * FONT_W) / 2;  // 49
static const uint8_t GLYPH_Y0 = (DISP_H - FONT_H) / 2;      // 88

static RTC_DS3231 rtc;
static uint8_t lastDrawnDay = 0;  // 0 == "never drawn", forces redraw on boot

// ---- Time math (integer, no floats) ---------------------------------------
static bool isLeap(uint16_t y) {
  return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
}

static uint32_t daysSinceY1(uint16_t y, uint8_t m, uint8_t d) {
  static const uint16_t mdays[] PROGMEM =
    {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
  uint32_t days = (uint32_t)(y - 1) * 365
                + (y - 1) / 4
                - (y - 1) / 100
                + (y - 1) / 400;
  days += pgm_read_word(&mdays[m - 1]);
  if (m > 2 && isLeap(y)) days += 1;
  days += d - 1;
  return days;
}

static uint16_t fractionLived(const DateTime &now) {
  uint32_t birth = daysSinceY1(BIRTH_Y, BIRTH_M, BIRTH_D);
  uint32_t death = daysSinceY1(DEATH_Y, DEATH_M, DEATH_D);
  uint32_t today = daysSinceY1(now.year(), now.month(), now.day());
  if (today <= birth) return 0;
  if (today >= death) return 9999;
  return (uint16_t)(((today - birth) * 10000UL) / (death - birth));
}

// ---- Bit-banged SPI to SSD1681 (direct PORTB, MSB first, mode 0) ----------
// PB0=DIN, PB1=CS, PB2=CLK, PB3=DC, PB4=BUSY
#define M_DIN _BV(PB0)
#define M_CS  _BV(PB1)
#define M_CLK _BV(PB2)
#define M_DC  _BV(PB3)

static inline void spiByte(uint8_t v) {
  for (uint8_t i = 0; i < 8; i++) {
    PORTB &= ~M_CLK;
    if (v & 0x80) PORTB |= M_DIN;
    else          PORTB &= ~M_DIN;
    PORTB |= M_CLK;
    v <<= 1;
  }
}

static void panelCmd(uint8_t c) {
  PORTB &= ~M_DC;
  PORTB &= ~M_CS;
  spiByte(c);
  PORTB |= M_CS;
}

static void panelData(uint8_t d) {
  PORTB |= M_DC;
  PORTB &= ~M_CS;
  spiByte(d);
  PORTB |= M_CS;
}

static void panelWaitBusy() {
  // SSD1681 BUSY: HIGH while operation in progress, LOW when done.
  uint32_t start = millis();
  while (digitalRead(PIN_BUSY) == HIGH) {
    if (millis() - start > BUSY_TIMEOUT_MS) return;
  }
}

static void panelInit() {
  // Pin directions for SPI phase.
  pinMode(PIN_DIN,  OUTPUT);
  pinMode(PIN_CLK,  OUTPUT);
  pinMode(PIN_CS,   OUTPUT);
  pinMode(PIN_DC,   OUTPUT);
  pinMode(PIN_BUSY, INPUT);
  digitalWrite(PIN_CS,  HIGH);
  digitalWrite(PIN_CLK, LOW);

  // Mimics Waveshare's official 1.54" V2 (GDEH0154D67 / SSD1681) reference.
  panelWaitBusy();
  panelCmd(0x12);                 // SW reset
  panelWaitBusy();

  panelCmd(0x01);                 // Driver output control
  panelData(0xC7); panelData(0x00); panelData(0x00);

  panelCmd(0x11); panelData(0x01);                       // Data entry: X+, Y-

  panelCmd(0x44); panelData(0x00); panelData(0x18);      // RAM X: 0..24

  panelCmd(0x45);                                        // RAM Y: 199..0
  panelData(0xC7); panelData(0x00);
  panelData(0x00); panelData(0x00);

  panelCmd(0x3C); panelData(0x01);                       // Border
  panelCmd(0x18); panelData(0x80);                       // Internal temp sensor

  panelCmd(0x22); panelData(0xB1);                       // Load temp + LUT
  panelCmd(0x20);                                        // Master activation
  panelWaitBusy();

  panelCmd(0x4E); panelData(0x00);                       // RAM X counter = 0
  panelCmd(0x4F); panelData(0xC7); panelData(0x00);      // RAM Y counter = 199
  panelWaitBusy();
}

static void panelRefresh() {
  panelCmd(0x22); panelData(0xF7);  // Full refresh sequence
  panelCmd(0x20);                   // Master activation
  panelWaitBusy();
}

static void panelDeepSleep() {
  panelCmd(0x10); panelData(0x01);
  // Release pins so they don't backfeed the panel.
  pinMode(PIN_DIN, INPUT);
  pinMode(PIN_CLK, INPUT);
  pinMode(PIN_CS,  INPUT);
  pinMode(PIN_DC,  INPUT);
}

// ---- Render "NN.NN%" buffer-less, row by row ------------------------------
// Font convention: 1 = ink (black). SSD1681 RAM 0x24: 1 = white, 0 = black.
// Data entry mode 0x01 (X+, Y-) means RAM Y counter starts at 199 and
// decrements -- so writing image rows top-to-bottom maps row 0 to the
// physical bottom of the panel. We compensate by walking rows in reverse.
//
// Image is rotated 90° CW relative to logical glyph space: panel pixel
// (px, py) reads from logical (lx, ly) = (py, DISP_W - 1 - px). That makes
// the glyph row axis run vertically on the panel; on each panel row only a
// single glyph column is visible, so we paint at most one glyph per row.
//
// Writes the same image to BOTH the current (0x24) and previous (0x26)
// RAM buffers, because the SSD1681 full-refresh displays the diff between
// them and 0x26 powers up with random contents.
static void panelDraw(uint16_t value) {
  // value is 0..9999 == NN.NN percent.
  uint8_t whole = value / 100;            // 0..99
  uint8_t frac  = value % 100;            // 0..99
  const uint8_t *glyphs[6] = {
    (const uint8_t *)pgm_read_ptr(&FONT_DIGIT[whole / 10]),
    (const uint8_t *)pgm_read_ptr(&FONT_DIGIT[whole % 10]),
    FONT_DOT,
    (const uint8_t *)pgm_read_ptr(&FONT_DIGIT[frac / 10]),
    (const uint8_t *)pgm_read_ptr(&FONT_DIGIT[frac % 10]),
    FONT_PERCENT,
  };

  for (uint8_t pass = 0; pass < 2; pass++) {
    uint8_t ramCmd = pass ? 0x26 : 0x24;

    // Reset RAM address counter for this buffer.
    panelCmd(0x4E); panelData(0x00);
    panelCmd(0x4F); panelData(0xC7); panelData(0x00);

    // Begin streaming write; CS stays LOW until the whole frame is in.
    PORTB &= ~M_DC; PORTB &= ~M_CS;
    spiByte(ramCmd);
    PORTB |= M_DC;

    uint8_t row[DISP_W_BYTES];
    for (int16_t py = DISP_H - 1; py >= 0; py--) {
      // Default to all-white.
      for (uint8_t i = 0; i < DISP_W_BYTES; i++) row[i] = 0xFF;

      // Map this panel row to a logical X (the glyph-space column).
      uint8_t lx = (uint8_t)py;
      if (lx >= GLYPH_X0 && lx < GLYPH_X0 + 6 * FONT_W) {
        uint8_t rel = lx - GLYPH_X0;
        uint8_t g = rel / FONT_W;
        uint8_t gx = rel % FONT_W;
        uint8_t gx_byte = gx >> 3;
        uint8_t gx_shift = 7 - (gx & 7);
        const uint8_t *glyph = glyphs[g];

        // Walk this glyph column top-to-bottom; each glyph row maps to one
        // panel-x within [GLYPH_Y0, GLYPH_Y0 + FONT_H).
        for (uint8_t gy = 0; gy < FONT_H; gy++) {
          uint8_t gb = pgm_read_byte(glyph + (uint16_t)gy * FONT_W_BYTES + gx_byte);
          if ((gb >> gx_shift) & 1) {
            uint8_t px = DISP_W - 1 - (GLYPH_Y0 + gy);
            row[px >> 3] &= ~(uint8_t)(0x80 >> (px & 7));
          }
        }
      }

      for (uint8_t i = 0; i < DISP_W_BYTES; i++) spiByte(row[i]);
    }

    PORTB |= M_CS;
  }
}

// ---- RTC phase ------------------------------------------------------------
static DateTime readRtc() {
  Wire.begin();
  rtc.begin();
  DateTime now = rtc.now();
  // Hand pins back: stop driving SDA/SCL so panel SPI can take over.
  USICR = 0;           // disable USI
  pinMode(PIN_DIN, INPUT);
  pinMode(PIN_CLK, INPUT);
  return now;
}

// ---- Watchdog sleep -------------------------------------------------------
ISR(WDT_vect) { /* just wake */ }

static void setupWdt8s() {
  cli();
  MCUSR &= ~_BV(WDRF);
  WDTCR = _BV(WDCE) | _BV(WDE);
  WDTCR = _BV(WDIE) | _BV(WDP3) | _BV(WDP0);  // ~8 s, interrupt mode
  sei();
}

static void sleepNow() {
  set_sleep_mode(SLEEP_MODE_PWR_DOWN);
  sleep_enable();
  sleep_bod_disable();
  sei();
  sleep_cpu();
  sleep_disable();
}

// ---- Main -----------------------------------------------------------------
static void redrawIfNeeded(const DateTime &now) {
  if (now.day() == lastDrawnDay) return;
  uint16_t v = fractionLived(now);
  panelInit();
  panelDraw(v);
  panelRefresh();
  panelDeepSleep();
  lastDrawnDay = now.day();
}

void setup() {
  // Disable peripherals we never use, for power.
  ADCSRA &= ~_BV(ADEN);
  power_adc_disable();
  power_timer1_disable();
  // Timer0 stays on -- millis()/delay() need it.

  DateTime now = readRtc();
  redrawIfNeeded(now);

  setupWdt8s();
}

void loop() {
  sleepNow();             // wake every ~8 s
  DateTime now = readRtc();
  redrawIfNeeded(now);
}
