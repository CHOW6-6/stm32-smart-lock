#include "app_auth.h"
#include "board_config.h"
#include "bsp_tick.h"
#include "app_events.h"
#include "app_store.h"
#include "keypad.h"
#include "mfrc522.h"
#include "zw101.h"
#include "door_fsm.h"
#include "beep.h"
#include "app_oled.h"
#include "ui_strings.h"
#include "app_strings_gbk.h"
#include "app_terminal.h"
#include <stdio.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "app_log.h"

#define HINT_HOLD_MS            1800u
#define RFID_POLL_MS            120u
#define RFID_HOLDOFF_MS         600u
#define CARD_LEARN_TIMEOUT_MS   15000u
#define FP_COOLDOWN_MS          3000u
#define FP_ERR_COOLDOWN_MS      1200u

static uint8_t  s_pwd_buf[APP_PWD_LEN];
static uint8_t  s_pwd_len = 0;
static uint8_t  s_fail_cnt = 0;
static uint32_t s_lockout_until = 0;

static char     s_hint[17];
static uint32_t s_hint_until = 0;

static uint32_t s_last_rfid_poll = 0;
static uint32_t s_rfid_ignore_until = 0;
static uint8_t  s_card_learn = 0;
static uint32_t s_card_learn_start = 0;
static uint8_t  s_card_learn_name[APP_NAME_LEN];

static uint8_t  s_fp_ready = 0;
static uint8_t  s_fp_enroll = 0;
static uint8_t  s_fp_stage_done = 0xFF;
static uint32_t s_fp_cooldown_until = 0;
static uint16_t s_fp_name_pending = 0;   /* page id + 1, 0 = none */

/* The hint buffer is written here (AUTH task) and copied out by the OLED task
 * through app_auth_get_oled_hint(); both sides use a short critical section
 * so the OLED never sees a half-updated string. */
static void set_hint(const char *msg, uint32_t now_ms)
{
    taskENTER_CRITICAL();
    strncpy(s_hint, msg, 16);
    s_hint[16] = '\0';
    s_hint_until = now_ms + HINT_HOLD_MS;
    taskEXIT_CRITICAL();
}

static uint8_t in_lockout(uint32_t now_ms)
{
    if(s_lockout_until != 0 && (int32_t)(s_lockout_until - now_ms) > 0) {
        return 1;
    }
    if(s_lockout_until != 0) {
        s_lockout_until = 0;      /* lockout expired */
    }
    return 0;
}

/* ------------------------------------------------------------------ keypad */
static void pwd_check(uint32_t now_ms)
{
    const uint8_t *ref = app_store_pwd();

    if(memcmp(s_pwd_buf, ref, APP_PWD_LEN) == 0) {
        s_pwd_len = 0;
        s_fail_cnt = 0;
        set_hint("PWD OK", now_ms);
        printf(TXT_AUTH_PWD_OK "\r\n");
        app_event_post(EVT_UNLOCK_REQ, SRC_KEYPAD);
    } else {
        uint8_t i;

        s_pwd_len = 0;
        s_fail_cnt++;
        for(i = 0; i < APP_PWD_LEN; i++) {
            s_pwd_buf[i] = 0;
        }
        printf(TXT_AUTH_PWD_WRONG "\r\n",
               (unsigned)s_fail_cnt, (unsigned)APP_PWD_MAX_FAIL);
        if(s_fail_cnt >= APP_PWD_MAX_FAIL) {
            s_fail_cnt = 0;
            s_lockout_until = now_ms + APP_PWD_LOCKOUT_MS;
            taskENTER_CRITICAL();
            s_hint[0] = '\0';
            taskEXIT_CRITICAL();
            printf(TXT_AUTH_PWD_LOCK "\r\n",
                   (unsigned)APP_PWD_MAX_FAIL,
                   (unsigned)(APP_PWD_LOCKOUT_MS / 1000u));
        } else {
            set_hint("PWD ERR", now_ms);
        }
        terminal_menu_refresh();
    }
}

static void keypad_task(uint32_t now_ms)
{
    char k = keypad_scan();

    if(k == 0) {
        return;
    }
    if(in_lockout(now_ms)) {
        return;
    }
    if(k >= '0' && k <= '9') {
        if(s_pwd_len < APP_PWD_LEN) {
            s_pwd_buf[s_pwd_len++] = (uint8_t)k;
        }
        if(s_pwd_len == APP_PWD_LEN) {
            pwd_check(now_ms);
        }
    } else if(k == '*') {
        s_pwd_len = 0;
    } else if(k == '#') {
        if(s_pwd_len == APP_PWD_LEN) {
            pwd_check(now_ms);
        } else {
            s_pwd_len = 0;      /* incomplete entry discarded, not counted as a failure */
        }
    }
    /* 'A'..'D' are reserved */
}

/* -------------------------------------------------------------------- RFID */
static void card_learn_finish(const char *msg)
{
    s_card_learn = 0;
    set_hint(msg, bsp_tick_ms());
    terminal_menu_refresh();
}

static void handle_card(const u8 uid[4], uint32_t now_ms)
{
    if(s_card_learn) {
        beep_once((uint16_t)BEEP_SWIPE_MS);   /* learn mode: single beep on every card read */
        if(app_store_card_exists(uid)) {
            printf(TXT_CARD_LEARN_DUP "\r\n");
            card_learn_finish("CARD DUP");
        } else if(app_store_card_add_named(uid, s_card_learn_name)) {
            char nb[APP_NAME_LEN + 1u];

            memcpy(nb, s_card_learn_name, APP_NAME_LEN);
            nb[APP_NAME_LEN] = '\0';
            printf(TXT_CARD_LEARN_ADDED "\r\n",
                   (unsigned)app_store_card_count(),
                   uid[0], uid[1], uid[2], uid[3],
                   (nb[0] != '\0') ? nb : TXT_NAME_NONE,
                   (unsigned)app_store_card_count());
            card_learn_finish("CARD ADDED");
        } else {
            printf(TXT_CARD_LEARN_FULL "\r\n", (unsigned)APP_CARD_MAX);
            card_learn_finish("CARD FULL");
        }
        return;
    }

    if(app_store_card_exists(uid)) {
        uint8_t idx = app_store_card_index(uid);

        beep_once((uint16_t)BEEP_SWIPE_MS);   /* recognised card: one short beep */
        printf(TXT_CARD_OK "\r\n", uid[0], uid[1], uid[2], uid[3]);
        set_hint("CARD OK", now_ms);
        app_event_post_id(EVT_UNLOCK_REQ, SRC_RFID, (uint16_t)idx);
    } else {
        uint32_t now_after;

        /* unrecognised card: three fast beeps, then the OLED big area shows
         * the Chinese "recognition error" message for OLED_ALERT_MS before
         * returning to the door state. */
        beep_triple((uint16_t)BEEP_ERR_ON_MS, (uint16_t)BEEP_ERR_OFF_MS);
        now_after = bsp_tick_ms();
        app_oled_show_alert(UI_STR_ERR_RECOG, now_after, (uint16_t)OLED_ALERT_MS);
        printf(TXT_CARD_DENY "\r\n", uid[0], uid[1], uid[2], uid[3]);
        set_hint("CARD DENY", now_after);
        terminal_menu_refresh();
    }
}

static void rfid_task(uint32_t now_ms)
{
    u8 uid[4] = {0, 0, 0, 0};
    u8 atqa[2] = {0, 0};

    if(bsp_tick_elapsed(&s_last_rfid_poll, RFID_POLL_MS) == 0) {
        return;
    }
    if((int32_t)(now_ms - s_rfid_ignore_until) < 0) {
        return;
    }
    /* fast poll: single REQA with an ~8 ms frame timer, REQA stays silent for
     * a card that was halted by MFRC522_Halt(), so one card opens the door once
     * and the main loop is not blocked when no card is present. */
    if(MFRC522_PollCard(uid, atqa) == MI_OK) {
        MFRC522_Halt();
        s_rfid_ignore_until = now_ms + RFID_HOLDOFF_MS;
        handle_card(uid, now_ms);
    }
}

/* ------------------------------------------------------------- fingerprint */
static void fp_task(uint32_t now_ms)
{
    zw_result_t r;

    if(!s_fp_ready) {
        return;
    }

    if(s_fp_enroll) {
        uint8_t stage;

        r = zw101_enroll_step();
        stage = zw101_enroll_stage();
        if(stage == 0u && r == ZW_IDLE) {
            /* driver state machine was reset externally (e.g. blocking helper) */
            s_fp_enroll = 0;
            printf(TXT_FP_ENROLL_ABORT "\r\n");
            terminal_menu_refresh();
            return;
        }
        if(stage != s_fp_stage_done) {
            s_fp_stage_done = stage;
            if(stage >= 1u && stage <= 5u) {
                printf(TXT_FP_ENROLL_STAGE "\r\n", (unsigned)stage);
                set_hint("FP ENROLL", now_ms);
            } else if(stage == 6u) {
                printf(TXT_FP_ENROLL_MERGE "\r\n");
            }
        }
        if(r == ZW_OK) {
            uint16_t page = zw101_last_page_id();

            printf(TXT_FP_ENROLL_OK "\r\n", (unsigned)page);
            s_fp_enroll = 0;
            taskENTER_CRITICAL();
            s_hint[0] = '\0';
            /* page + 1 (0 = none); the terminal task will prompt for the
             * owner name as soon as it sees this pending page id */
            s_fp_name_pending = (page < 0xFFFEu) ? (uint16_t)(page + 1u) : 0u;
            taskEXIT_CRITICAL();
            set_hint("FP ADDED", now_ms);
            if(s_fp_name_pending == 0u) {
                terminal_menu_refresh();
            }
        } else if(r == ZW_TIMEOUT || r == ZW_ERROR || r == ZW_FAIL) {
            printf(TXT_FP_ENROLL_FAIL "\r\n", (int)r);
            s_fp_enroll = 0;
            set_hint("FP ERROR", now_ms);
            terminal_menu_refresh();
        }
        return;
    }

    if((int32_t)(now_ms - s_fp_cooldown_until) < 0) {
        return;
    }

    r = zw101_identify_step();
    switch(r) {
    case ZW_OK:
        printf(TXT_FP_OK "\r\n",
               (unsigned)zw101_last_page_id(), (unsigned)zw101_last_score());
        set_hint("FP OK", now_ms);
        s_fp_cooldown_until = now_ms + FP_COOLDOWN_MS;
        app_event_post_id(EVT_UNLOCK_REQ, SRC_FP, (uint16_t)zw101_last_page_id());
        break;
    case ZW_FAIL:
        /* unknown finger (Search 0x09 not found, or GenChar refused): the
         * big OLED area shows the Chinese "recognition error" for
         * OLED_ALERT_MS, then returns to the current door state. The alert
         * pointer is the same constant as the RFID one, so repeated swipes
         * only extend s_alert_until without repainting the glyphs. */
        printf(TXT_FP_FAIL "\r\n");
        set_hint("FP FAIL", now_ms);
        app_oled_show_alert(UI_STR_ERR_RECOG, now_ms, (uint16_t)OLED_ALERT_MS);
        s_fp_cooldown_until = now_ms + FP_ERR_COOLDOWN_MS;
        terminal_menu_refresh();
        break;
    case ZW_TIMEOUT:
        printf(TXT_FP_TIMEOUT "\r\n");
        s_fp_cooldown_until = now_ms + FP_ERR_COOLDOWN_MS;
        terminal_menu_refresh();
        break;
    case ZW_ERROR:
        printf(TXT_FP_ERROR "\r\n");
        s_fp_cooldown_until = now_ms + FP_ERR_COOLDOWN_MS;
        terminal_menu_refresh();
        break;
    default:
        /* ZW_IDLE / ZW_BUSY / ZW_NOFINGER: normal while waiting for a finger */
        break;
    }
}

/* --------------------------------------------------------------- public API */
void app_auth_init(void)
{
    uint8_t i;

    s_pwd_len = 0;
    s_fail_cnt = 0;
    s_lockout_until = 0;
    s_hint[0] = '\0';
    s_hint_until = 0;
    s_last_rfid_poll = bsp_tick_ms();
    s_rfid_ignore_until = 0;
    s_card_learn = 0;
    memset(s_card_learn_name, 0, sizeof(s_card_learn_name));
    s_fp_enroll = 0;
    s_fp_stage_done = 0xFF;
    s_fp_cooldown_until = 0;
    s_fp_name_pending = 0;
    for(i = 0; i < APP_PWD_LEN; i++) {
        s_pwd_buf[i] = 0;
    }
}

void app_auth_set_fp_ready(uint8_t ready)
{
    s_fp_ready = ready ? 1u : 0u;
}

void app_auth_task(uint32_t now_ms)
{
    keypad_task(now_ms);
    rfid_task(now_ms);
    fp_task(now_ms);

    if(s_card_learn && (uint32_t)(now_ms - s_card_learn_start) >= CARD_LEARN_TIMEOUT_MS) {
        printf(TXT_CARD_LEARN_TIMEOUT "\r\n");
        s_card_learn = 0;
        terminal_menu_refresh();
    }
}

void app_auth_get_oled_hint(char out[17], uint32_t now_ms)
{
    taskENTER_CRITICAL();
    if(in_lockout(now_ms)) {
        uint32_t rem = (s_lockout_until - now_ms + 999u) / 1000u;
        sprintf(out, "LOCKED %us", (unsigned)rem);
    } else if(s_hint[0] != '\0' && (int32_t)(now_ms - s_hint_until) < 0) {
        strcpy(out, s_hint);
    } else if(s_pwd_len > 0) {
        uint8_t i;
        out[0] = 'P'; out[1] = 'W'; out[2] = ':'; out[3] = ' ';
        for(i = 0; i < s_pwd_len; i++) {
            out[4 + i] = '*';
        }
        out[4 + s_pwd_len] = '\0';
    } else {
        strcpy(out, "READY");
    }
    taskEXIT_CRITICAL();
}

void app_auth_card_learn_begin(const uint8_t name[APP_NAME_LEN])
{
    if(name != NULL) {
        memcpy(s_card_learn_name, name, APP_NAME_LEN);
    } else {
        memset(s_card_learn_name, 0, APP_NAME_LEN);
    }
    s_card_learn = 1;
    s_card_learn_start = bsp_tick_ms();
    printf(TXT_CARD_LEARN_START "\r\n");
}

uint8_t app_auth_card_learn_cancel(void)
{
    if(s_card_learn) {
        s_card_learn = 0;
        printf(TXT_CARD_LEARN_CANCEL "\r\n");
        return 1;
    }
    return 0;
}

uint8_t app_auth_card_learn_active(void)
{
    return s_card_learn;
}

void app_auth_fp_enroll_begin(void)
{
    if(!s_fp_ready) {
        printf(TXT_FP_NOT_READY "\r\n");
        return;
    }
    /* start the driver first, then publish the flag: if the AUTH task
     * preempts this TERMINAL-task call in between, fp_task's identify path
     * sees the driver already enrolling and returns ZW_BUSY instead of
     * treating a zero stage as an external abort. */
    zw101_enroll_begin();
    s_fp_stage_done = 0xFF;
    s_fp_enroll = 1;
    printf(TXT_FP_ENROLL_START "\r\n");
}

void app_auth_fp_enroll_cancel(void)
{
    if(s_fp_enroll) {
        zw101_enroll_cancel();
        s_fp_enroll = 0;
        printf(TXT_FP_ENROLL_CANCEL "\r\n");
    }
}

uint8_t app_auth_fp_enroll_active(void)
{
    return s_fp_enroll;
}

uint8_t app_auth_fp_take_name_pending(uint16_t *page_id)
{
    uint8_t ok = 0;

    taskENTER_CRITICAL();
    if(s_fp_name_pending != 0u) {
        if(page_id != NULL) {
            *page_id = (uint16_t)(s_fp_name_pending - 1u);
        }
        s_fp_name_pending = 0u;
        ok = 1;
    }
    taskEXIT_CRITICAL();
    return ok;
}

uint8_t app_auth_pwd_len(void)
{
    return s_pwd_len;
}
