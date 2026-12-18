#ifndef __APP_TERMINAL_H
#define __APP_TERMINAL_H

#include "stm32f4xx.h"

/* USART1 (115200 8N1) debug / commissioning terminal.
 * Echoes typed characters, parses one command line per CR/LF and can enroll
 * S50 cards ("card add"), enroll fingerprints ("fp add"), set the password
 * and set the LSI RTC clock. Non-blocking apart from short debug commands. */
void terminal_init(void);
void terminal_task(uint32_t now_ms);

/* Ask the terminal task to re-show the current menu once an operation has
 * finished (door open/close, card/fingerprint/password result, ...).
 * Safe to call from any task context; the terminal debounces the request so
 * the burst of log lines produced by one action lands above the menu. */
void terminal_menu_refresh(void);

#endif
