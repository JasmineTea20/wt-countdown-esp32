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
| K1 | 26 | 开始 / 暂停 | — |
| K2 | 25 | 重置计时 | — |
| K3 | 33 | 出击 +1 | — |
| K4 | 27 | 背光开关 | 重置全部 |
| BOOT | 0 | 开始 / 暂停 | 重置计时 |

> 屏上 K1/K3 的丝印与实际功能是反的，表中 GPIO 已按实测对调。

### 4×4 触摸键盘（VK36N16I，I2C 0x65）

| 键盘 | 扩展板 |
|---|---|
| VCC / GND | 3V3 / GND（扩展板 4 针组 `GND VCC D21 D22`） |
| SDA / SCL | GPIO21 / GPIO22 |
| INT | 不接（轮询） |

协议：`Wire.requestFrom(0x65, 2)` 读 2 字节小端位图。位图→物理键（实测）：bit0..15 = `0 8 5 2 # 9 6 3 A B C D 1 4 7 *`。

| 键 | 功能 |
|---|---|
| A / B / C | 开始暂停 / 重置计时 / 出击+1 |
| D | 背光开关（松手生效），长按 2s 重置所有 |
| 数字 + `#` | 设分钟数（`1` `5` `#` = 15 分钟） |
| `*` | 取消输入 |

固件对触摸芯片做了基线屏蔽（开机常亮位、连续按住 >15s 的位自动屏蔽，读回 0 解除）。**键盘要平放在绝缘桌面上，别手持，上电时别碰**——否则校准歪、幽灵键。

完整按键说明见 `按键指南.html`（可打印）。

## 中文界面

屏幕文字用 `U8g2_for_Adafruit_GFX` + 文泉驿 16px 字库（`u8g2_font_wqy16_t_gb2312`，约 300KB Flash）。PlatformIO 仓库里没有这个桥接库，源码已 vendored 到 `lib/U8g2_for_Adafruit_GFX/`：

- PlatformIO 版 U8g2 没有 `u8g2_fonts.h`，`lib/.../src/u8g2_fonts.h` 是自己写的 shim：只声明用到的两个字体 + 补 `U8X8_NOINLINE` / `u8x8_pgm_read` 宏
- `U8g2_for_Adafruit_GFX.h` 里的全字体 extern 列表已裁掉（依赖 `U8G2_FONT_SECTION`），只留 wqy16/wqy12
- 不能 include U8g2 的 `clib/u8g2.h`：它的 `_u8g2_font_info_t` / `_u8g2_font_decode_t` 与本库不兼容（fg_color 宽度等不同），会重定义报错

## 编译 / 上传

需要 [PlatformIO](https://platformio.org/)。`platformio.ini` 里有 `upload_port = COM13`，按自己的串口改。

```bash
pio run                    # 编译正式固件
pio run -t upload          # 上传
pio device monitor         # 串口日志 115200
pio run -e selftest -t upload   # 彩屏/按键自检固件
pio run -e i2cscan -t upload    # I2C 扫描（找键盘地址），结果显示在彩屏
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
src/i2c_scan.cpp       I2C 扫描自检（env: i2cscan）
lib/U8g2_for_Adafruit_GFX/  中文字体桥接库（vendored，见「中文界面」）
platformio.ini         三个环境：esp32dev / selftest / i2cscan
backup/                早期 OLED 版源码备份
按键指南.html          可打印的按键说明
```
