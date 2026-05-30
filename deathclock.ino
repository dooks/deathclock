// Deathclock — ATtiny85 + DS3231 + 1.54" SSD1681 e-ink.
// Shows percent of life lived (Jan 14 1990 -> Jan 14 2050) as "NN.NN%".
// Wakes on WDT every 8s, redraws once per calendar day.
//
// Pin map (ATtiny85 physical pin numbers):
//   Pin 2 = BTN  (hard-refresh button, active LOW to GND, internal pullup)
//   Pin 3 = DC   (panel)
//   Pin 5 = SDA (RTC) / DIN (panel) -- overloaded
//   Pin 6 = CLK  (panel)
//   Pin 7 = SCL (RTC) / CS  (panel) -- overloaded
// Panel RST is tied directly to VCC; SSD1681 internal POR handles startup.
// Panel BUSY is left unconnected; worst-case fixed delays replace polling.

#include <Wire.h>
#include <RTClib.h>
#include <avr/sleep.h>
#include <avr/wdt.h>
#include <avr/interrupt.h>
#include <avr/power.h>
#include "font.h"

// ---- Pins -----------------------------------------------------------------
// Values are Arduino digital pin numbers; mapping to ATtiny85 physical pins
// shown in the comment column.
static const uint8_t PIN_DIN = 0;  // physical pin 5
static const uint8_t PIN_CLK = 1;  // physical pin 6
static const uint8_t PIN_CS  = 2;  // physical pin 7
static const uint8_t PIN_BTN = 3;  // physical pin 2 (active LOW)
static const uint8_t PIN_DC  = 4;  // physical pin 3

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

// Worst-case waits in lieu of polling BUSY. SSD1681 datasheet + Waveshare
// reference timings; padded ~25%.
static const uint16_t WAIT_RESET_MS    = 20;    // SW reset
static const uint16_t WAIT_LUT_LOAD_MS = 2200;  // 0x22 0xB1 + 0x20
static const uint16_t WAIT_FAST_MS     = 1000;  // 0x22 0xC7 + 0x20
static const uint16_t WAIT_FULL_MS     = 2500;  // 0x22 0xF7 + 0x20

// DEBUG layout: "HH.MM.SS" — eight Waveshare Font24 glyphs (17x24), centered.
static const uint8_t GLYPH_COUNT = 8;
static const uint8_t GLYPH_X0 = (DISP_W - GLYPH_COUNT * FONT_W) / 2;  // 32
static const uint8_t GLYPH_Y0 = (DISP_H - FONT_H) / 2;      // 88

static RTC_DS3231 rtc;
static uint8_t lastDrawnDay = 0;  // 0 == "never drawn", forces redraw on boot
static volatile bool hardRefreshRequested = false;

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

__attribute__((unused))
static uint16_t fractionLived(const DateTime &now) {
  uint32_t birth = daysSinceY1(BIRTH_Y, BIRTH_M, BIRTH_D);
  uint32_t death = daysSinceY1(DEATH_Y, DEATH_M, DEATH_D);
  uint32_t today = daysSinceY1(now.year(), now.month(), now.day());
  if (today <= birth) return 0;
  if (today >= death) return 9999;
  return (uint16_t)(((today - birth) * 10000UL) / (death - birth));
}

// ---- Bit-banged SPI to SSD1681 (direct PORTB, MSB first, mode 0) ----------
// PORTB bit positions for the panel lines (pin 2 is the button, not panel).
#define M_DIN _BV(PB0)  // physical pin 5
#define M_CLK _BV(PB1)  // physical pin 6
#define M_CS  _BV(PB2)  // physical pin 7
#define M_DC  _BV(PB4)  // physical pin 3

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

static void panelInit() {
  // Pin directions for SPI phase. PIN_BTN is left alone (configured in setup()).
  pinMode(PIN_DIN, OUTPUT);
  pinMode(PIN_CLK, OUTPUT);
  pinMode(PIN_CS,  OUTPUT);
  pinMode(PIN_DC,  OUTPUT);
  digitalWrite(PIN_CS,  HIGH);
  digitalWrite(PIN_CLK, LOW);

  // Mimics Waveshare's official 1.54" V2 (GDEH0154D67 / SSD1681) reference.
  panelCmd(0x12);                 // SW reset
  delay(WAIT_RESET_MS);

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
  delay(WAIT_LUT_LOAD_MS);

  panelCmd(0x4E); panelData(0x00);                       // RAM X counter = 0
  panelCmd(0x4F); panelData(0xC7); panelData(0x00);      // RAM Y counter = 199
}

static void panelRefresh(bool full) {
  // 0xF7 = full sequence (temp + OSC + LUT), used for hard refresh to clear
  // any ghosting. 0xC7 = LUT + display only (fast), used for routine redraws.
  panelCmd(0x22); panelData(full ? 0xF7 : 0xC7);
  panelCmd(0x20);                   // Master activation
  delay(full ? WAIT_FULL_MS : WAIT_FAST_MS);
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
static void panelDraw(uint8_t hh, uint8_t mm, uint8_t ss) {
  // DEBUG: render "HH.MM.SS" (dot used as separator -- no colon glyph).
  const uint8_t *glyphs[GLYPH_COUNT] = {
    (const uint8_t *)pgm_read_ptr(&FONT_DIGIT[hh / 10]),
    (const uint8_t *)pgm_read_ptr(&FONT_DIGIT[hh % 10]),
    FONT_DOT,
    (const uint8_t *)pgm_read_ptr(&FONT_DIGIT[mm / 10]),
    (const uint8_t *)pgm_read_ptr(&FONT_DIGIT[mm % 10]),
    FONT_DOT,
    (const uint8_t *)pgm_read_ptr(&FONT_DIGIT[ss / 10]),
    (const uint8_t *)pgm_read_ptr(&FONT_DIGIT[ss % 10]),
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
      if (lx >= GLYPH_X0 && lx < GLYPH_X0 + GLYPH_COUNT * FONT_W) {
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
  // The two USI lines are SDA (pin 5, overloaded with DIN) and SCL (pin 7,
  // overloaded with CS).
  USICR = 0;           // disable USI
  pinMode(PIN_DIN, INPUT);
  pinMode(PIN_CS,  INPUT);
  return now;
}

// ---- Wake sources ---------------------------------------------------------
ISR(WDT_vect) { /* just wake */ }

ISR(PCINT0_vect) {
  // Active-low button on physical pin 2. Read in the ISR so a transient
  // blip doesn't latch.
  if ((PINB & _BV(PB3)) == 0) hardRefreshRequested = true;
}

static void setupButton() {
  pinMode(PIN_BTN, INPUT_PULLUP);
  GIMSK |= _BV(PCIE);     // enable pin-change interrupts
  PCMSK |= _BV(PCINT3);   // unmask physical pin 2
}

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
  bool hard = hardRefreshRequested;
  hardRefreshRequested = false;
  // DEBUG: refresh every loop (3 s) and render current wall time.
  panelInit();
  panelDraw(now.hour(), now.minute(), now.second());
  panelRefresh(hard);
  panelDeepSleep();
  lastDrawnDay = now.day();
}

void setup() {
  // Disable peripherals we never use, for power.
  ADCSRA &= ~_BV(ADEN);
  power_adc_disable();
  power_timer1_disable();
  // Timer0 stays on -- millis()/delay() need it.

  setupButton();

  DateTime now = readRtc();
  redrawIfNeeded(now);

  setupWdt8s();
}

void loop() {
  // DEBUG: 3 s poll loop instead of WDT sleep. Polls the button so a press
  // during the delay window is picked up immediately rather than dropped.
  for (uint16_t i = 0; i < 300 && !hardRefreshRequested; i++) {
    if (digitalRead(PIN_BTN) == LOW) hardRefreshRequested = true;
    delay(10);
  }
  DateTime now = readRtc();
  redrawIfNeeded(now);
}
