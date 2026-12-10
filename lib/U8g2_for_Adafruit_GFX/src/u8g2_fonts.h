// PlatformIO 的 U8g2 不提供 u8g2_fonts.h（字体 extern 都在 clib/u8g2.h 里，
// 而那个头文件里的 struct 定义和本库重复）。所以这里只声明本工程用到的字体。
#ifndef U8G2_FONTS_H
#define U8G2_FONTS_H
#include <stdint.h>

/* PlatformIO 的 U8g2 没有 u8g2_fonts.h；它的 clib/u8g2.h 里 struct 定义和本库不兼容
   （fg_color 宽度/addition 字段不同），所以不能 include 它。这里补本库需要的两个宏。 */
#ifndef U8X8_NOINLINE
#define U8X8_NOINLINE __attribute__((noinline))
#endif
#ifndef u8x8_pgm_read
#define u8x8_pgm_read(adr) (*(const uint8_t *)(adr))   /* ESP32 flash 直接映射 */
#endif

extern const uint8_t u8g2_font_wqy16_t_gb2312[];
extern const uint8_t u8g2_font_wqy12_t_gb2312[];

#endif
