/**
 * @file lv_port_indev.c
 * LVGL 8.3 touchscreen input device for the resistive TP (XPT2046-like)
 * already present in HARDWARE/TOUCH. Uses TP_Scan() which returns raw
 * converted screen coordinates in tp_dev.x[0]/y[0].
 */

#include "lv_port_indev.h"
#include "touch.h"
#include "stdio.h"
#include "app_strings_gbk.h"

static lv_indev_drv_t indev_drv;
static lv_indev_t *touch_indev;

/* Optional debug: set to 1 to print every touch point on COM11 */
#ifndef TOUCH_DEBUG
#define TOUCH_DEBUG 0
#endif

static void touchpad_read(lv_indev_drv_t *drv, lv_indev_data_t *data)
{
    static lv_coord_t last_x = 0;
    static lv_coord_t last_y = 0;

    /* TP_Scan(0): returns non-zero while the panel is pressed and fills
     * tp_dev.x[0]/y[0] with calibrated screen coordinates. */
    u8 pressed = TP_Scan(0);

    if(pressed) {
        lv_coord_t x = (lv_coord_t)tp_dev.x[0];
        lv_coord_t y = (lv_coord_t)tp_dev.y[0];

        /* Clamp into the active display area (LVGL logical 320x240). */
        if(x < 0)   x = 0;
        if(y < 0)   y = 0;
        if(x >= 320) x = 319;
        if(y >= 240) y = 239;

        last_x = x;
        last_y = y;
        data->point.x = x;
        data->point.y = y;
        data->state = LV_INDEV_STATE_PRESSED;

#if TOUCH_DEBUG
        printf("[TP] PRESS x=%d y=%d\r\n", (int)x, (int)y);
#endif
    } else {
        data->point.x = last_x;
        data->point.y = last_y;
        data->state = LV_INDEV_STATE_RELEASED;
    }

    /* No buffered data -> always return false. */
    data->continue_reading = 0;
}

void lv_port_indev_init(void)
{
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = touchpad_read;
    touch_indev = lv_indev_drv_register(&indev_drv);
    (void)touch_indev;

    printf("%s\r\n", TXT_BOOT_TOUCH);
}
