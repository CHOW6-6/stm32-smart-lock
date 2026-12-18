/*
 * delay.c - microsecond / millisecond delays for STM32F407 @ 168 MHz
 *
 * This file no longer touches the SysTick registers: SysTick belongs to the
 * FreeRTOS kernel (xPortSysTickHandler -> SysTick_Handler).
 *
 *   delay_us(n) : busy-wait on the Cortex-M4 DWT cycle counter (1 cycle = 1/168 us).
 *   delay_ms(n) : before the scheduler starts -> busy-wait with delay_us(1000);
 *                 after the scheduler starts  -> vTaskDelay(pdMS_TO_TICKS(n)),
 *                 so the calling task yields the CPU to other tasks.
 */
#include "sys.h"
#include "FreeRTOS.h"
#include "task.h"
#include "delay.h"

/* Fallback register/bit definitions in case the CMSIS header does not provide them. */
#ifndef CoreDebug_DEMCR_TRCENA_Msk
#define CoreDebug_DEMCR_TRCENA_Msk   ( 1UL << 24 )
#endif
#ifndef DWT_CTRL_CYCCNTENA_Msk
#define DWT_CTRL_CYCCNTENA_Msk       ( 1UL << 0 )
#endif
/* DWT->CYCCNT (0xE0001004) and CoreDebug->DEMCR (0xE000EDFC) are provided
 * by CORE\core_cm4.h; defined above as fallbacks only if a header lacks them. */

#define DELAY_CPU_MHZ                168UL
#define CYCLES_PER_MICROSECOND       DELAY_CPU_MHZ

static void delay_dwt_init(void)
{
    static uint8_t s_dwt_ready = 0;

    if (s_dwt_ready == 0)
    {
        CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;  /* enable trace / DWT */
        DWT->CYCCNT = 0;                                 /* clear the cycle counter */
        DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;             /* start counting cycles */
        s_dwt_ready = 1;
    }
}

void delay_us(uint32_t n)
{
    uint32_t start;
    uint32_t cycles;

    if (n == 0)
    {
        return;
    }

    delay_dwt_init();

    /* n <= 25,000,000 keeps n * 168 inside 32 bits (max delay_us call is ~25 s). */
    cycles = n * CYCLES_PER_MICROSECOND;
    start = DWT->CYCCNT;
    while ((uint32_t)(DWT->CYCCNT - start) < cycles)
    {
        /* busy wait */
    }
}

void delay_ms(uint32_t n)
{
    if (n == 0)
    {
        return;
    }

    if (xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED)
    {
        /* Scheduler running: yield to other tasks for n ticks (tick = 1 ms). */
        vTaskDelay(pdMS_TO_TICKS(n));
    }
    else
    {
        /* Boot stage (before vTaskStartScheduler): plain busy wait. */
        while (n > 0)
        {
            delay_us(1000);
            n--;
        }
    }
}
