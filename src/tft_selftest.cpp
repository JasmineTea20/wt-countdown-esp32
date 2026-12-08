// 彩屏 + 4 键自检（env: selftest）
// 接线：SCL=18 SDA=23 CS=5 DC=2 RST=4 BLK=13；K1=33 K2=25 K3=26 K4=27
// 行为：每 3 秒轮换 BLACK/GREEN/RED tab 并画测试图；K1/K2/K3 锁定对应 tab，K4 切反色
// 判断：边框完整贴边、三色条顺序 红/绿/蓝、文字不错位 → 这个 tab 就是对的
#include <Arduino.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7735.h>

#define PIN_CS  5
#define PIN_DC  2
#define PIN_RST 4
#define PIN_BLK 13

static const uint8_t KEY_PINS[4] = {33, 25, 26, 27};   // K1 K2 K3 K4

Adafruit_ST7735 tft(PIN_CS, PIN_DC, PIN_RST);

static const uint8_t TABS[3] = {INITR_BLACKTAB, INITR_GREENTAB, INITR_REDTAB};
static const char*   TABNAME[3] = {"BLACK", "GREEN", "RED"};

static int  tab    = 0;
static bool locked = false;
static bool inv    = false;
static uint32_t lastSwitch = 0;
static bool keyWas[4] = {false, false, false, false};

static void showPattern() {
    tft.initR(TABS[tab]);
    tft.invertDisplay(inv);
    tft.setRotation(0);
    tft.fillScreen(ST77XX_BLACK);
    tft.drawRect(0, 0, 128, 160, ST77XX_WHITE);
    tft.drawRect(1, 1, 126, 158, ST77XX_WHITE);
    tft.fillRect(8, 8, 112, 24, ST77XX_RED);
    tft.fillRect(8, 36, 112, 24, ST77XX_GREEN);
    tft.fillRect(8, 64, 112, 24, ST77XX_BLUE);
    tft.setTextColor(ST77XX_WHITE);
    tft.setTextSize(2);
    tft.setCursor(8, 96);
    tft.print("TAB:");
    tft.println(TABNAME[tab]);
    tft.setTextSize(1);
    tft.setCursor(8, 120);
    tft.println(locked ? "LOCKED" : "K1 K2 K3 = pick");
    tft.setCursor(8, 132);
    tft.print("K4 = invert: ");
    tft.println(inv ? "ON" : "OFF");
    tft.setCursor(8, 146);
    tft.print("WT countdown selftest");
    Serial.printf("[screen] tab=%s invert=%d locked=%d\n", TABNAME[tab], inv, locked);
}

void setup() {
    Serial.begin(115200);
    delay(300);
    Serial.println("\n=== TFT selftest ===");
    Serial.println("pins: SCL=18 SDA=23 CS=5 DC=2 RST=4 BLK=13 | K1=33 K2=25 K3=26 K4=27");

    pinMode(PIN_BLK, OUTPUT);
    digitalWrite(PIN_BLK, HIGH);
    for (int i = 0; i < 4; i++) pinMode(KEY_PINS[i], INPUT_PULLUP);

    // 先把按键原始电平打出来：没按时应为 1（上拉），全 0 说明按键脚没上拉或接错
    Serial.print("keys idle (K1..K4):");
    for (int i = 0; i < 4; i++) Serial.printf(" %d", digitalRead(KEY_PINS[i]));
    Serial.println();

    showPattern();
    lastSwitch = millis();
}

void loop() {
    for (int i = 0; i < 4; i++) {
        bool now = digitalRead(KEY_PINS[i]) == LOW;
        if (now && !keyWas[i]) {
            Serial.printf("[key] K%d press\n", i + 1);
            if (i < 3) { tab = i; locked = true; showPattern(); }
            else       { inv = !inv; showPattern(); }
        }
        keyWas[i] = now;
    }
    if (!locked && millis() - lastSwitch >= 3000) {
        lastSwitch = millis();
        tab = (tab + 1) % 3;
        showPattern();
    }
}
