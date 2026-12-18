#ifndef __BSP_WDG_H
#define __BSP_WDG_H

#include "stm32f4xx.h"

/* Independent watchdog: LSI 32 kHz / 64 = 500 Hz, reload 2000 -> ~4 s.
 * Fed only from the main loop (bsp_wdg_feed) so a hung main loop resets. */
void bsp_wdg_init(void);
void bsp_wdg_feed(void);

#endif
