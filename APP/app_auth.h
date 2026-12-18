#ifndef __APP_AUTH_H
#define __APP_AUTH_H

#include "stm32f4xx.h"

/* Authentication hub: turns the three local credentials (keypad password,
 * S50 card, ZW101 fingerprint) into EVT_UNLOCK_REQ events, and produces
 * the short ASCII hint line for the OLED.
 * Everything here is non-blocking and called from the main loop. */

void    app_auth_init(void);
void    app_auth_set_fp_ready(uint8_t ready);   /* set by main after zw101 handshake */
void    app_auth_task(uint32_t now_ms);
void    app_auth_get_oled_hint(char out[17], uint32_t now_ms);

/* card enrollment, driven by the serial terminal ("card add") */
void    app_auth_card_learn_begin(void);
uint8_t app_auth_card_learn_cancel(void);
uint8_t app_auth_card_learn_active(void);

/* fingerprint enrollment, driven by the serial terminal ("fp add") */
void    app_auth_fp_enroll_begin(void);
void    app_auth_fp_enroll_cancel(void);
uint8_t app_auth_fp_enroll_active(void);

uint8_t app_auth_pwd_len(void);                 /* digits currently entered */

#endif
