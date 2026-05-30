// DS3231 module bring-up / time setter for Arduino UNO R3.
//
// On every upload this sets the RTC to the sketch's compile time, then
// prints the current time + temperature every second. The DS3231 keeps
// its time on its own backup coin cell, so you can move the module to
// the ATtiny85 watch afterward without losing the clock.
//
// Wiring (DS3231 module pin -> UNO pin):
//   VCC -> 5V   (or 3.3V; module's onboard regulator is tolerant)
//   GND -> GND
//   SDA -> A4   (UNO's hardware I2C SDA)
//   SCL -> A5   (UNO's hardware I2C SCL)
//   SQW -> not connected
//   32K -> not connected
//
// Open the Serial Monitor at 9600 baud after upload to verify.

#include <Wire.h>
#include <RTClib.h>

RTC_DS3231 rtc;

void setup() {
  Serial.begin(9600);
  while (!Serial) {}

  Wire.begin();
  Wire.beginTransmission(0x68);
  if (Wire.endTransmission() != 0) {
    Serial.println("DS3231 not found at 0x68 — check wiring.");
    while (1) {}
  }
  Serial.println("DS3231 detected at 0x68.");

  if (!rtc.begin()) {
    Serial.println("rtc.begin() failed.");
    while (1) {}
  }

  // TEMP: unconditional set — revert after one upload
  Serial.println("Forcing RTC to sketch compile time.");
  rtc.adjust(DateTime(F(__DATE__), F(__TIME__)));
}

void loop() {
  DateTime now = rtc.now();

  char buf[32];
  snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d",
           now.year(), now.month(), now.day(),
           now.hour(), now.minute(), now.second());
  Serial.print(buf);
  Serial.print("  temp=");
  Serial.print(rtc.getTemperature());
  Serial.println(" C");

  delay(1000);
}
