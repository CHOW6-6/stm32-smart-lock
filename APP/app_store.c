#include "app_store.h"
#include "24cxx.h"
#include "myiic.h"
#include "delay.h"
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"
#include <string.h>

#define EE_DEV_ADDR_W   0xA0u
#define EE_PAGE_SIZE    8u

/* Version 1 image: 43 bytes at address 96 (password + card UIDs only). */
#define APP_STORE_V1_ADDR   96u
typedef struct {
    uint8_t magic0;
    uint8_t magic1;
    uint8_t version;
    uint8_t card_count;
    uint8_t pwd[APP_PWD_LEN];
    uint8_t cards[APP_CARD_MAX][4];
    uint8_t checksum;
} app_store_v1_t;

static app_store_data_t s_cfg;
static uint8_t s_present = 0;   /* 1 = EEPROM data matched magic + checksum */

/* Serialises the EEPROM access (bit-banged I2C + 6 ms page writes) and the
 * in-RAM config update between the AUTH task (card add), the TERMINAL task
 * (password / card / name commands) and the CLOUD task (name lookups).
 * Recursive, created in app_store_init() before any of the locked functions
 * can run. */
static SemaphoreHandle_t s_store_mtx = NULL;

static void store_lock(void)
{
    if(s_store_mtx != NULL && xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED) {
        (void)xSemaphoreTakeRecursive(s_store_mtx, portMAX_DELAY);
    }
}

static void store_unlock(void)
{
    if(s_store_mtx != NULL && xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED) {
        (void)xSemaphoreGiveRecursive(s_store_mtx);
    }
}

static uint8_t calc_checksum(const app_store_data_t *d)
{
    const uint8_t *p = (const uint8_t *)d;
    uint16_t sum = 0;
    uint16_t i;

    for(i = 0; i < (uint16_t)(sizeof(app_store_data_t) - 1u); i++) {
        sum += p[i];
    }
    return (uint8_t)(sum & 0xFFu);
}

static uint8_t pwd_is_valid(const uint8_t *pwd)
{
    uint8_t i;

    for(i = 0; i < APP_PWD_LEN; i++) {
        if(pwd[i] < '0' || pwd[i] > '9') {
            return 0;
        }
    }
    return 1;
}

/* Page-wise EEPROM write: AT24C02 page is 8 bytes, base address 64 is page
 * aligned, so chunks never cross a page boundary and each chunk only needs
 * one 6 ms write cycle (the single-byte driver waits 10 ms per byte). */
static void store_write_image(void)
{
    const uint8_t *p = (const uint8_t *)&s_cfg;
    uint16_t total = (uint16_t)sizeof(app_store_data_t);
    uint16_t off;

    for(off = 0; off < total; off += EE_PAGE_SIZE) {
        uint8_t n = (uint8_t)((total - off > EE_PAGE_SIZE) ? EE_PAGE_SIZE : (total - off));
        uint8_t i;

        IIC_Start();
        IIC_Send_Byte(EE_DEV_ADDR_W);
        IIC_Wait_Ack();
        IIC_Send_Byte((uint8_t)(APP_STORE_BASE_ADDR + off));
        IIC_Wait_Ack();
        for(i = 0; i < n; i++) {
            IIC_Send_Byte(p[off + i]);
            IIC_Wait_Ack();
        }
        IIC_Stop();
        delay_ms(6);
    }
}

static void store_save(void)
{
    uint8_t raw[sizeof(app_store_data_t)];

    s_cfg.checksum = calc_checksum(&s_cfg);
    store_write_image();

    /* read back to confirm the EEPROM really stored the image */
    AT24CXX_Read(APP_STORE_BASE_ADDR, raw, (uint16_t)sizeof(raw));
    s_present = (memcmp(raw, &s_cfg, sizeof(raw)) == 0) ? 1u : 0u;
}

static void store_load_defaults(void)
{
    uint8_t i;

    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.magic0 = 'S';
    s_cfg.magic1 = 'L';
    s_cfg.version = APP_STORE_VERSION;
    s_cfg.card_count = 0;
    s_cfg.fp_name_count = 0;
    memcpy(s_cfg.pwd, APP_PWD_DEFAULT, APP_PWD_LEN);
    for(i = 0; i < APP_FP_NAME_MAX; i++) {
        s_cfg.fp_names[i][0] = 0xFFu;     /* empty slot marker */
    }
}

static uint8_t store_image_valid(const app_store_data_t *d)
{
    return (d->magic0 == 'S' && d->magic1 == 'L' &&
            d->version == APP_STORE_VERSION &&
            d->card_count <= APP_CARD_MAX &&
            d->fp_name_count <= APP_FP_NAME_MAX &&
            d->checksum == calc_checksum(d) &&
            pwd_is_valid(d->pwd)) ? 1u : 0u;
}

/* Copy a zero-padded name into an output buffer (always APP_NAME_LEN bytes). */
static void name_copy_out(const uint8_t *src, uint8_t out[APP_NAME_LEN])
{
    if(out != NULL) {
        memcpy(out, src, APP_NAME_LEN);
    }
}

void app_store_init(void)
{
    uint8_t raw[sizeof(app_store_data_t)];
    app_store_v1_t old;

    /* create the mutex first: init runs single-threaded at boot, but the
     * locked public functions must never see a NULL handle afterwards */
    if(s_store_mtx == NULL) {
        s_store_mtx = xSemaphoreCreateRecursiveMutex();
    }

    AT24CXX_Init();
    delay_ms(5);

    AT24CXX_Read(APP_STORE_BASE_ADDR, raw, (uint16_t)sizeof(raw));
    memcpy(&s_cfg, raw, sizeof(raw));

    if(store_image_valid(&s_cfg)) {
        s_present = 1;
        return;
    }

    /* No valid v2 image: try to migrate the v1 image (address 96).  The v1
     * read must happen before store_save() overwrites the overlapping area. */
    AT24CXX_Read(APP_STORE_V1_ADDR, (uint8_t *)&old, (uint16_t)sizeof(old));
    if(old.magic0 == 'S' && old.magic1 == 'L' && old.version == 1u &&
       old.card_count <= APP_CARD_MAX && pwd_is_valid(old.pwd)) {
        uint8_t sum = 0;
        uint16_t i;
        const uint8_t *p = (const uint8_t *)&old;
        for(i = 0; i < (uint16_t)(sizeof(old) - 1u); i++) {
            sum = (uint8_t)(sum + p[i]);
        }
        if(sum == old.checksum) {
            uint8_t n;
            store_load_defaults();
            memcpy(s_cfg.pwd, old.pwd, APP_PWD_LEN);
            s_cfg.card_count = old.card_count;
            for(n = 0; n < old.card_count; n++) {
                memcpy(s_cfg.cards[n], old.cards[n], 4);
            }
            store_save();
            return;
        }
    }

    store_load_defaults();
    store_save();
}

uint8_t app_store_is_present(void)
{
    return s_present;
}

const uint8_t *app_store_pwd(void)
{
    return s_cfg.pwd;
}

uint8_t app_store_set_pwd(const uint8_t pwd[APP_PWD_LEN])
{
    uint8_t ok = 0;

    if(!pwd_is_valid(pwd)) {
        return 0;
    }
    store_lock();
    memcpy(s_cfg.pwd, pwd, APP_PWD_LEN);
    store_save();
    ok = 1;
    store_unlock();
    return ok;
}

/* ------------------------------------------------------------ card table */
uint8_t app_store_card_count(void)
{
    return s_cfg.card_count;
}

const uint8_t *app_store_card_get(uint8_t idx)
{
    if(idx >= s_cfg.card_count || idx >= APP_CARD_MAX) {
        return NULL;
    }
    return s_cfg.cards[idx];
}

uint8_t app_store_card_exists(const uint8_t uid[4])
{
    return (app_store_card_index(uid) != 0xFFu) ? 1u : 0u;
}

uint8_t app_store_card_index(const uint8_t uid[4])
{
    uint8_t i;

    for(i = 0; i < s_cfg.card_count && i < APP_CARD_MAX; i++) {
        if(memcmp(s_cfg.cards[i], uid, 4) == 0) {
            return i;
        }
    }
    return 0xFFu;
}

uint8_t app_store_card_add(const uint8_t uid[4])
{
    return app_store_card_add_named(uid, NULL);
}

uint8_t app_store_card_add_named(const uint8_t uid[4], const uint8_t name[APP_NAME_LEN])
{
    uint8_t ok = 0;

    store_lock();
    if(app_store_card_index(uid) == 0xFFu && s_cfg.card_count < APP_CARD_MAX) {
        uint8_t *e = s_cfg.cards[s_cfg.card_count];
        memcpy(e, uid, 4);
        if(name != NULL) {
            memcpy(e + APP_CARD_NAME_OFS, name, APP_NAME_LEN);
        } else {
            memset(e + APP_CARD_NAME_OFS, 0, APP_NAME_LEN);
        }
        s_cfg.card_count++;
        store_save();
        ok = 1;
    }
    store_unlock();
    return ok;
}

uint8_t app_store_card_name_copy(uint8_t idx, uint8_t out[APP_NAME_LEN])
{
    uint8_t ok = 0;

    store_lock();
    if(idx < s_cfg.card_count && idx < APP_CARD_MAX) {
        name_copy_out(s_cfg.cards[idx] + APP_CARD_NAME_OFS, out);
        ok = 1;
    } else if(out != NULL) {
        memset(out, 0, APP_NAME_LEN);
    }
    store_unlock();
    return ok;
}

uint8_t app_store_card_set_name(uint8_t idx, const uint8_t name[APP_NAME_LEN])
{
    uint8_t ok = 0;

    store_lock();
    if(idx < s_cfg.card_count && idx < APP_CARD_MAX) {
        if(name != NULL) {
            memcpy(s_cfg.cards[idx] + APP_CARD_NAME_OFS, name, APP_NAME_LEN);
        } else {
            memset(s_cfg.cards[idx] + APP_CARD_NAME_OFS, 0, APP_NAME_LEN);
        }
        store_save();
        ok = 1;
    }
    store_unlock();
    return ok;
}

uint8_t app_store_card_del(uint8_t idx)
{
    uint8_t i;
    uint8_t ok = 0;

    store_lock();
    if(idx < s_cfg.card_count && idx < APP_CARD_MAX) {
        for(i = idx; i + 1u < s_cfg.card_count; i++) {
            memcpy(s_cfg.cards[i], s_cfg.cards[i + 1u], APP_CARD_ENTRY_LEN);
        }
        s_cfg.card_count--;
        memset(s_cfg.cards[s_cfg.card_count], 0, APP_CARD_ENTRY_LEN);
        store_save();
        ok = 1;
    }
    store_unlock();
    return ok;
}

void app_store_card_clear(void)
{
    store_lock();
    s_cfg.card_count = 0;
    memset(s_cfg.cards, 0, sizeof(s_cfg.cards));
    store_save();
    store_unlock();
}

/* ------------------------------------------------------- fingerprint names */
uint8_t app_store_fp_name_count(void)
{
    return s_cfg.fp_name_count;
}

uint8_t app_store_fp_name_copy(uint16_t page_id, uint8_t out[APP_NAME_LEN])
{
    uint8_t i;
    uint8_t ok = 0;

    store_lock();
    for(i = 0; i < APP_FP_NAME_MAX; i++) {
        if(s_cfg.fp_names[i][0] != 0xFFu && (uint16_t)s_cfg.fp_names[i][0] == page_id) {
            name_copy_out(s_cfg.fp_names[i] + APP_FP_NAME_OFS, out);
            ok = 1;
            break;
        }
    }
    if(ok == 0 && out != NULL) {
        memset(out, 0, APP_NAME_LEN);
    }
    store_unlock();
    return ok;
}

uint8_t app_store_fp_name_get_idx(uint8_t idx, uint16_t *page_id, uint8_t out[APP_NAME_LEN])
{
    uint8_t ok = 0;

    store_lock();
    if(idx < APP_FP_NAME_MAX && s_cfg.fp_names[idx][0] != 0xFFu) {
        if(page_id != NULL) {
            *page_id = (uint16_t)s_cfg.fp_names[idx][0];
        }
        name_copy_out(s_cfg.fp_names[idx] + APP_FP_NAME_OFS, out);
        ok = 1;
    }
    store_unlock();
    return ok;
}

uint8_t app_store_fp_name_set(uint16_t page_id, const uint8_t name[APP_NAME_LEN])
{
    uint8_t i;
    uint8_t slot = 0xFFu;
    uint8_t ok = 0;

    if(page_id > 0xFEu) {
        return 0;           /* 0xFF is the empty-slot marker */
    }
    store_lock();
    for(i = 0; i < APP_FP_NAME_MAX; i++) {
        if(s_cfg.fp_names[i][0] == (uint8_t)page_id) {
            slot = i;
            break;
        }
    }
    if(slot == 0xFFu) {
        for(i = 0; i < APP_FP_NAME_MAX; i++) {
            if(s_cfg.fp_names[i][0] == 0xFFu) {
                slot = i;
                break;
            }
        }
    }
    if(slot != 0xFFu) {
        if(s_cfg.fp_names[slot][0] == 0xFFu) {
            s_cfg.fp_names[slot][0] = (uint8_t)page_id;
            if(s_cfg.fp_name_count < APP_FP_NAME_MAX) {
                s_cfg.fp_name_count++;
            }
        }
        if(name != NULL) {
            memcpy(s_cfg.fp_names[slot] + APP_FP_NAME_OFS, name, APP_NAME_LEN);
        } else {
            memset(s_cfg.fp_names[slot] + APP_FP_NAME_OFS, 0, APP_NAME_LEN);
        }
        store_save();
        ok = 1;
    }
    store_unlock();
    return ok;
}

void app_store_fp_name_clear(void)
{
    uint8_t i;

    store_lock();
    s_cfg.fp_name_count = 0;
    for(i = 0; i < APP_FP_NAME_MAX; i++) {
        s_cfg.fp_names[i][0] = 0xFFu;
        memset(s_cfg.fp_names[i] + APP_FP_NAME_OFS, 0, APP_NAME_LEN);
    }
    store_save();
    store_unlock();
}
