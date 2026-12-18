/**
 * @file lv_port_disp.c
 * LVGL 8.3 display driver for STM32F407 + 8080 parallel LCD (FSMC).
 * Screen: 320 x 240, RGB565, driven by the existing HARDWARE/LCD driver.
 */

#include "lv_port_disp.h"
#include "lcd.h"
#include <stdio.h>

/*********************
 *      DEFINES
 *********************/
#define MY_DISP_HOR_RES 320
#define MY_DISP_VER_RES 240

/* Number of lines to render into the draw buffer at once.
 * A full-screen buffer is 320*240*2 = 150 KB, too much for internal SRAM.
 * 40 lines => 320*40*2 = 25.6 KB, a good trade-off for LVGL. */
#define DISP_BUF_LINES 40

/**********************
 *  STATIC VARIABLES
 **********************/
static lv_disp_draw_buf_t draw_buf_dsc;
static lv_color_t buf_1[MY_DISP_HOR_RES * DISP_BUF_LINES];
static lv_disp_drv_t disp_drv;

/**********************
 *   STATIC FUNCTIONS
 **********************/

/* Flush a rendered area to the LCD using the existing FSMC window write. */
static void disp_flush(lv_disp_drv_t *disp, const lv_area_t *area, lv_color_t *color_p)
{
    uint16_t x = (uint16_t)area->x1;
    uint16_t y = (uint16_t)area->y1;
    uint16_t w = (uint16_t)(area->x2 - area->x1 + 1);
    uint16_t h = (uint16_t)(area->y2 - area->y1 + 1);

    LCD_Set_Window(x, y, w, h);
    LCD_WriteRAM_Prepare();

    uint32_t total = (uint32_t)w * h;
    uint16_t *p = (uint16_t *)color_p;
    for(uint32_t i = 0; i < total; i++) {
        LCD->LCD_RAM = *p++;
    }

    /* Tell LVGL we are done with the buffer. */
    lv_disp_flush_ready(disp);
}

/**********************
 *   GLOBAL FUNCTIONS
 **********************/

void lv_port_disp_init(void)
{
    /* Initialize the physical LCD (also sets 320x240, scan direction etc. in main). */
    /* The display is already initialized by LCD_Init() in main before this call. */

    lv_disp_draw_buf_init(&draw_buf_dsc, buf_1, NULL, MY_DISP_HOR_RES * DISP_BUF_LINES);

    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = MY_DISP_HOR_RES;
    disp_drv.ver_res = MY_DISP_VER_RES;
    disp_drv.flush_cb = disp_flush;
    disp_drv.draw_buf = &draw_buf_dsc;

    lv_disp_drv_register(&disp_drv);
}
