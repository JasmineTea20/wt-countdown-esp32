// WT Round Countdown —— 战雷轮次计时器
// 硬件：ESP32-WROOM-32D + 1.8" ST7735S TFT 128x160（横屏）+ 板载 4 键
//   TFT: SCL=18 SDA=23 CS=5 DC=2 RST=4 BLK=13（tab=BLACKTAB，自检确认）
//   按键（按下拉低）：K1=33 开始/暂停  K2=25 重置计时  K3=26 出击+1  K4=27 背光开关（长按 2s = 重置所有）
//   BOOT(GPIO0)：短按 开始/暂停，长按 2s 重置计时（备份用）
// 控制：手机连热点 WT-Countdown -> http://192.168.4.1
// 到点：整屏反色闪 3 下；断电记忆 NVS（运行中恢复为暂停）

#include <Arduino.h>
#include <esp_system.h>
#include <Wire.h>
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
// 实测屏上 K1 与 K3 的丝印和功能是反的（K1 位=out+1，K3 位=开始/暂停），软件对调
static const uint8_t KEY_PINS[KEY_N] = {26, 25, 33, 27, PIN_BOOT};
static uint32_t keyDownAt[KEY_N] = {0};
static bool     keyDown[KEY_N]   = {false};
static bool     keyLongFired[KEY_N] = {false};

static void toggle();
static void resetTimer();
static void newSortie();
static void resetAll();
static void showToast(const char* s);

static void onShort(int k) {
    switch (k) {
        case K1: case KBOOT: toggle();        break;
        case K2:             resetTimer();    break;
        case K3:             newSortie();     break;
        case K4:             backlight = !backlight; digitalWrite(PIN_BLK, backlight);
                             showToast(backlight ? "BACKLIGHT ON" : "BACKLIGHT OFF");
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

// ---------- 4x4 触摸键盘（VK36N16I，I2C 0x65）----------
// 协议：从 0x65 读 2 字节 = 16 位按键位图，bit0..15 = 1 2 3 4 5 6 7 8 9 0 * # A B C D
// 键位：A 开始/暂停  B 重置计时  C 出击+1  D 短按背光/长按 2s 重置所有
//       数字 + # = 设分钟数（1~60），* 取消；输入中 5 秒无操作自动取消
#define KP_ADDR   0x65
// 实测位图→物理键（用户按键核对得出；README 里的库映射和这块板不一致）：
//  bit:  0    1    2    3    4    5    6    7    8    9    10   11   12   13   14   15
//  key:  0    8    5    2    #    9    6    3    A    B    C    D    1    4    7    *
//  物理布局 1 2 3 A / 4 5 6 B / 7 8 9 C / * 0 # D；4 7 C 0 # 五键是按规律外推的，待验证
static const char KP_CHARS[17] = "0852#963ABCD147*";
#define KP_BIT(c) ((uint16_t)1 << (strchr(KP_CHARS, (c)) - KP_CHARS))

static uint16_t kpRaw = 0, kpStable = 0;
static uint16_t kpMask = 0;                 // 卡死位屏蔽
static uint32_t kpSetAt = 0;                // 当前稳定位图的形成时间（卡死检测用）
static uint32_t kpLastPoll = 0;
static uint32_t dDownAt = 0;
static bool     dLongFired = false;
static int      entryVal  = -1;          // -1 = 没在输入
static uint32_t entryAt   = 0;
static bool     hasKeypad = false;

static void setDuration(uint32_t mins);

// 屏幕顶部 1.2 秒的小提示（动作反馈：暂停时按 B 画面本来不会变，看着像没反应）
static const char* toastText = nullptr;
static uint32_t toastUntil  = 0;
static uint32_t toastSeq    = 0;
static void showToast(const char* s) { toastText = s; toastUntil = millis() + 1200; toastSeq++; }
static bool toastOn() { return toastText && (int32_t)(millis() - toastUntil) < 0; }

static void onPadKey(char c) {
    Serial.printf("[pad] %c\n", c);
    if (c >= '0' && c <= '9') {
        if (entryVal < 0) entryVal = 0;
        if (entryVal < 10) {                       // 最多两位
            entryVal = entryVal * 10 + (c - '0');
            if (entryVal > 60) entryVal = 60;
        } else {
            entryVal = c - '0';                    // 第三位：重新开始
        }
        entryAt = millis();
        return;
    }
    if (c == '#') { if (entryVal >= 1) setDuration(entryVal); else showToast("NOTHING TO SET"); entryVal = -1; return; }
    if (c == '*') { showToast(entryVal >= 0 ? "CANCELLED" : "NOTHING TO CANCEL"); entryVal = -1; return; }
    switch (c) {
        case 'A': toggle();     break;
        case 'B': resetTimer(); break;
        case 'C': newSortie();  break;
        case 'D': backlight = !backlight; digitalWrite(PIN_BLK, backlight);
                  showToast(backlight ? "BACKLIGHT ON" : "BACKLIGHT OFF");
                  Serial.printf("backlight %s\n", backlight ? "ON" : "OFF"); break;
    }
}

// 读原始位图；失败返回 -1
static int32_t kpRead() {
    Wire.requestFrom((uint8_t)KP_ADDR, (uint8_t)2);
    if (Wire.available() != 2) return -1;
    uint8_t lo = Wire.read(), hi = Wire.read();
    return (int32_t)(lo | (hi << 8));
}

// 开机基线：连读 3 次都为 1 的位视为「卡死位」屏蔽掉（实测重启后 idle 会变成 0x4200，
// 7 和 B 两位常亮；可能是触摸芯片重新校准/键盘贴着导体）
static void keypadBaseline() {
    if (!hasKeypad) return;
    delay(150);
    uint16_t m = 0xFFFF;
    for (int i = 0; i < 3; i++) {
        int32_t r = kpRead();
        if (r < 0) { m = 0; break; }
        m &= (uint16_t)r;
        delay(20);
    }
    kpMask = m;
    kpStable = 0; kpRaw = 0;
    Serial.printf("keypad baseline: idle mask=0x%04X\n", kpMask);
}

static void keypadPoll() {
    if (!hasKeypad) return;
    uint32_t now = millis();
    if (now - kpLastPoll < 20) return;
    kpLastPoll = now;

    int32_t r = kpRead();
    if (r < 0) return;                            // 读失败：保持上次状态
    uint16_t rawAll = (uint16_t)r;
    if (kpMask & ~rawAll) {                       // 被屏蔽的位读回 0 → 卡死解除
        Serial.printf("[pad] unmask 0x%04X\n", kpMask & ~rawAll);
        kpMask &= rawAll;
    }
    uint16_t v = rawAll & ~kpMask;
    if (v != kpRaw) { kpRaw = v; return; }        // 去抖：连续两次读到相同才算数
    if (v != kpStable) {
        uint16_t rise = v & ~kpStable;
        kpStable = v;
        Serial.printf("[pad] raw=0x%04X rise=0x%04X\n", rawAll, rise);
        for (int i = 0; i < 16; i++) if (rise & (1u << i)) onPadKey(KP_CHARS[i]);
        if (rise & KP_BIT('D')) { dDownAt = now; dLongFired = false; }
        kpSetAt = now;
    }
    // 运行中某位连续按住 >15s 也当卡死屏蔽（长按最长 2s，不可能真按 15s）
    if (kpStable && now - kpSetAt > 15000) {
        Serial.printf("[pad] stuck mask 0x%04X\n", kpStable);
        kpMask |= kpStable;
        kpStable = 0; kpRaw = 0; dLongFired = false;
    }
    // D 长按 2s = 重置所有
    if ((kpStable & KP_BIT('D')) && !dLongFired && now - dDownAt >= 2000) {
        dLongFired = true;
        Serial.println("[pad] D long");
        resetAll();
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
    showToast(running ? "STARTED" : "PAUSED");
}

static void resetTimer() {
    remaining = duration;
    if (running) deadline = millis() + duration * 1000UL;
    save();
    Serial.println("reset timer");
    showToast("TIMER RESET");
}

static void newSortie() {
    sorties++; roundNo = 1; running = false;
    remaining = duration; sortieCounted = true;
    save();
    Serial.printf("new sortie -> %lu\n", (unsigned long)sorties);
    showToast("SORTIE +1");
}

static void resetAll() {
    sorties = 0; roundNo = 1; running = false;
    remaining = duration; sortieCounted = false;
    save();
    Serial.println("reset all");
    showToast("ALL RESET");
}

static void setDuration(uint32_t mins) {
    if (mins < 1 || mins > 60) return;
    duration = mins * 60;
    if (!running) remaining = duration;   // 运行中：本轮走完，下一轮用新时长
    save();
    Serial.printf("duration -> %lu min\n", (unsigned long)mins);
    static char msg[20];
    snprintf(msg, sizeof msg, "%lu MIN SET", (unsigned long)mins);
    showToast(msg);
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
    // 非正常复位（掉电/崩溃/看门狗）直接显示在开机画面上，不用看串口
    int rr = (int)esp_reset_reason();
    if (rr != ESP_RST_POWERON && rr != ESP_RST_EXT) {
        tft.setTextColor(COL_URGENT);
        tft.setCursor(6, 88);
        tft.print("RESET: ");
        tft.print(rr == ESP_RST_BROWNOUT ? "BROWNOUT" : rr == ESP_RST_PANIC ? "PANIC" :
                  rr == ESP_RST_WDT ? "WDT" : rr == ESP_RST_TASK_WDT ? "TASK WDT" :
                  rr == ESP_RST_INT_WDT ? "INT WDT" : rr == ESP_RST_SW ? "SW" : "OTHER");
        tft.print(" ("); tft.print(rr); tft.print(")");
    }
    tft.setTextColor(COL_RUN);
    tft.setCursor(6, 114);  tft.print("http://"); tft.print(ipStr);
}

static uint16_t textW(const char* s) {
    int16_t x1, y1; uint16_t w, h;
    tft.getTextBounds(s, 0, 0, &x1, &y1, &w, &h);
    return w;
}

// 只在内容变化时重画：秒变 → 只清重画时间区；状态变 → 整屏重画。
// 之前每 100ms 整屏清黑重画导致肉眼可见闪烁。
static uint32_t lastSec   = 0xFFFFFFFF;
static uint64_t lastState = 0xFFFFFFFFFFFFFFFFull;
static bool     invNow    = false;

static void drawTime(uint32_t rem, uint16_t col) {
    tft.fillRect(0, 0, 160, 58, COL_BG);
    char t[12];
    if (entryVal >= 0) {                           // 键盘输入分钟数中
        tft.setFont(&FreeSans9pt7b);
        tft.setTextColor(COL_DIM);
        tft.setCursor(6, 12); tft.print("SET MIN  #=OK  *=CANCEL");
        snprintf(t, sizeof t, "%d_", entryVal);
        tft.setFont(&FreeSansBold24pt7b);
        tft.setTextColor(ST77XX_CYAN);
        tft.setCursor((160 - (int)textW(t)) / 2, 42);
        tft.print(t);
        return;
    }
    if (toastOn()) {                               // 顶部小提示
        tft.setFont(&FreeSans9pt7b);
        tft.setTextColor(ST77XX_CYAN);
        tft.setCursor((160 - (int)textW(toastText)) / 2, 12);
        tft.print(toastText);
    }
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
    if (lastState == 0) { lastState = 0xFFFFFFFFFFFFFFFFull; lastSec = 0xFFFFFFFF; }   // 开机画面结束 → 强制整屏重画

    uint32_t rem = remainNow();
    bool urgent = running && rem <= 60;
    uint16_t col = running ? COL_RUN : COL_IDLE;
    if (urgent) col = COL_URGENT;
    uint64_t state = (running ? 1u : 0u) | (urgent ? 2u : 0u)
                   | ((uint64_t)(roundNo & 0x3FF) << 2) | ((uint64_t)(sorties & 0x3FF) << 12)
                   | ((uint64_t)(toastOn() ? 1 : 0) << 22) | ((uint64_t)(toastSeq & 0x3F) << 23)
                   | ((uint64_t)(entryVal + 1) << 29);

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
    Serial.printf("reset reason: %d  (1=power-on 2=EN/reset 3=sw 4=PANIC 5=int wdt 6=task wdt 7=wdt 9=BROWNOUT 15=lockup)\n",
                  (int)esp_reset_reason());

    pinMode(PIN_BLK, OUTPUT);
    digitalWrite(PIN_BLK, HIGH);
    for (int k = 0; k < KEY_N; k++) pinMode(KEY_PINS[k], INPUT_PULLUP);
    Serial.print("keys idle (K1 K2 K3 K4 BOOT):");
    for (int k = 0; k < KEY_N; k++) Serial.printf(" %d", digitalRead(KEY_PINS[k]));
    Serial.println();

    // 4x4 触摸键盘
    Wire.begin(21, 22);
    Wire.setClock(100000);
    Wire.setTimeOut(20);          // ms，I2C 卡死别拖住 loop
    Wire.beginTransmission(KP_ADDR);
    hasKeypad = (Wire.endTransmission() == 0);
    Serial.printf("keypad 0x%02X: %s\n", KP_ADDR, hasKeypad ? "OK" : "NOT FOUND (pad disabled)");
    keypadBaseline();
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
    keypadPoll();
    if (entryVal >= 0 && millis() - entryAt > 5000) { entryVal = -1; Serial.println("entry timeout"); }

    uint32_t now = millis();
    if (running && (int32_t)(now - deadline) >= 0) roundEnd();
    if (running && now - lastSave >= 60000) { lastSave = now; save(); }
    if (now - lastDraw >= 100) { lastDraw = now; draw(); }
}
