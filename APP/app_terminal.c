#include "app_terminal.h"
#include "board_config.h"
#include "bsp_tick.h"
#include "usart.h"
#include "app_events.h"
#include "app_store.h"
#include "app_auth.h"
#include "app_env.h"
#include "door_fsm.h"
#include "bsp_rtc.h"
#include "zw101.h"
#include "app_cloud.h"
#include "app_strings_gbk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "app_log.h"

/* USART1 interactive terminal - Chinese multi-level numbered menu over GBK.
 * Main menu: 1 lock, 2 cards, 3 fingerprints, 4 system, 5 cloud.
 * Inside a submenu 0 returns to the main menu.  Name prompts accept GBK
 * double-byte characters (max 8 bytes = 4 Chinese chars); 0 skips/cancels.
 * A few legacy ASCII words (help/status/open/close/env/time/version/reset/
 * cancel) are still accepted silently; their replies are Chinese as well. */

#define TERM_LINE_MAX       63u
#define FP_NAME_WAIT_MS     30000u
#define TERM_MENU_REFRESH_MS 120u   /* debounce before re-showing the menu */

/* ---- current menu -------------------------------------------------------- */
#define MENU_MAIN           0u
#define MENU_LOCK           1u
#define MENU_CARD           2u
#define MENU_FP             3u
#define MENU_SYS            4u
#define MENU_CLOUD          5u

/* ---- pending prompt ------------------------------------------------------ */
#define EXP_NONE            0u
#define EXP_PWD             1u
#define EXP_TIME            2u
#define EXP_CARD_DEL        3u
#define EXP_FP_DEL          4u
#define EXP_CARD_NAME       5u
#define EXP_FP_NAME         6u
#define EXP_CARD_RENAME_IDX 7u
#define EXP_CARD_RENAME_NAME 8u
#define EXP_FP_RENAME_PAGE  9u
#define EXP_FP_RENAME_NAME  10u

static char     s_line[TERM_LINE_MAX + 1u];
static uint8_t  s_len = 0u;
static uint8_t  s_esc = 0u;         /* 0 none, 1 got ESC, 2 got ESC [ */
static uint8_t  s_menu = MENU_MAIN;
static uint8_t  s_expect = EXP_NONE;
static uint32_t s_expect_t0 = 0u;
static uint8_t  s_pending_card_idx = 0u;
static uint16_t s_pending_fp_page = 0u;
static volatile uint8_t  s_menu_dirty = 0u;      /* menu re-show requested */
static volatile uint32_t s_menu_dirty_t0 = 0u;   /* time of the last request */

static const char *skip_spaces(const char *s)
{
    while(*s == ' ') {
        s++;
    }
    return s;
}

static void term_prompt(void)
{
    printf(TXT_TERM_PROMPT);
}

static void show_current_menu(void)
{
    s_menu_dirty = 0u;
    switch(s_menu) {
    case MENU_LOCK:  printf("%s", TXT_MENU_LOCK);  break;
    case MENU_CARD:  printf("%s", TXT_MENU_CARD);  break;
    case MENU_FP:    printf("%s", TXT_MENU_FP);    break;
    case MENU_SYS:   printf("%s", TXT_MENU_SYS);   break;
    case MENU_CLOUD: printf("%s", TXT_MENU_CLOUD); break;
    default:         printf("%s", TXT_MENU_MAIN);  break;
    }
}

void terminal_menu_refresh(void)
{
    uint32_t now = bsp_tick_ms();

    taskENTER_CRITICAL();
    s_menu_dirty_t0 = now;
    s_menu_dirty = 1u;
    taskEXIT_CRITICAL();
}

static void go_main_menu(void)
{
    s_menu = MENU_MAIN;
    show_current_menu();
}

static const char *last_src_text(uint8_t src)
{
    return (src == SRC_NONE) ? TXT_SRC_NONE : door_src_name_cn(src);
}

/* ------------------------------------------------------------------ names */
/* Parse a name from a terminal line.  Accepts printable ASCII (0x21..0x7E)
 * and GBK double-byte pairs, total <= APP_NAME_LEN bytes.
 * Returns 1 ok, 0 empty, -1 invalid. */
static int name_parse(const char *arg, uint8_t out[APP_NAME_LEN])
{
    const char *s = arg;
    size_t n;
    size_t i = 0u;
    size_t o = 0u;
    uint8_t tmp[APP_NAME_LEN];

    while(*s == ' ') {
        s++;
    }
    n = strlen(s);
    while(n > 0u && s[n - 1u] == ' ') {
        n--;
    }
    if(n == 0u) {
        return 0;
    }
    if(n > APP_NAME_LEN) {
        return -1;
    }
    while(i < n) {
        uint8_t c = (uint8_t)s[i];
        if(c < 0x80u) {
            if(c < 0x21u || c > 0x7Eu) {
                return -1;
            }
            tmp[o++] = c;
            i++;
        } else {
            uint8_t t;
            if(i + 1u >= n) {
                return -1;
            }
            t = (uint8_t)s[i + 1u];
            if(c < 0x81u || c > 0xFEu || t < 0x40u || t > 0xFEu || t == 0x7Fu) {
                return -1;
            }
            tmp[o++] = c;
            tmp[o++] = t;
            i += 2u;
        }
    }
    if(o == 0u) {
        return 0;
    }
    memset(out, 0, APP_NAME_LEN);
    memcpy(out, tmp, o);
    return 1;
}

/* Zero-padded 8-byte name -> NUL terminated C string. */
static void name_to_cstr(const uint8_t name[APP_NAME_LEN], char out[APP_NAME_LEN + 1u])
{
    memcpy(out, name, APP_NAME_LEN);
    out[APP_NAME_LEN] = '\0';
}

/* ------------------------------------------------------------ basic views */
static void show_time(void)
{
    uint8_t hh = 0, mm = 0, ss = 0;

    if(bsp_rtc_get(&hh, &mm, &ss)) {
        printf(TXT_TIME_NOW "\r\n", (unsigned)hh, (unsigned)mm, (unsigned)ss);
    } else {
        printf(TXT_TIME_FAIL "\r\n");
    }
}

static void show_env(void)
{
    int16_t t = 0, h = 0;
    uint8_t env = app_env_get(&t, &h);

    if(env & 1u) {
        printf(TXT_ST_TEMP "\r\n", (int)(t / 10), (int)(t % 10));
    } else {
        printf(TXT_ST_TEMP_NA "\r\n");
    }
    if(env & 2u) {
        printf(TXT_ST_HUM "\r\n", (int)(h / 10), (int)(h % 10));
    } else {
        printf(TXT_ST_HUM_NA "\r\n");
    }
}

static void print_status(void)
{
    uint32_t now = bsp_tick_ms();

    if(door_get_state() == DOOR_OPEN) {
        uint32_t rem = door_get_remain_ms(now);
        printf(TXT_ST_OPEN "\r\n", last_src_text(door_get_last_src()),
               (unsigned)(rem / 1000u), (unsigned)((rem % 1000u) / 100u),
               (unsigned)(now / 1000u));
    } else {
        printf(TXT_ST_LOCKED "\r\n", last_src_text(door_get_last_src()),
               (unsigned)(now / 1000u));
    }
    printf(TXT_ST_INFO "\r\n",
           (unsigned)app_store_card_count(), (unsigned)APP_CARD_MAX,
           app_auth_fp_enroll_active() ? TXT_ST_FP_ENROLL : TXT_ST_IDLE,
           app_store_is_present() ? TXT_ST_EE_OK : TXT_ST_EE_BAD);
    printf(TXT_ST_CLOUD "\r\n", app_cloud_is_online() ? TXT_CLOUD_ON : TXT_CLOUD_OFF);
    show_env();
    show_time();
}

/* ------------------------------------------------------------ card views */
static void card_list(void)
{
    uint8_t n = app_store_card_count();
    uint8_t i;

    printf(TXT_CARD_LIST_HEAD "\r\n", (unsigned)n);
    if(n == 0u) {
        printf(TXT_CARD_EMPTY "\r\n");
        return;
    }
    for(i = 0; i < n; i++) {
        const uint8_t *u = app_store_card_get(i);
        if(u != NULL) {
            uint8_t nm[APP_NAME_LEN];
            char ns[APP_NAME_LEN + 1u];

            (void)app_store_card_name_copy(i, nm);
            name_to_cstr(nm, ns);
            printf(TXT_CARD_LIST_ITEM, (unsigned)(i + 1u),
                   u[0], u[1], u[2], u[3],
                   (ns[0] != '\0') ? ns : TXT_NAME_NONE);
        }
    }
}

/* ------------------------------------------------------ fingerprint views */
static void fp_show_count(void)
{
    uint16_t cnt = 0;
    zw_result_t r;

    if(app_auth_fp_enroll_active()) {
        printf(TXT_FP_HELPER_BUSY "\r\n");
        return;
    }
    r = zw101_get_count(&cnt);
    if(r == ZW_OK) {
        printf(TXT_FP_COUNT "\r\n", (unsigned)cnt);
    } else {
        printf(TXT_FP_COUNT_FAIL "\r\n", (int)r);
    }
}

static void fp_delete_all(void)
{
    zw_result_t r;

    if(app_auth_fp_enroll_active()) {
        printf(TXT_FP_HELPER_BUSY "\r\n");
        return;
    }
    r = zw101_delete_all();
    if(r == ZW_OK) {
        app_store_fp_name_clear();
        printf(TXT_FP_DEL_OK "\r\n");
    } else {
        printf(TXT_FP_DEL_FAIL "\r\n", (int)r);
    }
}

static void fp_names_list(void)
{
    uint8_t i;
    uint8_t printed = 0u;

    printf(TXT_FP_NAMES_HEAD "\r\n", (unsigned)app_store_fp_name_count());
    for(i = 0; i < APP_FP_NAME_MAX; i++) {
        uint16_t page = 0;
        uint8_t nm[APP_NAME_LEN];
        char ns[APP_NAME_LEN + 1u];

        if(app_store_fp_name_get_idx(i, &page, nm)) {
            name_to_cstr(nm, ns);
            printf(TXT_FP_NAMES_ITEM, (unsigned)page,
                   (ns[0] != '\0') ? ns : TXT_NAME_NONE);
            printed++;
        }
    }
    if(printed == 0u) {
        printf(TXT_FP_NAMES_EMPTY "\r\n");
    }
}

/* ------------------------------------------------------------- cloud view */
static void cloud_show_status(void)
{
    app_cloud_status_t st;

    app_cloud_get_status(&st);
    printf(TXT_CLOUD_STATE "\r\n",
           st.wifi_ok ? TXT_CLOUD_WIFI_ON : TXT_CLOUD_WIFI_OFF,
           st.mqtt_ok ? TXT_CLOUD_ON : TXT_CLOUD_OFF);
    printf(TXT_CLOUD_STAT "\r\n",
           (unsigned long)st.tx_ok, (unsigned long)st.tx_fail,
           (unsigned)st.queue_len);
    printf(TXT_CLOUD_LAST "\r\n", (st.last_msg[0] != '\0') ? st.last_msg : TXT_CLOUD_NONE);
    printf(TXT_CLOUD_TOPICS "\r\n", BEMFA_TOPIC_DOOR, BEMFA_TOPIC_ENV);
}

/* ------------------------------------------------------------ actions ---- */
static void req_open(void)
{
    if(app_event_post(EVT_UNLOCK_REQ, SRC_TERMINAL)) {
        printf(TXT_CMD_OPEN_REQ "\r\n");
    }
}

static void req_close(void)
{
    if(app_event_post(EVT_LOCK_REQ, SRC_TERMINAL)) {
        printf(TXT_CMD_CLOSE_REQ "\r\n");
    }
}

static void do_cancel(void)
{
    uint8_t done = 0;

    if(app_auth_fp_enroll_active()) {
        app_auth_fp_enroll_cancel();
        done = 1;
    }
    if(app_auth_card_learn_cancel()) {
        done = 1;
    }
    if(!done) {
        printf(TXT_CANCEL_NONE "\r\n");
    }
}

static void do_reset(void)
{
    printf(TXT_RESET "\r\n");
    NVIC_SystemReset();
}

/* ------------------------------------------------------------ menu logic -- */
/* Returns 1 when the current menu should be redrawn after this action
 * completes (0 when the menu was already printed or a prompt now waits for
 * user input). */
static int menu_exec(int sel)
{
    switch(s_menu) {
    case MENU_MAIN:
        switch(sel) {
        case 1: s_menu = MENU_LOCK;  show_current_menu(); return 0;
        case 2: s_menu = MENU_CARD;  show_current_menu(); return 0;
        case 3: s_menu = MENU_FP;    show_current_menu(); return 0;
        case 4: s_menu = MENU_SYS;   show_current_menu(); return 0;
        case 5: s_menu = MENU_CLOUD; show_current_menu(); return 0;
        case 0: show_current_menu(); return 0;
        default: printf(TXT_INV_INPUT "\r\n"); return 1;
        }

    case MENU_LOCK:
        switch(sel) {
        case 1: print_status(); return 1;
        case 2: req_open(); return 1;
        case 3: req_close(); return 1;
        case 0: go_main_menu(); return 0;
        default: printf(TXT_INV_INPUT "\r\n"); return 1;
        }

    case MENU_CARD:
        switch(sel) {
        case 1:
            card_list();
            return 1;
        case 2:
            if(app_auth_card_learn_active()) {
                printf(TXT_CARD_LEARN_ALREADY "\r\n");
                return 1;
            }
            if(app_store_card_count() >= APP_CARD_MAX) {
                printf(TXT_CARD_LEARN_FULL "\r\n", (unsigned)APP_CARD_MAX);
                return 1;
            }
            s_expect = EXP_CARD_NAME;
            s_expect_t0 = bsp_tick_ms();
            printf(TXT_NAME_PROMPT_CARD);
            return 0;
        case 3:
            if(app_store_card_count() == 0u) {
                printf(TXT_CARD_EMPTY "\r\n");
                return 1;
            }
            s_expect = EXP_CARD_RENAME_IDX;
            s_expect_t0 = bsp_tick_ms();
            printf(TXT_CARD_RENAME_PROMPT, (unsigned)app_store_card_count());
            return 0;
        case 4:
            if(app_store_card_count() == 0u) {
                printf(TXT_CARD_EMPTY "\r\n");
                return 1;
            }
            s_expect = EXP_CARD_DEL;
            s_expect_t0 = bsp_tick_ms();
            printf(TXT_CARD_DEL_PROMPT, (unsigned)app_store_card_count());
            return 0;
        case 5:
            app_store_card_clear();
            printf(TXT_CARD_CLEAR_OK "\r\n");
            return 1;
        case 0:
            go_main_menu();
            return 0;
        default:
            printf(TXT_INV_INPUT "\r\n");
            return 1;
        }

    case MENU_FP:
        switch(sel) {
        case 1:
            fp_names_list();
            return 1;
        case 2:
            if(app_auth_fp_enroll_active()) {
                printf(TXT_FP_ENROLL_BUSY "\r\n");
                return 1;
            }
            app_auth_fp_enroll_begin();
            /* enrollment started: wait for the finger prompts, no menu yet */
            return (app_auth_fp_enroll_active() != 0u) ? 0 : 1;
        case 3:
            if(app_auth_fp_enroll_active()) {
                printf(TXT_FP_HELPER_BUSY "\r\n");
                return 1;
            }
            s_expect = EXP_FP_RENAME_PAGE;
            s_expect_t0 = bsp_tick_ms();
            printf(TXT_FP_RENAME_PAGE_PROMPT);
            return 0;
        case 4:
            fp_show_count();
            return 1;
        case 5:
            if(app_auth_fp_enroll_active()) {
                printf(TXT_FP_HELPER_BUSY "\r\n");
                return 1;
            }
            s_expect = EXP_FP_DEL;
            s_expect_t0 = bsp_tick_ms();
            printf(TXT_FP_DEL_CONFIRM "\r\n");
            return 0;
        case 0:
            go_main_menu();
            return 0;
        default:
            printf(TXT_INV_INPUT "\r\n");
            return 1;
        }

    case MENU_SYS:
        switch(sel) {
        case 1:
            s_expect = EXP_PWD;
            s_expect_t0 = bsp_tick_ms();
            printf(TXT_PWD_PROMPT);
            return 0;
        case 2: show_time(); return 1;
        case 3:
            s_expect = EXP_TIME;
            s_expect_t0 = bsp_tick_ms();
            printf(TXT_TIME_PROMPT);
            return 0;
        case 4: show_env(); return 1;
        case 5: printf(TXT_VER "\r\n", FW_VERSION_STR); return 1;
        case 6: do_cancel(); return 1;
        case 7: do_reset(); return 0;
        case 0: go_main_menu(); return 0;
        default: printf(TXT_INV_INPUT "\r\n"); return 1;
        }

    case MENU_CLOUD:
        switch(sel) {
        case 1: cloud_show_status(); return 1;
        case 2:
            app_cloud_publish_env_now();
            printf(TXT_CLOUD_ENV_MANUAL "\r\n");
            return 1;
        case 3:
            app_cloud_request_reconnect();
            printf(TXT_CLOUD_RECONN_REQ "\r\n");
            return 1;
        case 0: go_main_menu(); return 0;
        default: printf(TXT_INV_INPUT "\r\n"); return 1;
        }

    default:
        s_menu = MENU_MAIN;
        show_current_menu();
        return 0;
    }
}

/* Returns 1 when the line was consumed by the pending prompt. */
static int handle_expect(const char *arg)
{
    switch(s_expect) {
    case EXP_PWD: {
        uint8_t pwd[APP_PWD_LEN];
        uint8_t i;
        size_t n = strlen(arg);

        s_expect = EXP_NONE;
        if(strcmp(arg, "0") == 0) {
            printf(TXT_PWD_CANCEL "\r\n");
            return 1;
        }
        if(n != APP_PWD_LEN) {
            printf(TXT_PWD_BAD "\r\n");
            return 1;
        }
        for(i = 0; i < APP_PWD_LEN; i++) {
            if(arg[i] < '0' || arg[i] > '9') {
                printf(TXT_PWD_BAD "\r\n");
                return 1;
            }
            pwd[i] = (uint8_t)arg[i];
        }
        if(app_store_set_pwd(pwd)) {
            printf(TXT_PWD_OK "\r\n");
        } else {
            printf(TXT_PWD_BAD "\r\n");
        }
        return 1;
    }
    case EXP_TIME: {
        unsigned h = 0, m = 0, s = 0;
        char extra = 0;

        s_expect = EXP_NONE;
        if(strcmp(arg, "0") == 0) {
            printf(TXT_TIME_CANCEL "\r\n");
            return 1;
        }
        if(sscanf(arg, "%u:%u:%u%c", &h, &m, &s, &extra) != 3 ||
           h > 23u || m > 59u || s > 59u) {
            printf(TXT_TIME_SET_BAD "\r\n");
            return 1;
        }
        if(bsp_rtc_set((uint8_t)h, (uint8_t)m, (uint8_t)s)) {
            printf(TXT_TIME_SET_OK "\r\n", h, m, s);
        } else {
            printf(TXT_TIME_SET_BAD "\r\n");
        }
        return 1;
    }
    case EXP_CARD_DEL: {
        char *endp = 0;
        long idx;

        s_expect = EXP_NONE;
        if(strcmp(arg, "0") == 0) {
            printf(TXT_CARD_DEL_CANCEL "\r\n");
            return 1;
        }
        idx = strtol(arg, &endp, 10);
        if(endp == arg || *endp != '\0' || idx < 1 ||
           idx > (long)app_store_card_count()) {
            printf(TXT_CARD_DEL_BAD "\r\n");
            return 1;
        }
        if(app_store_card_del((uint8_t)(idx - 1))) {
            printf(TXT_CARD_DEL_OK "\r\n", (int)idx, (unsigned)app_store_card_count());
        } else {
            printf(TXT_CARD_DEL_BAD "\r\n");
        }
        return 1;
    }
    case EXP_FP_DEL:
        s_expect = EXP_NONE;
        if(strcmp(arg, "5") == 0) {
            fp_delete_all();
        } else {
            printf(TXT_FP_DEL_CANCEL "\r\n");
        }
        return 1;

    case EXP_CARD_NAME: {
        uint8_t name[APP_NAME_LEN];
        int r;

        if(strcmp(arg, "0") == 0) {
            s_expect = EXP_NONE;
            printf(TXT_CARD_NAME_SKIP "\r\n");
            app_auth_card_learn_begin(NULL);
            return 1;
        }
        r = name_parse(arg, name);
        if(r < 0) {
            s_expect_t0 = bsp_tick_ms();
            printf(TXT_NAME_BAD "\r\n");
            printf(TXT_NAME_PROMPT_CARD);
            return 1;
        }
        if(r == 0) {
            s_expect_t0 = bsp_tick_ms();
            printf(TXT_NAME_EMPTY "\r\n");
            printf(TXT_NAME_PROMPT_CARD);
            return 1;
        }
        s_expect = EXP_NONE;
        app_auth_card_learn_begin(name);
        return 1;
    }
    case EXP_FP_NAME: {
        uint8_t name[APP_NAME_LEN];
        char ns[APP_NAME_LEN + 1u];
        int r;

        if(strcmp(arg, "0") == 0) {
            s_expect = EXP_NONE;
            printf(TXT_FP_NAME_SKIP "\r\n");
            return 1;
        }
        r = name_parse(arg, name);
        if(r < 0) {
            s_expect_t0 = bsp_tick_ms();
            printf(TXT_NAME_BAD "\r\n");
            printf(TXT_NAME_PROMPT_FP);
            return 1;
        }
        if(r == 0) {
            s_expect_t0 = bsp_tick_ms();
            printf(TXT_NAME_EMPTY "\r\n");
            printf(TXT_NAME_PROMPT_FP);
            return 1;
        }
        s_expect = EXP_NONE;
        name_to_cstr(name, ns);
        if(app_store_fp_name_set(s_pending_fp_page, name)) {
            printf(TXT_FP_NAME_SAVED "\r\n", (unsigned)s_pending_fp_page, ns);
        } else {
            printf(TXT_FP_NAME_FULL "\r\n");
        }
        return 1;
    }
    case EXP_CARD_RENAME_IDX: {
        char *endp = 0;
        long idx;

        if(strcmp(arg, "0") == 0) {
            s_expect = EXP_NONE;
            printf(TXT_RENAME_CANCEL "\r\n");
            return 1;
        }
        idx = strtol(arg, &endp, 10);
        if(endp == arg || *endp != '\0' || idx < 1 ||
           idx > (long)app_store_card_count()) {
            s_expect_t0 = bsp_tick_ms();
            printf(TXT_CARD_RENAME_BAD "\r\n");
            printf(TXT_CARD_RENAME_PROMPT, (unsigned)app_store_card_count());
            return 1;
        }
        s_pending_card_idx = (uint8_t)(idx - 1);
        s_expect = EXP_CARD_RENAME_NAME;
        s_expect_t0 = bsp_tick_ms();
        printf(TXT_NAME_PROMPT_RENAME);
        return 1;
    }
    case EXP_CARD_RENAME_NAME: {
        uint8_t name[APP_NAME_LEN];
        char ns[APP_NAME_LEN + 1u];
        int r;

        if(strcmp(arg, "0") == 0) {
            s_expect = EXP_NONE;
            printf(TXT_RENAME_CANCEL "\r\n");
            return 1;
        }
        r = name_parse(arg, name);
        if(r < 0) {
            s_expect_t0 = bsp_tick_ms();
            printf(TXT_NAME_BAD "\r\n");
            printf(TXT_NAME_PROMPT_RENAME);
            return 1;
        }
        if(r == 0) {
            s_expect_t0 = bsp_tick_ms();
            printf(TXT_NAME_EMPTY "\r\n");
            printf(TXT_NAME_PROMPT_RENAME);
            return 1;
        }
        s_expect = EXP_NONE;
        name_to_cstr(name, ns);
        if(app_store_card_set_name(s_pending_card_idx, name)) {
            printf(TXT_CARD_RENAME_OK "\r\n", (unsigned)(s_pending_card_idx + 1u), ns);
        } else {
            printf(TXT_CARD_RENAME_BAD "\r\n");
        }
        return 1;
    }
    case EXP_FP_RENAME_PAGE: {
        char *endp = 0;
        long v;

        if(arg[0] == 'c' || arg[0] == 'C') {
            s_expect = EXP_NONE;
            printf(TXT_RENAME_CANCEL "\r\n");
            return 1;
        }
        v = strtol(arg, &endp, 10);
        if(endp == arg || *endp != '\0' || v < 0 || v > 65535) {
            s_expect_t0 = bsp_tick_ms();
            printf(TXT_FP_RENAME_BAD "\r\n");
            printf(TXT_FP_RENAME_PAGE_PROMPT);
            return 1;
        }
        s_pending_fp_page = (uint16_t)v;
        s_expect = EXP_FP_RENAME_NAME;
        s_expect_t0 = bsp_tick_ms();
        printf(TXT_NAME_PROMPT_RENAME);
        return 1;
    }
    case EXP_FP_RENAME_NAME: {
        uint8_t name[APP_NAME_LEN];
        char ns[APP_NAME_LEN + 1u];
        int r;

        if(strcmp(arg, "0") == 0) {
            s_expect = EXP_NONE;
            printf(TXT_RENAME_CANCEL "\r\n");
            return 1;
        }
        r = name_parse(arg, name);
        if(r < 0) {
            s_expect_t0 = bsp_tick_ms();
            printf(TXT_NAME_BAD "\r\n");
            printf(TXT_NAME_PROMPT_RENAME);
            return 1;
        }
        if(r == 0) {
            s_expect_t0 = bsp_tick_ms();
            printf(TXT_NAME_EMPTY "\r\n");
            printf(TXT_NAME_PROMPT_RENAME);
            return 1;
        }
        s_expect = EXP_NONE;
        name_to_cstr(name, ns);
        if(app_store_fp_name_set(s_pending_fp_page, name)) {
            printf(TXT_FP_RENAME_OK "\r\n", (unsigned)s_pending_fp_page, ns);
        } else {
            printf(TXT_FP_NAME_FULL "\r\n");
        }
        return 1;
    }
    default:
        s_expect = EXP_NONE;
        return 0;
    }
}

static void legacy_command(const char *s)
{
    char buf[16];
    size_t i = 0;
    const char *p = s;

    /* first token, lower-cased, max 15 chars */
    while(*p != '\0' && *p != ' ' && i < 15u) {
        char c = *p++;
        if(c >= 'A' && c <= 'Z') {
            c = (char)(c - 'A' + 'a');
        }
        buf[i++] = c;
    }
    buf[i] = '\0';
    while(*p == ' ') {
        p++;
    }
    if(*p != '\0') {
        printf(TXT_INV_INPUT "\r\n");
        return;
    }

    if(strcmp(buf, "help") == 0 || strcmp(buf, "menu") == 0) {
        go_main_menu();
    } else if(strcmp(buf, "status") == 0) {
        print_status();
        terminal_menu_refresh();
    } else if(strcmp(buf, "open") == 0) {
        req_open();
        terminal_menu_refresh();
    } else if(strcmp(buf, "close") == 0 || strcmp(buf, "lock") == 0) {
        req_close();
        terminal_menu_refresh();
    } else if(strcmp(buf, "env") == 0) {
        show_env();
        terminal_menu_refresh();
    } else if(strcmp(buf, "time") == 0) {
        show_time();
        terminal_menu_refresh();
    } else if(strcmp(buf, "version") == 0) {
        printf(TXT_VER "\r\n", FW_VERSION_STR);
        terminal_menu_refresh();
    } else if(strcmp(buf, "reset") == 0) {
        do_reset();
    } else if(strcmp(buf, "cancel") == 0) {
        do_cancel();
        terminal_menu_refresh();
    } else {
        printf(TXT_INV_INPUT "\r\n");
        terminal_menu_refresh();
    }
}

static void process_line(char *line)
{
    char *s = (char *)skip_spaces(line);
    char *endp = 0;
    long v;

    if(s_expect != EXP_NONE) {
        if(handle_expect(s)) {
            /* the prompt finished: re-show the menu unless the next prompt is
             * already waiting or a card/fingerprint enrollment is running */
            if(s_expect == EXP_NONE && !app_auth_card_learn_active() &&
               !app_auth_fp_enroll_active()) {
                terminal_menu_refresh();
            }
            return;
        }
    }
    if(*s == '\0') {
        return;
    }
    v = strtol(s, &endp, 10);
    if(endp != s && *endp == '\0') {
        if(menu_exec((int)v) != 0) {
            terminal_menu_refresh();
        }
        return;
    }
    legacy_command(s);
}

void terminal_init(void)
{
    s_len = 0u;
    s_line[0] = '\0';
    s_esc = 0u;
    s_expect = EXP_NONE;
    s_menu = MENU_MAIN;
    printf("\r\n");
    printf(TXT_TERM_BANNER "\r\n", FW_VERSION_STR);
    show_current_menu();
    term_prompt();
}

void terminal_task(uint32_t now_ms)
{
    int c;

    /* after a successful fingerprint enrollment the AUTH task leaves a
     * pending page id; ask for the owner name right here */
    if(s_expect == EXP_NONE) {
        uint16_t page = 0;
        if(app_auth_fp_take_name_pending(&page)) {
            s_pending_fp_page = page;
            s_expect = EXP_FP_NAME;
            s_expect_t0 = now_ms;
            printf(TXT_NAME_PROMPT_FP);
            return;
        }
    }
    if(s_expect == EXP_FP_NAME && (uint32_t)(now_ms - s_expect_t0) >= FP_NAME_WAIT_MS) {
        s_expect = EXP_NONE;
        printf("\r\n");
        printf(TXT_FP_NAME_TIMEOUT "\r\n");
        terminal_menu_refresh();
    }

    /* Re-show the current menu after an operation finished (debounced so the
     * log burst of one action lands above the menu).  Never interrupt a
     * pending prompt or a half-typed command line. */
    if(s_menu_dirty != 0u && s_expect == EXP_NONE && s_len == 0u &&
       (uint32_t)(now_ms - s_menu_dirty_t0) >= TERM_MENU_REFRESH_MS) {
        printf("\r\n");
        show_current_menu();
        term_prompt();
    }

    while((c = usart1_getc()) >= 0) {
        uint8_t ch = (uint8_t)c;

        /* swallow ANSI escape sequences (arrow keys etc.) */
        if(s_esc == 1u) {
            s_esc = (ch == '[') ? 2u : 0u;
            continue;
        }
        if(s_esc == 2u) {
            if(ch >= 0x40u && ch <= 0x7Eu) {
                s_esc = 0u;
            }
            continue;
        }
        if(ch == 0x1Bu) {
            s_esc = 1u;
            continue;
        }

        if(ch == '\r' || ch == '\n') {
            printf("\r\n");
            s_line[s_len] = '\0';
            if(s_len > 0u) {
                process_line(s_line);
            }
            s_len = 0u;
            if(s_expect == EXP_NONE && s_menu_dirty == 0u) {
                term_prompt();
            }
            /* One command per call: slow queries (menu 3-4 / 3-5 block on the
             * fingerprint module for up to ~1.2 s) return to the task loop so
             * the watchdog heartbeat is bumped. */
            return;
        } else if(ch == 0x08u || ch == 0x7Fu) {
            if(s_len > 0u) {
                if(s_len >= 2u && (uint8_t)s_line[s_len - 1u] >= 0x80u &&
                   (uint8_t)s_line[s_len - 2u] >= 0x81u) {
                    s_len = (uint8_t)(s_len - 2u);      /* one GBK character */
                    printf("\b \b\b \b");
                } else {
                    s_len--;
                    printf("\b \b");
                }
            }
        } else if(ch >= 0x20u) {
            /* printable ASCII + GBK lead/trail bytes for Chinese names */
            if(s_len < TERM_LINE_MAX) {
                s_line[s_len++] = (char)ch;
                putchar((int)ch);           /* local echo */
            }
        }
    }
}
