#ifndef __KEYPAD_H
#define __KEYPAD_H

#include "sys.h"

/* 4x4 membrane keypad (ref: 1216-GPIO-keyboard)
 *   columns (inputs, pull-up): C1 = PC7, C2 = PG15, C3 = PA4, C4 = PB7
 *   rows    (outputs, idle 1): R1 = PC9, R2 = PB6,  R3 = PE6, R4 = PA8
 * keypad_init() must be called once before keypad_scan(). */
void keypad_init(void);

/* Non-blocking scan, call as often as you like from the main loop.
 * Samples the matrix at most once every KEYPAD_SCAN_PERIOD_MS (5 ms).
 * Returns the pressed key character ('0'-'9', '*', '#', 'A'-'D')
 * exactly once per press (on the debounced press edge), otherwise 0. */
char keypad_scan(void);

#endif
