#ifndef __APP_STORE_H
#define __APP_STORE_H

#include "stm32f4xx.h"
#include "board_config.h"

/* Non-volatile settings kept in AT24C02 (PB8/PB9 software I2C):
 * password (6 digits) + S50 card UID whitelist (APP_CARD_MAX entries).
 * Layout: magic + version + count + pwd + cards + checksum, 43 bytes total,
 * stored at APP_STORE_BASE_ADDR (96) to stay clear of the touch calibration
 * area (40..53) and the 24cxx self-test byte (255).
 * Any read/checksum failure falls back to factory defaults. */

typedef struct {
    uint8_t magic0;                       /* 'S' */
    uint8_t magic1;                       /* 'L' */
    uint8_t version;                      /* 1   */
    uint8_t card_count;                   /* 0..APP_CARD_MAX */
    uint8_t pwd[APP_PWD_LEN];             /* ASCII digits */
    uint8_t cards[APP_CARD_MAX][4];       /* UID bytes */
    uint8_t checksum;                     /* sum of preceding bytes */
} app_store_data_t;

void           app_store_init(void);
uint8_t        app_store_is_present(void);          /* 1 = EEPROM answered & data valid */
const uint8_t *app_store_pwd(void);                 /* pointer to 6 ASCII digits */
uint8_t        app_store_set_pwd(const uint8_t pwd[APP_PWD_LEN]);
uint8_t        app_store_card_count(void);
const uint8_t *app_store_card_get(uint8_t idx);     /* NULL if idx invalid */
uint8_t        app_store_card_exists(const uint8_t uid[4]);
uint8_t        app_store_card_add(const uint8_t uid[4]); /* 1 added, 0 dup/full */
uint8_t        app_store_card_del(uint8_t idx);     /* 1 removed */
void           app_store_card_clear(void);

#endif
