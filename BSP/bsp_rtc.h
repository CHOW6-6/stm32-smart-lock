#ifndef __BSP_RTC_H
#define __BSP_RTC_H

#include "stm32f4xx.h"

/* LSI driven RTC (no LSE on the board). Time is not kept in backup domain
 * when VDD is removed, so after cold boot the clock starts at 00:00:00 and can
 * be set from the serial terminal: "time set HH:MM:SS". */
void    bsp_rtc_init(void);
uint8_t bsp_rtc_get(uint8_t *hour, uint8_t *min, uint8_t *sec);
uint8_t bsp_rtc_set(uint8_t hour, uint8_t min, uint8_t sec);

#endif
