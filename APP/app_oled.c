#include "app_oled.h"
#include "oled.h"
#include "oled_cn.h"
#include "door_fsm.h"
#include "app_auth.h"
#include "ui_strings.h"
#include "bsp_tick.h"
#include <string.h>

#define OLED_BIG_PAGE    2u    /* rows 16..39 (3 pages, 24 px glyphs) */
#define OLED_HINT_PAGE   6u    /* rows 48..63 (2 pages, 8x16 ASCII)   */

static char        s_last_hint[17];
static const char *s_last_big = 0;      /* pointer of the text painted in the big area */
static const char *s_alert_text = 0;    /* non-NULL while an alert is pending/active   */
static uint32_t    s_alert_until = 0;

/* Decode one UTF-8 code point (BMP only, covers all CJK UI text). */
static uint16_t utf8_next(const uint8_t **pp)
{
    const uint8_t *p = *pp;
    uint16_t cp;

    if(p[0] < 0x80u) {
        cp = p[0];
        *pp = p + 1;
    } else if((p[0] & 0xE0u) == 0xC0u) {
        cp = (uint16_t)(((uint16_t)(p[0] & 0x1Fu) << 6) | (uint16_t)(p[1] & 0x3Fu));
        *pp = p + 2;
    } else if((p[0] & 0xF0u) == 0xE0u) {
        cp = (uint16_t)(((uint16_t)(p[0] & 0x0Fu) << 12) |
                        ((uint16_t)(p[1] & 0x3Fu) << 6) |
                        (uint16_t)(p[2] & 0x3Fu));
        *pp = p + 3;
    } else {
        cp = '?';
        *pp = p + 1;
    }
    return cp;
}

static uint8_t utf8_count(const char *utf8)
{
    const uint8_t *p = (const uint8_t *)utf8;
    uint8_t n = 0;

    while(*p != 0u) {
        (void)utf8_next(&p);
        n++;
    }
    return n;
}

static void oled_clear_page(uint8_t page)
{
    uint8_t col;

    OLED_Set_Pos(0, page);
    for(col = 0; col < 128u; col++) {
        OLED_WR_Byte(0x00, OLED_DATA);
    }
}

static void oled_clear_big_area(void)
{
    oled_clear_page((uint8_t)(OLED_BIG_PAGE + 0u));
    oled_clear_page((uint8_t)(OLED_BIG_PAGE + 1u));
    oled_clear_page((uint8_t)(OLED_BIG_PAGE + 2u));
}

/* Paint a UTF-8 string with 24x24 glyphs, horizontally centred, in the big
 * area (pages 2..4). The area must be cleared beforehand when the text
 * length changes, otherwise old glyph pixels stay on the left/right side. */
static void oled_draw_big_centered(const char *utf8)
{
    uint8_t n = utf8_count(utf8);
    uint8_t total = (uint8_t)(n * 24u);
    uint8_t x = (total < 128u) ? (uint8_t)((128u - total) / 2u) : 0u;
    const uint8_t *p = (const uint8_t *)utf8;

    while(*p != 0u) {
        uint16_t cp = utf8_next(&p);
        const uint8_t *bmp = oled_cn_bitmap24(cp);
        uint8_t pg, col;

        if(bmp == 0) {
            x = (uint8_t)(x + 24u);
            continue;
        }
        for(pg = 0; pg < 3u; pg++) {
            OLED_Set_Pos(x, (uint8_t)(OLED_BIG_PAGE + pg));
            for(col = 0; col < 24u; col++) {
                OLED_WR_Byte(bmp[pg * 24u + col], OLED_DATA);
            }
        }
        x = (uint8_t)(x + 24u);
    }
}

void app_oled_show_alert(const char *utf8_text, uint32_t now_ms, uint16_t dur_ms)
{
    if(utf8_text == 0) {
        return;
    }
    s_alert_text = utf8_text;
    s_alert_until = now_ms + (uint32_t)dur_ms;
}

void app_oled_init(void)
{
    OLED_Init();
    OLED_Clear();
    OLED_ShowString(0, 0, (u8 *)"SMART LOCK v1.0");
    s_last_hint[0] = '\0';
    s_last_big = 0;
    s_alert_text = 0;
    s_alert_until = 0;
    app_oled_task(bsp_tick_ms());
}

void app_oled_task(uint32_t now_ms)
{
    door_state_t st = door_get_state();
    const char *want_big;
    char hint[17];

    /* big area: alert text while active, otherwise current door state.
     * Pointer comparison is enough: every state/alert uses a distinct
     * constant string, so any visual change implies a different pointer. */
    if(s_alert_text != 0 && (int32_t)(s_alert_until - now_ms) > 0) {
        want_big = s_alert_text;
    } else {
        s_alert_text = 0;
        want_big = (st == DOOR_OPEN) ? UI_STR_OPEN : UI_STR_LOCKED;
    }
    if(want_big != s_last_big) {
        s_last_big = want_big;
        oled_clear_big_area();
        oled_draw_big_centered(want_big);
    }

    app_auth_get_oled_hint(hint, now_ms);
    hint[16] = '\0';
    if(strncmp(hint, s_last_hint, 16) != 0) {
        strncpy(s_last_hint, hint, 16);
        s_last_hint[16] = '\0';
        /* the 8x16 ASCII font spans two pages (6 and 7): clear both */
        oled_clear_page(OLED_HINT_PAGE);
        oled_clear_page((uint8_t)(OLED_HINT_PAGE + 1u));
        if(hint[0] != '\0') {
            OLED_ShowString(0, OLED_HINT_PAGE, (u8 *)hint);
        }
    }
}
