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

static app_store_data_t s_cfg;
static uint8_t s_present = 0;   /* 1 = EEPROM data matched magic + checksum */

/* Serialises the EEPROM access (bit-banged I2C + 6 ms page writes) and the
 * in-RAM config update between the AUTH task (card add) and the TERMINAL
 * task (password / card commands). Recursive, created in app_store_init()
 * before any of the locked functions can run. */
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

/* Page-wise EEPROM write: AT24C02 page is 8 bytes, base address 96 is page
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
    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.magic0 = 'S';
    s_cfg.magic1 = 'L';
    s_cfg.version = 1;
    s_cfg.card_count = 0;
    memcpy(s_cfg.pwd, APP_PWD_DEFAULT, APP_PWD_LEN);
}

void app_store_init(void)
{
    uint8_t raw[sizeof(app_store_data_t)];

    /* create the mutex first: init runs single-threaded at boot, but the
     * locked public functions must never see a NULL handle afterwards */
    if(s_store_mtx == NULL) {
        s_store_mtx = xSemaphoreCreateRecursiveMutex();
    }

    AT24CXX_Init();
    delay_ms(5);

    AT24CXX_Read(APP_STORE_BASE_ADDR, raw, (uint16_t)sizeof(raw));
    memcpy(&s_cfg, raw, sizeof(raw));

    if(s_cfg.magic0 == 'S' && s_cfg.magic1 == 'L' && s_cfg.version == 1 &&
       s_cfg.card_count <= APP_CARD_MAX &&
       s_cfg.checksum == calc_checksum(&s_cfg) &&
       pwd_is_valid(s_cfg.pwd)) {
        s_present = 1;
        return;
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
    uint8_t i;

    for(i = 0; i < s_cfg.card_count && i < APP_CARD_MAX; i++) {
        if(memcmp(s_cfg.cards[i], uid, 4) == 0) {
            return 1;
        }
    }
    return 0;
}

uint8_t app_store_card_add(const uint8_t uid[4])
{
    uint8_t ok = 0;

    store_lock();
    if(!app_store_card_exists(uid) && s_cfg.card_count < APP_CARD_MAX) {
        memcpy(s_cfg.cards[s_cfg.card_count], uid, 4);
        s_cfg.card_count++;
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
            memcpy(s_cfg.cards[i], s_cfg.cards[i + 1u], 4);
        }
        s_cfg.card_count--;
        memset(s_cfg.cards[s_cfg.card_count], 0, 4);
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
