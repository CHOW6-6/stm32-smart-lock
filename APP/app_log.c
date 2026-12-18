/* Thread-safe stdout for the multi-task firmware (see app_log.h).
 *
 * The mutex is recursive so that a printf() implementation (or any helper
 * called while the lock is held) may use the same lock again. USART1 output
 * itself is done byte by byte through usart1_putc(), which only polls TXE. */

#include "sys.h"
#include "usart.h"
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include <stdarg.h>
#include <stdio.h>

#define APP_LOG_NO_REDIRECT
#include "app_log.h"

static SemaphoreHandle_t s_log_mtx = NULL;

/* TRUE when another task could preempt the caller, i.e. the mutex is needed.
 * Before the scheduler starts (single-threaded boot) or when the mutex could
 * not be created the caller simply prints without locking. */
static uint8_t log_lock_needed(void)
{
    if(s_log_mtx == NULL) {
        return 0u;
    }
    if(xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED) {
        return 0u;
    }
    return 1u;
}

void app_log_init(void)
{
    if(s_log_mtx == NULL) {
        s_log_mtx = xSemaphoreCreateRecursiveMutex();
    }
}

int app_log_printf(const char *fmt, ...)
{
    va_list ap;
    int ret;
    uint8_t locked = 0u;

    va_start(ap, fmt);
    if(log_lock_needed()) {
        if(xSemaphoreTakeRecursive(s_log_mtx, portMAX_DELAY) == pdTRUE) {
            locked = 1u;
        }
    }
    ret = vprintf(fmt, ap);
    if(locked) {
        (void)xSemaphoreGiveRecursive(s_log_mtx);
    }
    va_end(ap);
    return ret;
}

int app_log_putchar(int ch)
{
    uint8_t locked = 0u;

    if(log_lock_needed()) {
        if(xSemaphoreTakeRecursive(s_log_mtx, portMAX_DELAY) == pdTRUE) {
            locked = 1u;
        }
    }
    usart1_putc((char)ch);
    if(locked) {
        (void)xSemaphoreGiveRecursive(s_log_mtx);
    }
    return ch;
}
