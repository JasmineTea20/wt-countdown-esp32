// 键盘到货自检（env: i2cscan）：每 2 秒扫一次 I2C 总线，结果同时打串口和彩屏
// 期待：0x34 → TCA8418（常见 4x4 I2C 键盘芯片）；其他地址也能看到，按实际值选库
#include <Arduino.h>
#include <Wire.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7735.h>
#include <Fonts/FreeSans12pt7b.h>
#include <Fonts/FreeSans9pt7b.h>

Adafruit_ST7735 tft(5, 2, 4);
static const uint8_t KEY_PINS[4] = {33, 25, 26, 27};
#define PIN_INT 19

void setup() {
    Serial.begin(115200);
    delay(300);
    Serial.println("\n=== I2C scan for keypad ===");
    pinMode(13, OUTPUT); digitalWrite(13, HIGH);
    for (int i = 0; i < 4; i++) pinMode(KEY_PINS[i], INPUT_PULLUP);
    pinMode(PIN_INT, INPUT_PULLUP);
    Wire.begin(21, 22);           // SDA=21 SCL=22
    Wire.setClock(100000);
    tft.initR(INITR_BLACKTAB);
    tft.setSPISpeed(32000000);
    tft.setRotation(1);
    tft.fillScreen(ST77XX_BLACK);
}

void loop() {
    uint8_t found[8]; int n = 0;
    for (uint8_t a = 1; a < 127 && n < 8; a++) {
        Wire.beginTransmission(a);
        if (Wire.endTransmission() == 0) found[n++] = a;
    }
    Serial.print("I2C:");
    for (int i = 0; i < n; i++) Serial.printf(" 0x%02X", found[i]);
    Serial.printf("  (%d device%s)\n", n, n == 1 ? "" : "s");

    tft.fillScreen(ST77XX_BLACK);
    tft.setFont(&FreeSans12pt7b);
    tft.setTextColor(ST77XX_WHITE);
    tft.setCursor(6, 24); tft.print("I2C scan");
    tft.setFont(&FreeSans9pt7b);
    tft.setTextColor(ST77XX_GREEN);
    tft.setCursor(6, 46);
    if (n == 0) { tft.setTextColor(ST77XX_RED); tft.print("NO DEVICE  (check VCC/GND/SDA/SCL)"); }
    for (int i = 0; i < n; i++) {
        tft.setCursor(6, 46 + i * 18);
        tft.printf("0x%02X %s", found[i], found[i] == 0x34 ? " (TCA8418)" : "");
    }
    tft.setTextColor(0x7BEF);
    tft.setCursor(6, 118);
    tft.printf("K:%d%d%d%d INT:%d", digitalRead(KEY_PINS[0]), digitalRead(KEY_PINS[1]),
               digitalRead(KEY_PINS[2]), digitalRead(KEY_PINS[3]), digitalRead(PIN_INT));
    delay(2000);
}
