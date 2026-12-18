#include "bsp_tick.h"
#include "sys.h"

/* TIM7: APB1 timer clock = 84 MHz.
 * 84 MHz / 8400 = 10 kHz, / 10 = 1 kHz -> 1 ms update interrupt. */
static volatile uint32_t s_tick_ms = 0;

void TIM7_IRQHandler(void)
{
    if(TIM_GetITStatus(TIM7, TIM_IT_Update) != RESET) {
        TIM_ClearITPendingBit(TIM7, TIM_IT_Update);
        s_tick_ms++;
    }
}

void bsp_tick_init(void)
{
    TIM_TimeBaseInitTypeDef tim;
    NVIC_InitTypeDef nvic;

    RCC_APB1PeriphClockCmd(RCC_APB1Periph_TIM7, ENABLE);

    TIM_TimeBaseStructInit(&tim);
    tim.TIM_Prescaler     = 8400 - 1;
    tim.TIM_Period        = 10 - 1;
    tim.TIM_CounterMode   = TIM_CounterMode_Up;
    tim.TIM_ClockDivision = TIM_CKD_DIV1;
    TIM_TimeBaseInit(TIM7, &tim);

    TIM_ClearITPendingBit(TIM7, TIM_IT_Update);
    TIM_ITConfig(TIM7, TIM_IT_Update, ENABLE);

    nvic.NVIC_IRQChannel                   = TIM7_IRQn;
    nvic.NVIC_IRQChannelPreemptionPriority = 2;
    nvic.NVIC_IRQChannelSubPriority        = 2;
    nvic.NVIC_IRQChannelCmd                = ENABLE;
    NVIC_Init(&nvic);

    TIM_Cmd(TIM7, ENABLE);
}

uint32_t bsp_tick_ms(void)
{
    return s_tick_ms;
}

/* Non-blocking period check: returns 1 (and updates *last_ms) when period
 * has elapsed, otherwise 0. Safe for uint32 wrap-around. */
uint8_t bsp_tick_elapsed(uint32_t *last_ms, uint32_t period_ms)
{
    uint32_t now = s_tick_ms;
    if((uint32_t)(now - *last_ms) >= period_ms) {
        *last_ms = now;
        return 1;
    }
    return 0;
}
