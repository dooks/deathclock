// Basic draw test for Waveshare 1.54" e-Paper (200x200) on Arduino UNO R3.
//
// Library: GxEPD2 by Jean-Marc Zingg  (install via Library Manager)
//          Also installs Adafruit GFX as a dependency.
//
// Wiring (Waveshare module pin -> UNO pin):
//   VCC  -> 3.3V
//   GND  -> GND
//   DIN  -> 11 (MOSI)
//   CLK  -> 13 (SCK)
//   CS   -> 10
//   DC   -> 9
//   RST  -> 8
//   BUSY -> 7

#include <GxEPD2_BW.h>
#include <Fonts/FreeMonoBold9pt7b.h>

// GDEH0154D67 is the controller in current 1.54" V2 panels.
// If you have the older V1 panel, swap for GxEPD2_154 (no _D67).
// Page height of 40 -> 200*40/8 = 1000 byte buffer, fits in UNO's 2 KB SRAM.
// The library redraws the scene once per page (5 passes here).
GxEPD2_BW<GxEPD2_154_D67, 40> display(
  GxEPD2_154_D67(/*CS=*/ 10, /*DC=*/ 9, /*RST=*/ 8, /*BUSY=*/ 7)
);

void setup() {
  display.init(115200);
  display.setRotation(1);
  display.setFont(&FreeMonoBold9pt7b);
  display.setTextColor(GxEPD_BLACK);

  display.setFullWindow();
  display.firstPage();
  do {
    display.fillScreen(GxEPD_WHITE);

    display.drawRect(4, 4, display.width() - 8, display.height() - 8, GxEPD_BLACK);

    display.setCursor(20, 40);
    display.print("Hello,");
    display.setCursor(20, 70);
    display.print("e-Paper!");

    display.fillRect(20, 90, 60, 30, GxEPD_BLACK);
    display.drawCircle(140, 105, 25, GxEPD_BLACK);
  } while (display.nextPage());

  display.hibernate();
}

void loop() {}
