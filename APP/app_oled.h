#ifndef __APP_OLED_H
#define __APP_OLED_H

#include "stm32f4xx.h"

/* 0.96" OLED door-state panel (128x64, SSD1306 over software SPI):
 *   page 0      : fixed title
 *   pages 2..4  : 24 px Chinese big text - door state "closed"/"open", or a
 *                 temporary alert (e.g. "recognition error" for 2 s)
 *   pages 6..7  : 16 px ASCII hint from app_auth (PW echo, unlock source, ...)
 * Only rows whose content changed are rewritten, so the panel never flickers
 * while the LVGL screen is busy. */
void app_oled_init(void);
void app_oled_task(uint32_t now_ms);

/* Temporarily replace the big door-state text with a 24 px UTF-8 message
 * (glyph must exist in oled_cn.c). After dur_ms the door state returns. */
void app_oled_show_alert(const char *utf8_text, uint32_t now_ms, uint16_t dur_ms);

#endif
