#ifndef __APP_LOG_H
#define __APP_LOG_H

#include "stm32f4xx.h"

/* Thread-safe stdout for the multi-task firmware.
 *
 * printf()/putchar() in an application source that includes this header are
 * redirected to app_log_printf()/app_log_putchar(), which serialise the whole
 * call on a recursive mutex so lines printed from different tasks are never
 * interleaved on USART1. The format strings and arguments stay unchanged
 * (GBK text, %u/%d/%s/%02X, ...). sprintf/snprintf/sscanf are not touched.
 *
 * Call app_log_init() once at boot (before or after the scheduler starts).
 * Until it is called, printf/putchar silently fall back to the plain
 * unlocked USART1 path. Task context only: never call from an ISR. */

void app_log_init(void);                    /* create the recursive mutex */
int  app_log_printf(const char *fmt, ...);  /* serialised printf */
int  app_log_putchar(int ch);               /* serialised single character */

#ifndef APP_LOG_NO_REDIRECT
/* ARMCC stdio.h already defines putchar (and possibly printf) as a macro;
 * undefine first so the redirect below does not trigger redefinition
 * warnings. */
#ifdef putchar
#undef putchar
#endif
#ifdef printf
#undef printf
#endif
#define printf  app_log_printf
#define putchar app_log_putchar
#endif

#endif /* __APP_LOG_H */
