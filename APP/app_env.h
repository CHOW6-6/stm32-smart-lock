#ifndef __APP_ENV_H
#define __APP_ENV_H

#include "stm32f4xx.h"

/* Indoor temperature / humidity sampling task (DHT11 on PG9).
 * Called from the ENV task; polls the sensor every APP_ENV_PERIOD_MS
 * (APP_ENV_RETRY_MS after a failed read). Values are scaled by 10:
 *   245 = 24.5 C, 560 = 56.0 %RH. */

void    app_env_init(void);
void    app_env_task(uint32_t now_ms);
uint8_t app_env_get(int16_t *temp_x10, int16_t *hum_x10); /* bit0 temp ok, bit1 hum ok */
uint32_t app_env_last_update_ms(void);

#endif
