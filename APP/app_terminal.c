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
#include "app_strings_gbk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "app_log.h"

/* USART1 interactive terminal - Chinese numbered menu over GBK text.
 * Input: type a menu number (0..17) and press Enter; digits only, so the
 * whole terminal is usable without typing any English word. A few legacy
 * ASCII words (help/status/open/close/env/version/reset/cancel) are still
 * accepted silently but their replies are Chinese as well. */

#define TERM_LINE_MAX   63u

#define EXP_NONE        0u
#define EXP_PWD         1u   /* waiting for new 6 digit password      */
#define EXP_TIME        2u   /* waiting for HH:MM:SS                  */
#define EXP_CARD_DEL    3u   /* waiting for card index to delete      */
#define EXP_FP_DEL      4u   /* waiting for "10" confirmation         */

static char    s_line[TERM_LINE_MAX + 1];
static uint8_t s_len = 0;
static uint8_t s_esc = 0;       /* 0 none, 1 got ESC, 2 got ESC [ */
static uint8_t s_expect = EXP_NONE;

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

static void show_menu(void)
{
    printf("%s", TXT_TERM_MENU);
}

static const char *last_src_text(uint8_t src)
{
    return (src == SRC_NONE) ? TXT_SRC_NONE : door_src_name_cn(src);
}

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
    show_env();
    show_time();
}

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
        if(u != 0) {
            printf(TXT_CARD_LIST_ITEM, (unsigned)(i + 1u), u[0], u[1], u[2], u[3]);
        }
    }
}

static void card_learn_start(void)
{
    if(app_auth_card_learn_active()) {
        printf(TXT_CARD_LEARN_ALREADY "\r\n");
        return;
    }
    app_auth_card_learn_begin();
}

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
        printf(TXT_FP_DEL_OK "\r\n");
    } else {
        printf(TXT_FP_DEL_FAIL "\r\n", (int)r);
    }
}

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

static void menu_exec(int sel)
{
    switch(sel) {
    case 0:
        show_menu();
        break;
    case 1:
        print_status();
        break;
    case 2:
        req_open();
        break;
    case 3:
        req_close();
        break;
    case 4:
        card_list();
        break;
    case 5:
        card_learn_start();
        break;
    case 6:
        if(app_store_card_count() == 0u) {
            printf(TXT_CARD_EMPTY "\r\n");
        } else {
            s_expect = EXP_CARD_DEL;
            printf(TXT_CARD_DEL_PROMPT, (unsigned)app_store_card_count());
        }
        break;
    case 7:
        app_store_card_clear();
        printf(TXT_CARD_CLEAR_OK "\r\n");
        break;
    case 8:
        if(app_auth_fp_enroll_active()) {
            printf(TXT_FP_ENROLL_BUSY "\r\n");
        } else {
            app_auth_fp_enroll_begin();
        }
        break;
    case 9:
        fp_show_count();
        break;
    case 10:
        if(app_auth_fp_enroll_active()) {
            printf(TXT_FP_HELPER_BUSY "\r\n");
        } else {
            s_expect = EXP_FP_DEL;
            printf(TXT_FP_DEL_CONFIRM "\r\n");
        }
        break;
    case 11:
        s_expect = EXP_PWD;
        printf(TXT_PWD_PROMPT);
        break;
    case 12:
        show_time();
        break;
    case 13:
        s_expect = EXP_TIME;
        printf(TXT_TIME_PROMPT);
        break;
    case 14:
        show_env();
        break;
    case 15:
        printf(TXT_VER "\r\n", FW_VERSION_STR);
        break;
    case 16:
        do_cancel();
        break;
    case 17:
        do_reset();
        break;
    default:
        printf(TXT_INV_INPUT "\r\n");
        break;
    }
}

/* Returns 1 when the line was consumed by the pending prompt. */
static int handle_expect(const char *arg)
{
    uint8_t cur = s_expect;

    switch(cur) {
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
        if(strcmp(arg, "10") == 0) {
            fp_delete_all();
        } else {
            printf(TXT_FP_DEL_CANCEL "\r\n");
        }
        return 1;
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
        show_menu();
    } else if(strcmp(buf, "status") == 0) {
        print_status();
    } else if(strcmp(buf, "open") == 0) {
        req_open();
    } else if(strcmp(buf, "close") == 0 || strcmp(buf, "lock") == 0) {
        req_close();
    } else if(strcmp(buf, "env") == 0) {
        show_env();
    } else if(strcmp(buf, "time") == 0) {
        show_time();
    } else if(strcmp(buf, "version") == 0) {
        printf(TXT_VER "\r\n", FW_VERSION_STR);
    } else if(strcmp(buf, "reset") == 0) {
        do_reset();
    } else if(strcmp(buf, "cancel") == 0) {
        do_cancel();
    } else {
        printf(TXT_INV_INPUT "\r\n");
    }
}

static void process_line(char *line)
{
    char *s = (char *)skip_spaces(line);
    char *endp = 0;
    long v;

    if(s_expect != EXP_NONE) {
        if(handle_expect(s)) {
            return;
        }
    }
    if(*s == '\0') {
        return;
    }
    /* pure decimal number in 0..17 -> numbered menu */
    v = strtol(s, &endp, 10);
    if(endp != s && *endp == '\0' && v >= 0 && v <= 17) {
        menu_exec((int)v);
        return;
    }
    legacy_command(s);
}

void terminal_init(void)
{
    s_len = 0;
    s_line[0] = '\0';
    s_esc = 0;
    s_expect = EXP_NONE;
    printf("\r\n");
    printf(TXT_TERM_BANNER "\r\n", FW_VERSION_STR);
    show_menu();
    term_prompt();
}

void terminal_task(uint32_t now_ms)
{
    int c;

    (void)now_ms;

    while((c = usart1_getc()) >= 0) {
        uint8_t ch = (uint8_t)c;

        /* swallow ANSI escape sequences (arrow keys etc.) */
        if(s_esc == 1) {
            s_esc = (ch == '[') ? 2u : 0u;
            continue;
        }
        if(s_esc == 2) {
            if(ch >= 0x40u && ch <= 0x7Eu) {
                s_esc = 0;
            }
            continue;
        }
        if(ch == 0x1Bu) {
            s_esc = 1;
            continue;
        }

        if(ch == '\r' || ch == '\n') {
            printf("\r\n");
            s_line[s_len] = '\0';
            if(s_len > 0) {
                process_line(s_line);
            }
            s_len = 0;
            term_prompt();
            /* One command per call: a slow query (menu 9/10 blocking on the
             * fingerprint module for ~1.2 s) returns to the task loop first so
             * the watchdog heartbeat is bumped; any further queued lines are
             * handled on the next call 10 ms later. */
            return;
        } else if(ch == 0x08u || ch == 0x7Fu) {
            if(s_len > 0) {
                s_len--;
                printf("\b \b");
            }
        } else if(ch >= 0x20u && ch < 0x7Fu) {
            if(s_len < TERM_LINE_MAX) {
                s_line[s_len++] = (char)ch;
                putchar((int)ch);           /* local echo */
            }
        }
    }
}
