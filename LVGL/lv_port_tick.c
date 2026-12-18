/**
 * @file lv_port_tick.c
 * 1 ms time base for LVGL using TIM6 (basic timer).
 *
 * NOTE: SysTick belongs to the FreeRTOS port (xPortSysTickHandler), so a
 * dedicated hardware timer is used to drive lv_tick_inc(): TIM6 (TIM7 is the
 * 1 ms bsp_tick_ms() time base for the application timeouts).
 *
 * Clock: APB1 timer clock = 84 MHz (system 168 MHz, APB1 /4 then x2).
 * 84 MHz / 8400 (PSC) / 10 (ARR) = 1 kHz -> 1 ms period.
 */

#include "lv_port_tick.h"
#include "stm32f4xx_conf.h"

void TIM6_DAC_IRQHandler(void)
{
    if(TIM_GetITStatus(TIM6, TIM_IT_Update) != RESET) {
        lv_tick_inc(1);
        TIM_ClearITPendingBit(TIM6, TIM_IT_Update);
    }
}

void lv_port_tick_init(void)
{
    TIM_TimeBaseInitTypeDef TIM_TimeBaseStructure;
    NVIC_InitTypeDef NVIC_InitStructure;

    RCC_APB1PeriphClockCmd(RCC_APB1Periph_TIM6, ENABLE);

    TIM_TimeBaseStructInit(&TIM_TimeBaseStructure);
    TIM_TimeBaseStructure.TIM_Prescaler = 8400 - 1;   /* 84 MHz / 8400 = 10 kHz */
    TIM_TimeBaseStructure.TIM_Period    = 10 - 1;     /* 10 kHz / 10   = 1 kHz  */
    TIM_TimeBaseStructure.TIM_CounterMode = TIM_CounterMode_Up;
    TIM_TimeBaseInit(TIM6, &TIM_TimeBaseStructure);

    TIM_ITConfig(TIM6, TIM_IT_Update, ENABLE);

    NVIC_InitStructure.NVIC_IRQChannel = TIM6_DAC_IRQn;
    NVIC_InitStructure.NVIC_IRQChannelPreemptionPriority = 1;
    NVIC_InitStructure.NVIC_IRQChannelSubPriority = 1;
    NVIC_InitStructure.NVIC_IRQChannelCmd = ENABLE;
    NVIC_Init(&NVIC_InitStructure);

    TIM_Cmd(TIM6, ENABLE);
}
