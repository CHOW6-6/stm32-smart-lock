#ifndef __BEEP_H
#define __BEEP_H

#include "stm32f4xx.h"

/* On-board active buzzer on PF8, active high (same as 1204-oled_RFID/beep.c).
 * One short beep is used as audible feedback when an S50 card is read
 * successfully. */
void beep_init(void);
void beep_on(void);
void beep_off(void);
void beep_once(uint16_t ms);
void beep_triple(uint16_t on_ms, uint16_t off_ms); /* three fast beeps: on/off x3 */

#endif
