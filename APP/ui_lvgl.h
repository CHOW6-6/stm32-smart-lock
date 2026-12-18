#ifndef __UI_LVGL_H
#define __UI_LVGL_H

#include "stm32f4xx.h"

/* Smart-lock home hub screen ("Scheme C", 320x240 landscape, LVGL 8.3.11).
 *
 * ui_lvgl_init(): build every widget on lv_scr_act() once, after lv_init()
 *                 and the display / touch / tick ports are ready. The active
 *                 screen must not already contain other widgets.
 * ui_lvgl_task(): call on every main loop pass; polls the app data sources
 *                 (door FSM, RTC, DHT11 cache) and refreshes only
 *                 the widgets whose displayed value really changed. */

void ui_lvgl_init(void);
void ui_lvgl_task(uint32_t now_ms);

#endif
