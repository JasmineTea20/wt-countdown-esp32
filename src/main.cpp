// WT Round Countdown —— 战雷轮次计时器
// 硬件：ESP32-WROOM-32D + 1.8" ST7735S TFT 128x160（横屏）+ 板载 4 键
//   TFT: SCL=18 SDA=23 CS=5 DC=2 RST=4 BLK=13（tab=BLACKTAB，自检确认）
//   按键（按下拉低）：K1=33 开始/暂停  K2=25 重置计时  K3=26 出击+1  K4=27 背光开关（长按 2s = 重置所有）
//   BOOT(GPIO0)：短按 开始/暂停，长按 2s 重置计时（备份用）
// 控制：手机连热点 WT-Countdown -> http://192.168.4.1
// 到点：整屏反色闪 3 下；断电记忆 NVS（运行中恢复为暂停）

#include <Arduino.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7735.h>
#include <Fonts/FreeSansBold24pt7b.h>
#include <Fonts/FreeSans12pt7b.h>
#include <Fonts/FreeSans9pt7b.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>

#define PIN_CS   5
#define PIN_DC   2
#define PIN_RST  4
#define PIN_BLK  13
#define PIN_BOOT 0

#define AP_SSID  "WT-Countdown"

Adafruit_ST7735 tft(PIN_CS, PIN_DC, PIN_RST);
WebServer server(80);
Preferences prefs;

// ---------- 状态 ----------
uint32_t duration  = 900;
uint32_t remaining = 900;
bool     running   = false;
uint32_t deadline  = 0;
uint32_t roundNo   = 1;
uint32_t sorties   = 0;
bool     sortieCounted = false;

char     ipStr[16] = "192.168.4.1";
bool     backlight = true;
uint32_t bootScreenUntil = 0;
uint32_t flashUntil  = 0;
uint32_t lastSave    = 0;
uint32_t lastDraw    = 0;

// ---------- 按键 ----------
enum KeyId { K1 = 0, K2, K3, K4, KBOOT, KEY_N };
static const uint8_t KEY_PINS[KEY_N] = {33, 25, 26, 27, PIN_BOOT};
static uint32_t keyDownAt[KEY_N] = {0};
static bool     keyDown[KEY_N]   = {false};
static bool     keyLongFired[KEY_N] = {false};

static void toggle();
static void resetTimer();
static void newSortie();
static void resetAll();

static void onShort(int k) {
    switch (k) {
        case K1: case KBOOT: toggle();        break;
        case K2:             resetTimer();    break;
        case K3:             newSortie();     break;
        case K4:             backlight = !backlight; digitalWrite(PIN_BLK, backlight);
                             Serial.printf("backlight %s\n", backlight ? "ON" : "OFF"); break;
    }
}
static void onLong(int k) {
    switch (k) {
        case KBOOT: resetTimer(); break;
        case K4:    resetAll();   break;
        default: break;
    }
}

static void handleKeys() {
    uint32_t now = millis();
    for (int k = 0; k < KEY_N; k++) {
        bool pressed = digitalRead(KEY_PINS[k]) == LOW;
        if (pressed && !keyDown[k]) { keyDown[k] = true; keyDownAt[k] = now; keyLongFired[k] = false; }
        if (pressed && keyDown[k] && !keyLongFired[k] && now - keyDownAt[k] >= 2000) {
            keyLongFired[k] = true;
            Serial.printf("[key] %d long\n", k);
            onLong(k);
        }
        if (!pressed && keyDown[k]) {
            keyDown[k] = false;
            if (!keyLongFired[k] && now - keyDownAt[k] >= 30) {
                Serial.printf("[key] %d short\n", k);
                onShort(k);
            }
        }
    }
}

// ---------- 网页 ----------
static const char INDEX_HTML[] PROGMEM = R"HTML(<!DOCTYPE html><html><head><meta charset=utf-8>
<meta name=viewport content="width=device-width,initial-scale=1"><title>WT Countdown</title>
<style>
body{background:#0b0d12;color:#dfe5ee;font-family:system-ui,sans-serif;text-align:center;margin:0;padding:16px}
#t{font-size:64px;font-weight:700;color:#ff3b30;margin:12px 0 4px;font-variant-numeric:tabular-nums}
#i{color:#8d95a3;font-size:14px;margin-bottom:20px}
.r{display:flex;gap:8px;margin:8px 0}
button,select{flex:1;background:#1f2431;color:#dfe5ee;border:0;border-radius:8px;padding:14px 0;font-size:16px}
button:active{background:#2d3543}
#go{background:#cf3a2e;color:#fff}
select{background:#12151b}
</style></head><body>
<div id=t>--:--</div><div id=i></div>
<div class=r><button id=go onclick="a('toggle')">Start</button></div>
<div class=r><button onclick="a('reset')">Reset Timer</button><button onclick="a('sortie')">Sortie +1</button></div>
<div class=r><button onclick="a('clear')">Reset All</button></div>
<div class=r><select id=d onchange="a('dur',this.value)"></select></div>
<script>
const $=id=>document.getElementById(id);
for(let i=1;i<=60;i++){let o=document.createElement('option');o.value=i;o.textContent=i+' min';$('d').appendChild(o)}
function p(s){$('t').textContent=s.t;$('i').textContent='Round '+s.round+' \u00b7 '+s.sorties+' sorties \u00b7 '+(s.running?'Running':'Paused');$('go').textContent=s.running?'Pause':'Start';$('d').value=s.dur}
async function a(k,v){try{let r=await fetch('/api?action='+k+(v?'&v='+v:''));p(await r.json())}catch(e){}}
setInterval(()=>a('state'),1000);
a('state');
</script></body></html>)HTML";

// ---------- 计时 ----------
static uint32_t remainNow() {
    if (!running) return remaining;
    uint32_t now = millis();
    if ((int32_t)(now - deadline) >= 0) return 0;
    return (deadline - now + 999) / 1000;
}

static void save() {
    prefs.putUInt("dur", duration);
    prefs.putUInt("rem", remainNow());
    prefs.putUInt("rnd", roundNo);
    prefs.putUInt("sor", sorties);
    prefs.putUChar("cnt", sortieCounted ? 1 : 0);
}

static void toggle() {
    if (running) {
        remaining = remainNow();
        running = false;
    } else {
        if (!sortieCounted) { sorties++; sortieCounted = true; }
        deadline = millis() + (remaining > 0 ? remaining : duration) * 1000UL;
        running = true;
        lastSave = millis();
    }
    save();
    Serial.printf("toggle -> %s\n", running ? "RUNNING" : "PAUSED");
}

static void resetTimer() {
    remaining = duration;
    if (running) deadline = millis() + duration * 1000UL;
    save();
    Serial.println("reset timer");
}

static void newSortie() {
    sorties++; roundNo = 1; running = false;
    remaining = duration; sortieCounted = true;
    save();
    Serial.printf("new sortie -> %lu\n", (unsigned long)sorties);
}

static void resetAll() {
    sorties = 0; roundNo = 1; running = false;
    remaining = duration; sortieCounted = false;
    save();
    Serial.println("reset all");
}

static void setDuration(uint32_t mins) {
    if (mins < 1 || mins > 60) return;
    duration = mins * 60;
    if (!running) remaining = duration;   // 运行中：本轮走完，下一轮用新时长
    save();
    Serial.printf("duration -> %lu min\n", (unsigned long)mins);
}

static void roundEnd() {
    roundNo++;
    deadline = millis() + duration * 1000UL;
    remaining = duration;
    flashUntil = millis() + 1200;
    save();
    Serial.printf("round end -> round %lu\n", (unsigned long)roundNo);
}

// ---------- 屏幕（横屏 160x128）----------
#define COL_BG     ST77XX_BLACK
#define COL_DIM    0x7BEF
#define COL_IDLE   ST77XX_WHITE
#define COL_RUN    ST77XX_GREEN
#define COL_URGENT ST77XX_RED
#define COL_TRACK  0x4208

static void drawBoot() {
    tft.fillScreen(COL_BG);
    tft.setFont(&FreeSans12pt7b);
    tft.setTextColor(COL_IDLE);
    tft.setCursor(18, 40);  tft.print("WT-Countdown");
    tft.setFont(&FreeSans9pt7b);
    tft.setTextColor(COL_DIM);
    tft.setCursor(6, 68);   tft.print("AP: "); tft.print(AP_SSID);
    tft.setTextColor(COL_RUN);
    tft.setCursor(6, 92);   tft.print("http://"); tft.print(ipStr);
}

static uint16_t textW(const char* s) {
    int16_t x1, y1; uint16_t w, h;
    tft.getTextBounds(s, 0, 0, &x1, &y1, &w, &h);
    return w;
}

// 只在内容变化时重画：秒变 → 只清重画时间区；状态变 → 整屏重画。
// 之前每 100ms 整屏清黑重画导致肉眼可见闪烁。
static uint32_t lastSec   = 0xFFFFFFFF;
static uint32_t lastState = 0xFFFFFFFF;
static bool     invNow    = false;

static void drawTime(uint32_t rem, uint16_t col) {
    tft.fillRect(0, 0, 160, 58, COL_BG);
    char t[8];
    snprintf(t, sizeof t, "%02lu:%02lu", (unsigned long)(rem / 60), (unsigned long)(rem % 60));
    tft.setFont(&FreeSansBold24pt7b);
    tft.setTextColor(col);
    tft.setCursor((160 - (int)textW(t)) / 2, 42);
    tft.print(t);

    // 进度条
    uint32_t frac = (duration > 0) ? (rem * 160UL) / duration : 0;
    if (frac > 160) frac = 160;
    tft.fillRect(0, 50, 160, 4, COL_TRACK);
    if (frac) tft.fillRect(0, 50, (int)frac, 4, col);
}

static void drawRows() {
    char l[24];
    tft.setFont(&FreeSans12pt7b);
    tft.setTextColor(COL_IDLE);
    snprintf(l, sizeof l, "ROUND %lu", (unsigned long)roundNo);
    tft.setCursor(6, 78);  tft.print(l);
    snprintf(l, sizeof l, "SORTIE %lu", (unsigned long)sorties);
    tft.setCursor(6, 100); tft.print(l);

    tft.setFont(&FreeSans9pt7b);
    tft.setTextColor(running ? COL_RUN : COL_DIM);
    tft.setCursor(6, 120); tft.print(running ? "RUNNING" : "PAUSED");
    // IP 用内置 5x7 字体：9pt 的 IP 宽约 95px 会和 RUNNING 叠在一起
    tft.setFont();
    tft.setTextSize(1);
    tft.setTextColor(COL_DIM);
    tft.setCursor(160 - 6 * (int)strlen(ipStr) - 6, 112); tft.print(ipStr);
}

static void draw() {
    uint32_t now = millis();
    if (now < bootScreenUntil) {
        if (lastState != 0) { drawBoot(); lastState = 0; lastSec = 0; invNow = false; tft.invertDisplay(false); }
        return;
    }
    if (lastState == 0) { lastState = 0xFFFFFFFF; lastSec = 0xFFFFFFFF; }   // 开机画面结束 → 强制整屏重画

    uint32_t rem = remainNow();
    bool urgent = running && rem <= 60;
    uint16_t col = running ? COL_RUN : COL_IDLE;
    if (urgent) col = COL_URGENT;
    uint32_t state = (running ? 1u : 0u) | (urgent ? 2u : 0u) | (roundNo << 2) | (sorties << 12);

    if (state != lastState) {
        lastState = state;
        lastSec = rem;
        invNow = false;
        tft.invertDisplay(false);
        tft.fillScreen(COL_BG);
        drawTime(rem, col);
        drawRows();
    } else if (rem != lastSec) {
        lastSec = rem;
        drawTime(rem, col);
    }

    // 到点闪烁：只翻显存，不重画
    bool flashing = flashUntil && (int32_t)(now - flashUntil) < 0 && ((now / 200) & 1);
    if (flashing != invNow) { invNow = flashing; tft.invertDisplay(flashing); }
}

// ---------- HTTP ----------
static void sendState() {
    uint32_t rem = remainNow();
    char t[8];
    snprintf(t, sizeof t, "%02lu:%02lu", (unsigned long)(rem / 60), (unsigned long)(rem % 60));
    char buf[128];
    snprintf(buf, sizeof buf,
             "{\"t\":\"%s\",\"running\":%s,\"round\":%lu,\"sorties\":%lu,\"dur\":%lu}",
             t, running ? "true" : "false",
             (unsigned long)roundNo, (unsigned long)sorties, (unsigned long)(duration / 60));
    server.send(200, "application/json", buf);
}

static void handleApi() {
    String act = server.arg("action");
    if      (act == "toggle") toggle();
    else if (act == "reset")  resetTimer();
    else if (act == "sortie") newSortie();
    else if (act == "clear")  resetAll();
    else if (act == "dur")    setDuration((uint32_t)server.arg("v").toInt());
    sendState();
}

// ---------- setup / loop ----------
void setup() {
    Serial.begin(115200);
    delay(300);
    Serial.println("\n=== WT Countdown (TFT) ===");

    pinMode(PIN_BLK, OUTPUT);
    digitalWrite(PIN_BLK, HIGH);
    for (int k = 0; k < KEY_N; k++) pinMode(KEY_PINS[k], INPUT_PULLUP);
    Serial.print("keys idle (K1 K2 K3 K4 BOOT):");
    for (int k = 0; k < KEY_N; k++) Serial.printf(" %d", digitalRead(KEY_PINS[k]));
    Serial.println();

    tft.initR(INITR_BLACKTAB);
    tft.setSPISpeed(32000000);
    tft.setRotation(1);            // 横屏 160x128，按键在下方
    tft.invertDisplay(false);
    tft.fillScreen(COL_BG);

    prefs.begin("wt", false);
    uint32_t d = prefs.getUInt("dur", 900);
    duration = (d >= 60 && d <= 3600) ? d : 900;
    remaining = prefs.getUInt("rem", duration);
    if (remaining > duration) remaining = duration;
    roundNo = prefs.getUInt("rnd", 1); if (roundNo == 0) roundNo = 1;
    sorties = prefs.getUInt("sor", 0);
    sortieCounted = prefs.getUChar("cnt", 0) != 0;
    Serial.printf("NVS: dur=%lus rem=%lus round=%lu sorties=%lu\n",
                  (unsigned long)duration, (unsigned long)remaining,
                  (unsigned long)roundNo, (unsigned long)sorties);

    WiFi.mode(WIFI_AP);
    WiFi.softAP(AP_SSID);
    IPAddress ip = WiFi.softAPIP();
    snprintf(ipStr, sizeof ipStr, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
    MDNS.begin("wt-countdown");
    Serial.printf("AP \"%s\"  http://%s\n", AP_SSID, ipStr);

    server.on("/", HTTP_GET, []() { server.send_P(200, "text/html", INDEX_HTML); });
    server.on("/state", HTTP_GET, sendState);
    server.on("/api", HTTP_GET, handleApi);
    server.onNotFound([]() { server.send(404, "text/plain", "not found"); });
    server.begin();

    bootScreenUntil = millis() + 6000;
    draw();
}

void loop() {
    server.handleClient();
    handleKeys();

    uint32_t now = millis();
    if (running && (int32_t)(now - deadline) >= 0) roundEnd();
    if (running && now - lastSave >= 60000) { lastSave = now; save(); }
    if (now - lastDraw >= 100) { lastDraw = now; draw(); }
}
