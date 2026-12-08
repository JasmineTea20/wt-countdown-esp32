# WT-Countdown (ESP32)

战雷（War Thunder）空战轮次倒计时器 —— ESP32 + 1.8" ST7735S TFT（128x160 横屏）+ 板载 4 键。

到点整屏反色闪 3 下提醒，无需盯屏幕；轮次/出击数随手按出来，手机连上它的热点还能当遥控器。

## 功能

- 倒计时 1–60 分钟可调，绿色运行 / 白色暂停 / 剩余 60s 内变红
- `ROUND`：到点自动 +1 并重新开始下一轮
- `SORTIE`：出击次数 +1，轮次归 1
- 到点提示：整屏反色闪 3 下（只翻显存，不重画，不闪屏）
- 背光开关（关灯用）
- NVS 断电记忆：时长 / 剩余 / 轮次 / 出击数，上电恢复（运行中恢复为暂停）
- WiFi AP + 自带网页控制台：`WT-Countdown` → http://192.168.4.1

## 硬件

ESP32-WROOM-32D + 1.8" ST7735S（BLACKTAB）+ 4 个轻触按键。

| TFT | ESP32 |
|---|---|
| SCL | GPIO18 |
| SDA | GPIO23 |
| CS  | GPIO5 |
| DC  | GPIO2 |
| RST | GPIO4 |
| BLK | GPIO13 |

按键接 GPIO → GND（内部上拉，按下为低电平）：

| 按键 | GPIO | 短按 | 长按 2s |
|---|---|---|---|
| K1 | 33 | 开始 / 暂停 | — |
| K2 | 25 | 重置计时 | — |
| K3 | 26 | 出击 +1 | — |
| K4 | 27 | 背光开关 | 重置全部 |
| BOOT | 0 | 开始 / 暂停 | 重置计时 |

## 编译 / 上传

需要 [PlatformIO](https://platformio.org/)。`platformio.ini` 里有 `upload_port = COM13`，按自己的串口改。

```bash
pio run                    # 编译正式固件
pio run -t upload          # 上传
pio device monitor         # 串口日志 115200
pio run -e selftest -t upload   # 彩屏/按键自检固件
```

## 网页控制

板子上电后开热点 `WT-Countdown`（无密码），手机连上访问 http://192.168.4.1 ：

- Start / Pause、Reset Timer、Sortie +1、Reset All
- 时长下拉框（1–60 min）
- 页面每秒轮询 `/state`，显示当前时间、轮次、出击数

接口：`GET /api?action=toggle|reset|sortie|clear|dur&v=<分钟>`，`GET /state` 返回 JSON。
mDNS 名：`wt-countdown.local`。

## 目录

```
src/main.cpp           主固件
src/tft_selftest.cpp   屏幕/按键自检（env: selftest）
platformio.ini         两个环境：esp32dev / selftest
backup/                早期 OLED 版源码备份
```
