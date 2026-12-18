#ifndef __APP_TERMINAL_H
#define __APP_TERMINAL_H

#include "stm32f4xx.h"

/* USART1 (115200 8N1) debug / commissioning terminal.
 * Echoes typed characters, parses one command line per CR/LF and can enroll
 * S50 cards ("card add"), enroll fingerprints ("fp add"), set the password
 * and set the LSI RTC clock. Non-blocking apart from short debug commands. */
void terminal_init(void);
void terminal_task(uint32_t now_ms);

#endif
