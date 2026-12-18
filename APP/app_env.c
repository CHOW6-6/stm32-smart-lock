#include "app_env.h"
#include "board_config.h"
#include "dht11.h"
#include "bsp_tick.h"
#include "app_strings_gbk.h"
#include <stdio.h>
#include "FreeRTOS.h"
#include "task.h"
#include "app_log.h"

static int16_t  s_temp_x10 = 0;
static int16_t  s_hum_x10  = 0;
static uint8_t  s_valid    = 0;   /* bit0 temp, bit1 hum */
static uint32_t s_last_poll = 0;
static uint32_t s_last_ok   = 0;
static uint8_t  s_have_value = 0;

void app_env_init(void)
{
    dht11_init();
    s_valid = 0;
    s_have_value = 0;
    s_last_poll = bsp_tick_ms();
}

void app_env_task(uint32_t now_ms)
{
    uint8_t buf[5];
    int8_t  ret;
    uint32_t period;

    (void)now_ms;
    period = (s_valid != 0) ? APP_ENV_PERIOD_MS : APP_ENV_RETRY_MS;
    if(bsp_tick_elapsed(&s_last_poll, period) == 0) {
        return;
    }

    ret = dht11_read(buf);
    if(ret == 0) {
        int16_t t = (int16_t)((int16_t)buf[2] * 10 + (int16_t)(buf[3] % 10u));
        int16_t h = (int16_t)((int16_t)buf[0] * 10 + (int16_t)(buf[1] % 10u));

        if(buf[3] > 9u || buf[1] > 9u) {
            /* decimal bytes of DHT11 are 0..9; anything else = corrupt frame */
            ret = -7;
        } else {
            /* publish the new sample atomically for the UI / terminal tasks */
            taskENTER_CRITICAL();
            s_temp_x10 = t;
            s_hum_x10  = h;
            s_valid = 3;
            s_last_ok = bsp_tick_ms();
            taskEXIT_CRITICAL();
            if(!s_have_value) {
                s_have_value = 1;
                printf(TXT_ENV_OK "\r\n",
                       (int)(t / 10), (int)(t % 10), (int)(h / 10), (int)(h % 10));
            }
        }
    }

    if(ret != 0) {
        if(s_valid != 0) {
            printf(TXT_ENV_FAIL "\r\n", (int)ret);
        }
        taskENTER_CRITICAL();
        s_valid = 0;
        taskEXIT_CRITICAL();
    }
}

uint8_t app_env_get(int16_t *temp_x10, int16_t *hum_x10)
{
    uint8_t valid;

    taskENTER_CRITICAL();
    if(temp_x10 != 0) {
        *temp_x10 = s_temp_x10;
    }
    if(hum_x10 != 0) {
        *hum_x10 = s_hum_x10;
    }
    valid = s_valid;
    taskEXIT_CRITICAL();
    return valid;
}

uint32_t app_env_last_update_ms(void)
{
    return s_last_ok;
}
