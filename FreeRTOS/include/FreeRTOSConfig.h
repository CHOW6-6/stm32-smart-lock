/*
 * FreeRTOSConfig.h - STM32F407ZET6 + Keil MDK (ARMCC V5.06) configuration
 *
 * FreeRTOS Kernel V11.3.1, portable/RVDS/ARM_CM4F port.
 * Only the options required by this project are defined here; every other
 * option falls back to the kernel default in FreeRTOS.h.
 */
#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

/* ---------- Scheduler behaviour ---------- */
#define configCPU_CLOCK_HZ                      ( 168000000UL )
#define configUSE_PREEMPTION                    1
#define configUSE_IDLE_HOOK                     0
#define configUSE_TICK_HOOK                     0
#define configTICK_RATE_HZ                      ( ( TickType_t ) 1000 )
#define configMINIMAL_STACK_SIZE                ( ( unsigned short ) 128 )
#define configTOTAL_HEAP_SIZE                   ( ( size_t ) ( 20 * 1024 ) )
#define configMAX_TASK_NAME_LEN                 16
#define configUSE_16_BIT_TICKS                  0
#define configIDLE_SHOULD_YIELD                 1
#define configMAX_PRIORITIES                    7
#define configUSE_TIME_SLICING                  1
#define configUSE_TASK_NOTIFICATIONS            1

/* ---------- Kernel objects ---------- */
#define configUSE_MUTEXES                       1
#define configUSE_RECURSIVE_MUTEXES             1
#define configUSE_COUNTING_SEMAPHORES           1
#define configQUEUE_REGISTRY_SIZE               0
#define configUSE_QUEUE_SETS                    0

/* ---------- Software timers: disabled (timers.c is NOT compiled) ---------- */
#define configUSE_TIMERS                        0

/* ---------- Debug / hooks ---------- */
#define configUSE_TRACE_FACILITY                0
#define configUSE_STATS_FORMATTING_FUNCTIONS    0
#define configCHECK_FOR_STACK_OVERFLOW          2
#define configUSE_MALLOC_FAILED_HOOK            1

/* ---------- Optional API switches ---------- */
#define INCLUDE_vTaskDelay                      1
#define INCLUDE_vTaskDelete                     1
#define INCLUDE_xTaskGetSchedulerState          1
#define INCLUDE_xTaskGetCurrentTaskHandle       1
#define INCLUDE_uxTaskGetStackHighWaterMark     1

/* ---------- Cortex-M4 interrupt priorities ---------- */
#define configPRIO_BITS                         4

/* Smaller numeric value = higher priority.
 * Interrupts with preemption priority >= 5 may call xxxFromISR() APIs.
 * Preemption priorities 0..4 are reserved for urgent ISRs that must never
 * call any FreeRTOS API. */
#define configLIBRARY_LOWEST_INTERRUPT_PRIORITY        15
#define configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY   5

/* Shift the library values into the upper 4 bits of the NVIC register. */
#define configKERNEL_INTERRUPT_PRIORITY \
    ( configLIBRARY_LOWEST_INTERRUPT_PRIORITY << ( 8 - configPRIO_BITS ) )
#define configMAX_SYSCALL_INTERRUPT_PRIORITY \
    ( configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY << ( 8 - configPRIO_BITS ) )

/* ---------- Map the three exception vectors onto the kernel port ---------- */
/* SVC_Handler / PendSV_Handler / SysTick_Handler are no longer defined in
 * USER\stm32f4xx_it.c; port.c provides them under these names. */
#define vPortSVCHandler         SVC_Handler
#define xPortPendSVHandler      PendSV_Handler
#define xPortSysTickHandler     SysTick_Handler

/* ---------- Assertion ---------- */
#define configASSERT( x ) \
    if( ( x ) == 0 ) { taskDISABLE_INTERRUPTS(); for( ;; ); }

#endif /* FREERTOS_CONFIG_H */
