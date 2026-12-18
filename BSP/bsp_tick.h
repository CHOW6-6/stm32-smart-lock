#ifndef __BSP_TICK_H
#define __BSP_TICK_H

#include "stm32f4xx.h"

/* 1 ms system tick driven by TIM7 (TIM6 is reserved for the LVGL tick).
 * TIM3 is reserved for the SG90 servo PWM, so TIM7 is the only free basic
 * timer used as a global software time base. */
void     bsp_tick_init(void);
uint32_t bsp_tick_ms(void);
uint8_t  bsp_tick_elapsed(uint32_t *last_ms, uint32_t period_ms);

#endif
