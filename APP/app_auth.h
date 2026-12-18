#ifndef __APP_AUTH_H
#define __APP_AUTH_H

#include "stm32f4xx.h"
#include "board_config.h"

/* Authentication hub: turns the three local credentials (keypad password,
 * S50 card, ZW101 fingerprint) into EVT_UNLOCK_REQ events, and produces
 * the short ASCII hint line for the OLED.
 * Everything here is non-blocking and called from the main loop. */

void    app_auth_init(void);
void    app_auth_set_fp_ready(uint8_t ready);   /* set by main after zw101 handshake */
void    app_auth_task(uint32_t now_ms);
void    app_auth_get_oled_hint(char out[17], uint32_t now_ms);

/* card enrollment, driven by the serial terminal (menu 2-2).  The owner
 * name (GBK, APP_NAME_LEN bytes, may be NULL for "no remark") is stored with
 * the card when it is swiped. */
void    app_auth_card_learn_begin(const uint8_t name[APP_NAME_LEN]);
uint8_t app_auth_card_learn_cancel(void);
uint8_t app_auth_card_learn_active(void);

/* fingerprint enrollment, driven by the serial terminal (menu 3-2).
 * After a successful enrollment the AUTH task records the new template page
 * id as "pending name"; the terminal polls app_auth_fp_take_name_pending()
 * and prompts for the owner name (see app_terminal.c). */
void    app_auth_fp_enroll_begin(void);
void    app_auth_fp_enroll_cancel(void);
uint8_t app_auth_fp_enroll_active(void);
uint8_t app_auth_fp_take_name_pending(uint16_t *page_id);

uint8_t app_auth_pwd_len(void);                 /* digits currently entered */

#endif
