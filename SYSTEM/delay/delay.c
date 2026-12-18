/*
 * delay.c - microsecond / millisecond delays for STM32F407 @ 168 MHz
 *
 *   delay_us(n) : busy-wait on TIM5 (32-bit general purpose timer) running
 *                 free at 1 MHz -> 1 us per tick, wrap-around safe.
 *                 The Cortex-M4 DWT cycle counter is NOT used any more: on
 *                 a cold boot without a debugger attached the DWT could stay
 *                 disabled, delay_us() then spun forever and the firmware
 *                 hung inside LCD_Init (banner only, LCD/OLED black).  TIM5
 *                 is a plain peripheral and behaves the same with or without
 *                 a debugger connected.
 *   delay_ms(n) : before the scheduler starts -> busy-wait with delay_us(1000)
 *                 and feed the IWDG on every iteration (the watchdog is
 *                 started early, so the boot sequence must keep it fed);
 *                 after the scheduler starts -> vTaskDelay(pdMS_TO_TICKS(n)),
 *                 so the calling task yields the CPU to other tasks.
 */
#include "sys.h"
#include "FreeRTOS.h"
#include "task.h"
#include "delay.h"
#include "bsp_wdg.h"

/* TIM3 = servo PWM, TIM6 = LVGL tick, TIM7 = 1 ms bsp tick, TIM5 free. */
#define DELAY_TIM             TIM5
#define DELAY_TIM_RCC         RCC_APB1Periph_TIM5
#define DELAY_TIM_PSC         (84u - 1u)   /* 84 MHz / 84 = 1 MHz -> 1 us / tick */

static void delay_tim_init(void)
{
    static uint8_t s_tim_ready = 0;
    TIM_TimeBaseInitTypeDef tim;

    if(s_tim_ready == 0)
    {
        RCC_APB1PeriphClockCmd(DELAY_TIM_RCC, ENABLE);

        TIM_TimeBaseStructInit(&tim);
        tim.TIM_Prescaler     = DELAY_TIM_PSC;
        tim.TIM_Period        = 0xFFFFFFFFu;   /* 32-bit free running counter */
        tim.TIM_CounterMode   = TIM_CounterMode_Up;
        tim.TIM_ClockDivision = TIM_CKD_DIV1;
        TIM_TimeBaseInit(DELAY_TIM, &tim);
        TIM_Cmd(DELAY_TIM, ENABLE);

        s_tim_ready = 1;
    }
}

void delay_us(uint32_t n)
{
    uint32_t start;

    if(n == 0u)
    {
        return;
    }

    delay_tim_init();

    start = DELAY_TIM->CNT;
    /* TIM5 counts at 1 MHz.  Wait for n+1 counter increments so the delay is
     * guaranteed to last at least n us (n .. n+1 us depending on the phase
     * of the start sample).  Plain "delta < n" was only 0.5 us on average for
     * n = 1, which made the DHT11 driver's delay_us(1) timeout loops expire
     * at half the intended time (response high phase reported as timeout).
     * n <= 25,000,000 keeps the difference inside 32 bits; the unsigned
     * subtraction also handles the ~71 min wrap-around. */
    while((uint32_t)(DELAY_TIM->CNT - start) <= n)
    {
        /* busy wait */
    }
}

void delay_ms(uint32_t n)
{
    if(n == 0u)
    {
        return;
    }

    if(xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED)
    {
        /* Scheduler running: yield to other tasks for n ticks (tick = 1 ms). */
        vTaskDelay(pdMS_TO_TICKS(n));
    }
    else
    {
        /* Boot stage (before vTaskStartScheduler): plain busy wait.  The IWDG
         * is already running during boot, so keep it fed here; once the tasks
         * run, the feed is owned by task_ctrl's heartbeat monitor only. */
        while(n > 0u)
        {
            delay_us(1000u);
            bsp_wdg_feed();
            n--;
        }
    }
}
