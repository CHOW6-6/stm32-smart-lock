#ifndef __APP_STORE_H
#define __APP_STORE_H

#include "stm32f4xx.h"
#include "board_config.h"

/* Non-volatile settings kept in AT24C02 (PB8/PB9 software I2C):
 *   password (6 digits)
 *   S50 card whitelist (APP_CARD_MAX entries, UID + owner name)
 *   fingerprint template names (APP_FP_NAME_MAX entries, page id + name)
 * Names are GBK bytes, zero padded, up to APP_NAME_LEN (8) bytes:
 * 4 Chinese characters or 8 ASCII characters.
 *
 * Image layout (version 2, 181 bytes, stored at APP_STORE_BASE_ADDR = 64):
 *   magic0 'S', magic1 'L', version 2, card_count,
 *   pwd[6], fp_name_count, reserved,
 *   cards[8][4 + 8], fp_names[8][1 + 8], checksum
 * Address map: 40..53 touch calibration (untouched), 64..244 config,
 * 255 = 24cxx self-test byte.  A version 1 image (43 bytes at address 96,
 * no names) is migrated automatically on the first boot after the update.
 * Any read/checksum failure falls back to factory defaults. */

#define APP_STORE_VERSION       2u
#define APP_CARD_ENTRY_LEN      (4u + APP_NAME_LEN)
#define APP_FP_ENTRY_LEN        (1u + APP_NAME_LEN)
#define APP_CARD_NAME_OFS       4u
#define APP_FP_NAME_OFS         1u

typedef struct {
    uint8_t magic0;                                  /* 'S' */
    uint8_t magic1;                                  /* 'L' */
    uint8_t version;                                 /* 2   */
    uint8_t card_count;                              /* 0..APP_CARD_MAX */
    uint8_t pwd[APP_PWD_LEN];                        /* ASCII digits */
    uint8_t fp_name_count;                           /* 0..APP_FP_NAME_MAX */
    uint8_t reserved;
    uint8_t cards[APP_CARD_MAX][APP_CARD_ENTRY_LEN];       /* UID[4] + name[8] */
    uint8_t fp_names[APP_FP_NAME_MAX][APP_FP_ENTRY_LEN];   /* page + name[8]  */
    uint8_t checksum;                                /* sum of preceding bytes */
} app_store_data_t;

void           app_store_init(void);
uint8_t        app_store_is_present(void);          /* 1 = EEPROM answered & data valid */
const uint8_t *app_store_pwd(void);                 /* pointer to 6 ASCII digits */
uint8_t        app_store_set_pwd(const uint8_t pwd[APP_PWD_LEN]);

/* ---- S50 card whitelist ---- */
uint8_t        app_store_card_count(void);
const uint8_t *app_store_card_get(uint8_t idx);     /* UID pointer, NULL if idx invalid */
uint8_t        app_store_card_exists(const uint8_t uid[4]);
uint8_t        app_store_card_index(const uint8_t uid[4]); /* 0..count-1, 0xFF if absent */
uint8_t        app_store_card_add(const uint8_t uid[4]); /* unnamed; 1 added, 0 dup/full */
uint8_t        app_store_card_add_named(const uint8_t uid[4],
                                        const uint8_t name[APP_NAME_LEN]);
uint8_t        app_store_card_name_copy(uint8_t idx, uint8_t out[APP_NAME_LEN]);
uint8_t        app_store_card_set_name(uint8_t idx, const uint8_t name[APP_NAME_LEN]);
uint8_t        app_store_card_del(uint8_t idx);     /* 1 removed (names shift too) */
void           app_store_card_clear(void);

/* ---- fingerprint template names (page id -> owner name) ---- */
uint8_t        app_store_fp_name_count(void);
uint8_t        app_store_fp_name_copy(uint16_t page_id, uint8_t out[APP_NAME_LEN]);
uint8_t        app_store_fp_name_get_idx(uint8_t idx, uint16_t *page_id,
                                         uint8_t out[APP_NAME_LEN]);
uint8_t        app_store_fp_name_set(uint16_t page_id, const uint8_t name[APP_NAME_LEN]);
void           app_store_fp_name_clear(void);

#endif
