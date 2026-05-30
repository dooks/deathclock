// watch_test — ATtiny85 + DS3231 + 1.54" SSD1681 e-ink.
// Same wiring as deathclock.ino, but renders TWO lines centered:
//   HH.MM.SS
//   NN.NN%
// and refreshes every 3 seconds instead of once a day. For debugging the
// fast-refresh path on the watch hardware.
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
#include <avr/interrupt.h>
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
static const uint8_t  DISP_W_BYTES = DISP_W / 8;

// Worst-case waits in lieu of polling BUSY.
static const uint16_t WAIT_RESET_MS    = 20;
static const uint16_t WAIT_LUT_LOAD_MS = 2200;
static const uint16_t WAIT_FAST_MS     = 1000;
static const uint16_t WAIT_FULL_MS     = 2500;

static const uint8_t TIME_COUNT = 8;   // "HH.MM.SS"
static const uint8_t PCT_COUNT  = 6;   // "NN.NN%"
static const uint8_t TIME_X0 = (DISP_W - TIME_COUNT * FONT_W) / 2;
static const uint8_t PCT_X0  = (DISP_W - PCT_COUNT  * FONT_W) / 2;
static const uint8_t LINE_GAP = 8;
static const uint8_t TIME_Y0 = (DISP_H - (2 * FONT_H + LINE_GAP)) / 2;
static const uint8_t PCT_Y0  = TIME_Y0 + FONT_H + LINE_GAP;

static RTC_DS3231 rtc;
static volatile bool hardRefreshRequested = false;

// ---- Time math ------------------------------------------------------------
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
  pinMode(PIN_DIN, OUTPUT);
  pinMode(PIN_CLK, OUTPUT);
  pinMode(PIN_CS,  OUTPUT);
  pinMode(PIN_DC,  OUTPUT);
  digitalWrite(PIN_CS,  HIGH);
  digitalWrite(PIN_CLK, LOW);

  panelCmd(0x12);
  delay(WAIT_RESET_MS);

  panelCmd(0x01);
  panelData(0xC7); panelData(0x00); panelData(0x00);

  panelCmd(0x11); panelData(0x01);
  panelCmd(0x44); panelData(0x00); panelData(0x18);
  panelCmd(0x45);
  panelData(0xC7); panelData(0x00);
  panelData(0x00); panelData(0x00);

  panelCmd(0x3C); panelData(0x01);
  panelCmd(0x18); panelData(0x80);

  panelCmd(0x22); panelData(0xB1);
  panelCmd(0x20);
  delay(WAIT_LUT_LOAD_MS);

  panelCmd(0x4E); panelData(0x00);
  panelCmd(0x4F); panelData(0xC7); panelData(0x00);
}

static void panelRefresh(bool full) {
  panelCmd(0x22); panelData(full ? 0xF7 : 0xC7);
  panelCmd(0x20);
  delay(full ? WAIT_FULL_MS : WAIT_FAST_MS);
}

static void panelDeepSleep() {
  panelCmd(0x10); panelData(0x01);
  pinMode(PIN_DIN, INPUT);
  pinMode(PIN_CLK, INPUT);
  pinMode(PIN_CS,  INPUT);
  pinMode(PIN_DC,  INPUT);
}

// ---- Two-line render: HH.MM.SS on top, NN.NN% below -----------------------
static void paintLine(uint8_t row[DISP_W_BYTES], uint8_t lx,
                      const uint8_t *const *glyphs, uint8_t count,
                      uint8_t x0, uint8_t y0) {
  if (lx < x0 || lx >= x0 + count * FONT_W) return;
  uint8_t rel = lx - x0;
  uint8_t g = rel / FONT_W;
  uint8_t gx = rel % FONT_W;
  uint8_t gx_byte = gx >> 3;
  uint8_t gx_shift = 7 - (gx & 7);
  const uint8_t *glyph = glyphs[g];

  for (uint8_t gy = 0; gy < FONT_H; gy++) {
    uint8_t gb = pgm_read_byte(glyph + (uint16_t)gy * FONT_W_BYTES + gx_byte);
    if ((gb >> gx_shift) & 1) {
      uint8_t px = DISP_W - 1 - (y0 + gy);
      row[px >> 3] &= ~(uint8_t)(0x80 >> (px & 7));
    }
  }
}

static void panelDraw(uint8_t hh, uint8_t mm, uint8_t ss, uint16_t pct) {
  uint8_t pw = pct / 100, pf = pct % 100;
  const uint8_t *timeGlyphs[TIME_COUNT] = {
    (const uint8_t *)pgm_read_ptr(&FONT_DIGIT[hh / 10]),
    (const uint8_t *)pgm_read_ptr(&FONT_DIGIT[hh % 10]),
    FONT_DOT,
    (const uint8_t *)pgm_read_ptr(&FONT_DIGIT[mm / 10]),
    (const uint8_t *)pgm_read_ptr(&FONT_DIGIT[mm % 10]),
    FONT_DOT,
    (const uint8_t *)pgm_read_ptr(&FONT_DIGIT[ss / 10]),
    (const uint8_t *)pgm_read_ptr(&FONT_DIGIT[ss % 10]),
  };
  const uint8_t *pctGlyphs[PCT_COUNT] = {
    (const uint8_t *)pgm_read_ptr(&FONT_DIGIT[pw / 10]),
    (const uint8_t *)pgm_read_ptr(&FONT_DIGIT[pw % 10]),
    FONT_DOT,
    (const uint8_t *)pgm_read_ptr(&FONT_DIGIT[pf / 10]),
    (const uint8_t *)pgm_read_ptr(&FONT_DIGIT[pf % 10]),
    FONT_PERCENT,
  };

  for (uint8_t pass = 0; pass < 2; pass++) {
    uint8_t ramCmd = pass ? 0x26 : 0x24;

    panelCmd(0x4E); panelData(0x00);
    panelCmd(0x4F); panelData(0xC7); panelData(0x00);

    PORTB &= ~M_DC; PORTB &= ~M_CS;
    spiByte(ramCmd);
    PORTB |= M_DC;

    uint8_t row[DISP_W_BYTES];
    for (int16_t py = DISP_H - 1; py >= 0; py--) {
      for (uint8_t i = 0; i < DISP_W_BYTES; i++) row[i] = 0xFF;

      uint8_t lx = (uint8_t)py;
      paintLine(row, lx, timeGlyphs, TIME_COUNT, TIME_X0, TIME_Y0);
      paintLine(row, lx, pctGlyphs,  PCT_COUNT,  PCT_X0,  PCT_Y0);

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
  // SDA = pin 5 (overloaded with DIN), SCL = pin 7 (overloaded with CS).
  USICR = 0;
  pinMode(PIN_DIN, INPUT);
  pinMode(PIN_CS,  INPUT);
  return now;
}

// ---- Button ---------------------------------------------------------------
ISR(PCINT0_vect) {
  // Active-low button on physical pin 2.
  if ((PINB & _BV(PB3)) == 0) hardRefreshRequested = true;
}

static void setupButton() {
  pinMode(PIN_BTN, INPUT_PULLUP);
  GIMSK |= _BV(PCIE);
  PCMSK |= _BV(PCINT3);   // unmask physical pin 2
  sei();
}

// ---- Main -----------------------------------------------------------------
static void redraw(const DateTime &now) {
  bool hard = hardRefreshRequested;
  hardRefreshRequested = false;
  uint16_t pct = fractionLived(now);
  panelInit();
  panelDraw(now.hour(), now.minute(), now.second(), pct);
  panelRefresh(hard);
  panelDeepSleep();
}

void setup() {
  ADCSRA &= ~_BV(ADEN);

  setupButton();

  DateTime now = readRtc();
  redraw(now);
}

void loop() {
  // Poll the button so a press during the delay is caught immediately.
  for (uint16_t i = 0; i < 300 && !hardRefreshRequested; i++) {
    if (digitalRead(PIN_BTN) == LOW) hardRefreshRequested = true;
    delay(10);
  }
  DateTime now = readRtc();
  redraw(now);
}
