/* ui_lvgl.c - Smart lock home hub screen ("Scheme C", 320x240 landscape).
 *
 * LVGL 8.3.11 widgets only: lv_obj, lv_label, lv_btn, lv_bar.
 * No dynamic allocation, no lv_anim, no lv_timer, static storage only.
 * The welcome message fade is a small opacity ramp stepped from ui_lvgl_task.
 * All visible text comes from APP/ui_strings.h (UTF-8) and is drawn with the
 * fonts declared in APP/ui_font_cn.h or the Montserrat fallbacks.
 *
 * Object tree (18 new objects, the active screen is reused):
 *   scr (active screen, 320x240, 0xFBF9F5, unscrollable, pad 0)
 *   +- sidebar (lv_obj 0,0 88x240, 0x1F3B37)
 *   |  +- title label      (0,10   w88  ui_font_cn_16, 0x9CC0B6, centered)
 *   |  +- glyph box        (28,74  32x40 radius 4, border 2)
 *   |  |  +- knob          (5x5 circle, aligned right-mid, -5, 0)
 *   |  +- door state label (0,124  w88  ui_font_cn_24, 0xFFFFFF, centered)
 *   |  +- welcome label    (0,204  w88  ui_font_cn_16, 0x4ADE80, centered,
 *   |  |                    visible only while door open, 300 ms fade in/out)
 *   +- env header label    (100,8  ui_font_cn_16, 0x6B6A66)
 *   +- time label          (236,10 w70  montserrat 16, 0x6B6A66, right)
 *   +- temp caption label  (100,38 ui_font_cn_16, 0x6B6A66)
 *   +- temp value label    (168,32 w140 montserrat 24, 0x2A2A28, right)
 *   +- temp bar            (100,68 208x6, track 0xE7E2D8, fill 0x2F8F7B)
 *   +- hum caption label   (100,92 ui_font_cn_16, 0x6B6A66)
 *   +- hum value label     (168,86 w140 montserrat 24, 0x2A2A28, right)
 *   +- hum bar             (100,122 208x6, track 0xE7E2D8, fill 0x4C7FB8)
 *   +- last unlock label   (100,140 ui_font_cn_16, 0x8A877F)
 *   +- action button       (100,184 208x42, radius 10, 0x1F3B37)
 *      +- action text      (centered, ui_font_cn_16, 0xFFFFFF)
 */

#include "ui_lvgl.h"
#include "lvgl.h"
#include "ui_font_cn.h"
#include "ui_strings.h"
#include "door_fsm.h"
#include "app_env.h"
#include "app_events.h"
#include "bsp_rtc.h"

/* Enabled in lv_conf.h and compiled into the project by the integrator. */
LV_FONT_DECLARE(lv_font_montserrat_16)
LV_FONT_DECLARE(lv_font_montserrat_24)

/* ------------------------------- palette ------------------------------- */
#define COL_ROOT_BG         0xFBF9F5u
#define COL_SIDEBAR_BG      0x1F3B37u
#define COL_SIDEBAR_DIM     0x9CC0B6u
#define COL_WHITE           0xFFFFFFu
#define COL_ACCENT          0x4ADE80u
#define COL_WELCOME         0x4ADE80u
#define COL_GLYPH_LINE      0xE8F1EEu
#define COL_GLYPH_OPEN_BG   0x24473Fu
#define COL_TEXT_MAIN       0x2A2A28u
#define COL_TEXT_DIM        0x6B6A66u
#define COL_TEXT_FAINT      0x8A877Fu
#define COL_BAR_TRACK       0xE7E2D8u
#define COL_BAR_TEMP        0x2F8F7Bu
#define COL_BAR_HUM         0x4C7FB8u
#define COL_BTN_PRESSED     0x2F8F7Bu

/* ------------------------------- geometry ------------------------------ */
#define SIDEBAR_W           88
#define SIDEBAR_H           240
#define PANEL_X             100
#define VALUE_X             168
#define VALUE_W             140
#define BAR_W               208
#define BAR_H               6
#define TEMP_BAR_MIN        0
#define TEMP_BAR_MAX        500     /* 0.0 .. 50.0 C,  values scaled by 10 */
#define HUM_BAR_MIN         0
#define HUM_BAR_MAX         1000    /* 0.0 .. 100.0 %RH, scaled by 10 */
#define WELCOME_Y           204     /* sidebar bottom row (88 px wide, 4 x 16 px) */
#define WELCOME_FADE_MS     300u    /* linear text opacity fade duration          */

/* ----------------------------- widget handles -------------------------- */
static lv_obj_t * s_sidebar;
static lv_obj_t * s_glyph;
static lv_obj_t * s_knob;
static lv_obj_t * s_lbl_title;
static lv_obj_t * s_lbl_door;
static lv_obj_t * s_lbl_welcome;
static lv_obj_t * s_lbl_env_title;
static lv_obj_t * s_lbl_time;
static lv_obj_t * s_lbl_temp;
static lv_obj_t * s_lbl_temp_val;
static lv_obj_t * s_bar_temp;
static lv_obj_t * s_lbl_hum;
static lv_obj_t * s_lbl_hum_val;
static lv_obj_t * s_bar_hum;
static lv_obj_t * s_lbl_last;
static lv_obj_t * s_btn;
static lv_obj_t * s_lbl_btn;

/* --------------------------- change-detection cache -------------------- */
static uint8_t s_ready;         /* 1 after ui_lvgl_init() built the screen */
static uint8_t s_door_state;    /* door_state_t currently painted */
static uint8_t s_last_src;      /* door_src_t currently painted, 0xFF = unknown */
static uint8_t s_time_valid;    /* 1 once HH:MM has been painted */
static uint8_t s_time_h;        /* hour currently painted */
static uint8_t s_time_m;        /* minute currently painted */
static uint8_t s_temp_valid;    /* 1 / 0 currently painted, 0xFF = unknown */
static int16_t s_temp_x10;      /* temperature (x10) currently painted */
static uint8_t s_hum_valid;     /* 1 / 0 currently painted, 0xFF = unknown */
static int16_t s_hum_x10;       /* humidity (x10) currently painted */

/* welcome message fade state machine (hidden -> fading in -> shown -> fading out) */
#define WELCOME_HIDDEN      0u
#define WELCOME_FADE_IN     1u
#define WELCOME_SHOWN       2u
#define WELCOME_FADE_OUT    3u
static uint8_t  s_welcome_state;
static uint8_t  s_welcome_opa;  /* text opacity currently applied, 0..255 */
static uint8_t  s_welcome_from; /* opacity when the current fade started   */
static uint32_t s_welcome_t0;   /* start time of the current fade          */

/* ------------------------------ prototypes ----------------------------- */
static lv_obj_t * ui_create_box(lv_obj_t * parent);
static lv_obj_t * ui_create_label(lv_obj_t * parent, const lv_font_t * font, uint32_t color,
                                  lv_coord_t x, lv_coord_t y);
static void ui_build(void);
static void ui_btn_event_cb(lv_event_t * e);
static void ui_apply_door(door_state_t st);
static void ui_update_door(uint32_t now_ms);
static void ui_welcome_show(uint32_t now_ms);
static void ui_welcome_hide(uint32_t now_ms);
static void ui_welcome_task(uint32_t now_ms);
static const char * ui_last_src_text(uint8_t src);
static void ui_update_last_src(void);
static void ui_update_time(void);
static void ui_update_env(void);

/* ======================================================================== */
/* Build helpers                                                            */
/* ======================================================================== */

/* Plain container without the default-theme "card" look. The theme would add
 * radius 8, border 2, pad 13 and a white background to every lv_obj, so all
 * theme styles are dropped first and only the properties set below remain. */
static lv_obj_t * ui_create_box(lv_obj_t * parent)
{
    lv_obj_t * box = lv_obj_create(parent);

    lv_obj_remove_style_all(box);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_all(box, 0, 0);
    lv_obj_set_style_shadow_width(box, 0, 0);

    return box;
}

static lv_obj_t * ui_create_label(lv_obj_t * parent, const lv_font_t * font, uint32_t color,
                                  lv_coord_t x, lv_coord_t y)
{
    lv_obj_t * lbl = lv_label_create(parent);

    lv_obj_set_style_text_font(lbl, font, 0);
    lv_obj_set_style_text_color(lbl, lv_color_hex(color), 0);
    lv_obj_set_pos(lbl, x, y);

    return lbl;
}

/* Fixed-width single-line label: the text is centred / right aligned inside
 * the box and never wraps (CLIP keeps the box at one line height). */
static void ui_set_fixed_width(lv_obj_t * lbl, lv_coord_t w, lv_text_align_t align)
{
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(lbl, w);
    lv_obj_set_style_text_align(lbl, align, 0);
}

/* ======================================================================== */
/* Screen construction                                                      */
/* ======================================================================== */

static void ui_build(void)
{
    lv_obj_t * scr = lv_scr_act();

    /* ------------------------- root screen ------------------------- */
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(scr, lv_color_hex(COL_ROOT_BG), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(scr, 0, 0);
    lv_obj_set_style_radius(scr, 0, 0);
    lv_obj_set_style_border_width(scr, 0, 0);

    /* ------------------------- left sidebar ------------------------ */
    s_sidebar = ui_create_box(scr);
    lv_obj_set_pos(s_sidebar, 0, 0);
    lv_obj_set_size(s_sidebar, SIDEBAR_W, SIDEBAR_H);
    lv_obj_set_style_radius(s_sidebar, 0, 0);
    lv_obj_set_style_border_width(s_sidebar, 0, 0);
    lv_obj_set_style_bg_color(s_sidebar, lv_color_hex(COL_SIDEBAR_BG), 0);
    lv_obj_set_style_bg_opa(s_sidebar, LV_OPA_COVER, 0);

    /* title */
    s_lbl_title = ui_create_label(s_sidebar, &ui_font_cn_16, COL_SIDEBAR_DIM, 0, 10);
    ui_set_fixed_width(s_lbl_title, SIDEBAR_W, LV_TEXT_ALIGN_CENTER);
    lv_label_set_text(s_lbl_title, UI_STR_TITLE);

    /* door glyph: 32x40 rounded outline with a 5x5 knob near the right edge */
    s_glyph = ui_create_box(s_sidebar);
    lv_obj_set_pos(s_glyph, 28, 74);
    lv_obj_set_size(s_glyph, 32, 40);
    lv_obj_set_style_radius(s_glyph, 4, 0);
    lv_obj_set_style_border_width(s_glyph, 2, 0);
    lv_obj_set_style_border_color(s_glyph, lv_color_hex(COL_GLYPH_LINE), 0);
    lv_obj_set_style_bg_color(s_glyph, lv_color_hex(COL_GLYPH_OPEN_BG), 0);
    lv_obj_set_style_bg_opa(s_glyph, LV_OPA_TRANSP, 0);

    s_knob = ui_create_box(s_glyph);
    lv_obj_set_size(s_knob, 5, 5);
    lv_obj_set_style_radius(s_knob, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(s_knob, 0, 0);
    lv_obj_set_style_bg_color(s_knob, lv_color_hex(COL_GLYPH_LINE), 0);
    lv_obj_set_style_bg_opa(s_knob, LV_OPA_COVER, 0);
    lv_obj_align(s_knob, LV_ALIGN_RIGHT_MID, -5, 0);

    /* door state word (24 px) */
    s_lbl_door = ui_create_label(s_sidebar, &ui_font_cn_24, COL_WHITE, 0, 124);
    ui_set_fixed_width(s_lbl_door, SIDEBAR_W, LV_TEXT_ALIGN_CENTER);
    lv_label_set_text(s_lbl_door, UI_STR_LOCKED);

    /* welcome-home message: hidden while locked, fades in on open and fades
     * out after the door closes again (text_opa ramp, no lv_anim). */
    s_lbl_welcome = ui_create_label(s_sidebar, &ui_font_cn_16, COL_WELCOME, 0, WELCOME_Y);
    ui_set_fixed_width(s_lbl_welcome, SIDEBAR_W, LV_TEXT_ALIGN_CENTER);
    lv_label_set_text(s_lbl_welcome, UI_STR_WELCOME);
    lv_obj_set_style_text_opa(s_lbl_welcome, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(s_lbl_welcome, LV_OBJ_FLAG_HIDDEN);

    /* ------------------- right panel: header row ------------------- */
    s_lbl_env_title = ui_create_label(scr, &ui_font_cn_16, COL_TEXT_DIM, PANEL_X, 8);
    lv_label_set_text(s_lbl_env_title, UI_STR_ENV_TITLE);

    s_lbl_time = ui_create_label(scr, &lv_font_montserrat_16, COL_TEXT_DIM, 236, 10);
    ui_set_fixed_width(s_lbl_time, 70, LV_TEXT_ALIGN_RIGHT);
    lv_label_set_text(s_lbl_time, "--:--");

    /* ----------------------- temperature row ----------------------- */
    s_lbl_temp = ui_create_label(scr, &ui_font_cn_16, COL_TEXT_DIM, PANEL_X, 38);
    lv_label_set_text(s_lbl_temp, UI_STR_TEMP);

    s_lbl_temp_val = ui_create_label(scr, &lv_font_montserrat_24, COL_TEXT_MAIN, VALUE_X, 32);
    ui_set_fixed_width(s_lbl_temp_val, VALUE_W, LV_TEXT_ALIGN_RIGHT);
    lv_label_set_text(s_lbl_temp_val, "--");

    s_bar_temp = lv_bar_create(scr);
    lv_obj_remove_style_all(s_bar_temp);
    lv_obj_clear_flag(s_bar_temp, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(s_bar_temp, PANEL_X, 68);
    lv_obj_set_size(s_bar_temp, BAR_W, BAR_H);
    lv_obj_set_style_radius(s_bar_temp, 3, 0);
    lv_obj_set_style_bg_color(s_bar_temp, lv_color_hex(COL_BAR_TRACK), 0);
    lv_obj_set_style_bg_opa(s_bar_temp, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_bar_temp, 3, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_bar_temp, lv_color_hex(COL_BAR_TEMP), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_bar_temp, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_bar_set_range(s_bar_temp, TEMP_BAR_MIN, TEMP_BAR_MAX);
    lv_bar_set_value(s_bar_temp, 0, LV_ANIM_OFF);

    /* ------------------------ humidity row ------------------------- */
    s_lbl_hum = ui_create_label(scr, &ui_font_cn_16, COL_TEXT_DIM, PANEL_X, 92);
    lv_label_set_text(s_lbl_hum, UI_STR_HUM);

    s_lbl_hum_val = ui_create_label(scr, &lv_font_montserrat_24, COL_TEXT_MAIN, VALUE_X, 86);
    ui_set_fixed_width(s_lbl_hum_val, VALUE_W, LV_TEXT_ALIGN_RIGHT);
    lv_label_set_text(s_lbl_hum_val, "--");

    s_bar_hum = lv_bar_create(scr);
    lv_obj_remove_style_all(s_bar_hum);
    lv_obj_clear_flag(s_bar_hum, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(s_bar_hum, PANEL_X, 122);
    lv_obj_set_size(s_bar_hum, BAR_W, BAR_H);
    lv_obj_set_style_radius(s_bar_hum, 3, 0);
    lv_obj_set_style_bg_color(s_bar_hum, lv_color_hex(COL_BAR_TRACK), 0);
    lv_obj_set_style_bg_opa(s_bar_hum, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_bar_hum, 3, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_bar_hum, lv_color_hex(COL_BAR_HUM), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_bar_hum, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_bar_set_range(s_bar_hum, HUM_BAR_MIN, HUM_BAR_MAX);
    lv_bar_set_value(s_bar_hum, 0, LV_ANIM_OFF);

    /* ---------------------- last unlock line ----------------------- */
    s_lbl_last = ui_create_label(scr, &ui_font_cn_16, COL_TEXT_FAINT, PANEL_X, 140);
    lv_label_set_text(s_lbl_last, UI_STR_LAST_NONE);

    /* ------------------------- action button ----------------------- */
    s_btn = lv_btn_create(scr);
    lv_obj_remove_style_all(s_btn);         /* no theme shadow / grow / filter */
    lv_obj_clear_flag(s_btn, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(s_btn, PANEL_X, 184);
    lv_obj_set_size(s_btn, BAR_W, 42);
    lv_obj_set_style_radius(s_btn, 10, 0);
    lv_obj_set_style_bg_color(s_btn, lv_color_hex(COL_SIDEBAR_BG), 0);
    lv_obj_set_style_bg_opa(s_btn, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_btn, lv_color_hex(COL_BTN_PRESSED), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(s_btn, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(s_btn, 0, 0);
    lv_obj_set_style_border_width(s_btn, 0, 0);
    lv_obj_set_style_pad_all(s_btn, 0, 0);
    lv_obj_add_event_cb(s_btn, ui_btn_event_cb, LV_EVENT_CLICKED, NULL);

    s_lbl_btn = lv_label_create(s_btn);
    lv_obj_set_style_text_font(s_lbl_btn, &ui_font_cn_16, 0);
    lv_obj_set_style_text_color(s_lbl_btn, lv_color_hex(COL_WHITE), 0);
    lv_label_set_text(s_lbl_btn, UI_STR_BTN_OPEN);
    lv_obj_center(s_lbl_btn);
}

/* ======================================================================== */
/* Event handling                                                           */
/* ======================================================================== */

static void ui_btn_event_cb(lv_event_t * e)
{
    if(lv_event_get_code(e) != LV_EVENT_CLICKED) {
        return;
    }

    /* Only post a request; door_fsm owns the servo and the lock state. */
    if(door_get_state() == DOOR_LOCKED) {
        (void)app_event_post((uint8_t)EVT_UNLOCK_REQ, (uint8_t)SRC_LCD);
    } else {
        (void)app_event_post((uint8_t)EVT_LOCK_REQ, (uint8_t)SRC_LCD);
    }
}

/* ======================================================================== */
/* State -> widget sync (only called when the cached state differs)         */
/* ======================================================================== */

static void ui_apply_door(door_state_t st)
{
    if(st == DOOR_OPEN) {
        lv_obj_set_style_border_color(s_glyph, lv_color_hex(COL_ACCENT), 0);
        lv_obj_set_style_bg_color(s_glyph, lv_color_hex(COL_GLYPH_OPEN_BG), 0);
        lv_obj_set_style_bg_opa(s_glyph, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(s_knob, lv_color_hex(COL_ACCENT), 0);
        lv_label_set_text(s_lbl_door, UI_STR_OPEN);
        lv_label_set_text(s_lbl_btn, UI_STR_BTN_CLOSE);
    } else {
        lv_obj_set_style_border_color(s_glyph, lv_color_hex(COL_GLYPH_LINE), 0);
        lv_obj_set_style_bg_opa(s_glyph, LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(s_knob, lv_color_hex(COL_GLYPH_LINE), 0);
        lv_label_set_text(s_lbl_door, UI_STR_LOCKED);
        lv_label_set_text(s_lbl_btn, UI_STR_BTN_OPEN);
    }
    s_door_state = (uint8_t)st;
}

/* --------------------------- welcome message fade ---------------------- */

static void ui_welcome_set_opa(uint8_t opa)
{
    if(opa == s_welcome_opa) {
        return;
    }
    s_welcome_opa = opa;
    lv_obj_set_style_text_opa(s_lbl_welcome, opa, 0);
}

/* Door just opened: make the label visible and ramp opacity up to cover. */
static void ui_welcome_show(uint32_t now_ms)
{
    if(s_welcome_state == WELCOME_SHOWN || s_welcome_state == WELCOME_FADE_IN) {
        return;
    }
    lv_obj_clear_flag(s_lbl_welcome, LV_OBJ_FLAG_HIDDEN);
    s_welcome_from = s_welcome_opa;
    s_welcome_t0 = now_ms;
    s_welcome_state = WELCOME_FADE_IN;
}

/* Door just closed: ramp opacity down; hidden when the fade finishes. */
static void ui_welcome_hide(uint32_t now_ms)
{
    if(s_welcome_state == WELCOME_HIDDEN || s_welcome_state == WELCOME_FADE_OUT) {
        return;
    }
    s_welcome_from = s_welcome_opa;
    s_welcome_t0 = now_ms;
    s_welcome_state = WELCOME_FADE_OUT;
}

static void ui_welcome_task(uint32_t now_ms)
{
    uint32_t dt;
    uint32_t opa;

    if(s_welcome_state == WELCOME_FADE_IN) {
        dt = (uint32_t)(now_ms - s_welcome_t0);
        if(dt >= WELCOME_FADE_MS) {
            ui_welcome_set_opa((uint8_t)LV_OPA_COVER);
            s_welcome_state = WELCOME_SHOWN;
        } else {
            opa = (uint32_t)s_welcome_from +
                  ((uint32_t)(LV_OPA_COVER - s_welcome_from) * dt) / WELCOME_FADE_MS;
            ui_welcome_set_opa((uint8_t)opa);
        }
    } else if(s_welcome_state == WELCOME_FADE_OUT) {
        dt = (uint32_t)(now_ms - s_welcome_t0);
        if(dt >= WELCOME_FADE_MS) {
            ui_welcome_set_opa((uint8_t)LV_OPA_TRANSP);
            lv_obj_add_flag(s_lbl_welcome, LV_OBJ_FLAG_HIDDEN);
            s_welcome_state = WELCOME_HIDDEN;
        } else {
            opa = (uint32_t)s_welcome_from -
                  ((uint32_t)s_welcome_from * dt) / WELCOME_FADE_MS;
            ui_welcome_set_opa((uint8_t)opa);
        }
    }
}

static void ui_update_door(uint32_t now_ms)
{
    door_state_t st = door_get_state();

    if((uint8_t)st != s_door_state) {
        ui_apply_door(st);
        if(st == DOOR_OPEN) {
            ui_welcome_show(now_ms);
        } else {
            ui_welcome_hide(now_ms);
        }
    }
}

static const char * ui_last_src_text(uint8_t src)
{
    switch(src) {
    case SRC_KEYPAD:   return UI_STR_LAST_PREFIX UI_STR_SRC_KEYPAD;
    case SRC_RFID:     return UI_STR_LAST_PREFIX UI_STR_SRC_RFID;
    case SRC_FP:       return UI_STR_LAST_PREFIX UI_STR_SRC_FP;
    case SRC_LCD:      return UI_STR_LAST_PREFIX UI_STR_SRC_LCD;
    case SRC_TERMINAL: return UI_STR_LAST_PREFIX UI_STR_SRC_TERMINAL;
    default:           return UI_STR_LAST_NONE;
    }
}

static void ui_update_last_src(void)
{
    uint8_t src = door_get_last_src();

    if(src == s_last_src) {
        return;
    }

    if(src == (uint8_t)SRC_NONE) {
        lv_label_set_text(s_lbl_last, UI_STR_LAST_NONE);
    } else {
        lv_label_set_text(s_lbl_last, ui_last_src_text(src));
    }
    s_last_src = src;
}

static void ui_update_time(void)
{
    uint8_t h = 0;
    uint8_t m = 0;
    uint8_t s = 0;
    char buf[8];

    if(bsp_rtc_get(&h, &m, &s) == 0u) {
        return;     /* RTC read failed: keep whatever is on screen */
    }

    /* The label only shows HH:MM, so refresh on minute change only. */
    if(s_time_valid != 0u && h == s_time_h && m == s_time_m) {
        return;
    }

    lv_snprintf(buf, sizeof(buf), "%02u:%02u", (unsigned)h, (unsigned)m);
    lv_label_set_text(s_lbl_time, buf);
    s_time_h = h;
    s_time_m = m;
    s_time_valid = 1u;
}

static void ui_update_env(void)
{
    int16_t t = 0;
    int16_t h = 0;
    uint8_t ok;
    uint8_t tv;
    uint8_t hv;
    int32_t v;
    char buf[16];

    ok = app_env_get(&t, &h);
    tv = ((ok & 0x01u) != 0u) ? 1u : 0u;
    hv = ((ok & 0x02u) != 0u) ? 1u : 0u;

    /* ---------------- temperature ---------------- */
    if(tv != s_temp_valid || (tv != 0u && t != s_temp_x10)) {
        s_temp_valid = tv;
        if(tv != 0u) {
            s_temp_x10 = t;
            if(t < 0) {
                int16_t a = (int16_t)(-t);
                lv_snprintf(buf, sizeof(buf), "-%d.%d\xC2\xB0" "C", (int)(a / 10), (int)(a % 10));
            } else {
                lv_snprintf(buf, sizeof(buf), "%d.%d\xC2\xB0" "C", (int)(t / 10), (int)(t % 10));
            }
            lv_label_set_text(s_lbl_temp_val, buf);

            v = (int32_t)t;
            if(v < TEMP_BAR_MIN) {
                v = TEMP_BAR_MIN;
            }
            if(v > TEMP_BAR_MAX) {
                v = TEMP_BAR_MAX;
            }
            lv_bar_set_value(s_bar_temp, v, LV_ANIM_OFF);
        } else {
            s_temp_x10 = 0;
            lv_label_set_text(s_lbl_temp_val, "--");
            lv_bar_set_value(s_bar_temp, 0, LV_ANIM_OFF);
        }
    }

    /* ---------------- humidity ---------------- */
    if(hv != s_hum_valid || (hv != 0u && h != s_hum_x10)) {
        s_hum_valid = hv;
        if(hv != 0u) {
            s_hum_x10 = h;
            if(h < 0) {
                h = 0;
            }
            lv_snprintf(buf, sizeof(buf), "%d%%RH", (int)(h / 10));
            lv_label_set_text(s_lbl_hum_val, buf);

            v = (int32_t)h;
            if(v > HUM_BAR_MAX) {
                v = HUM_BAR_MAX;
            }
            lv_bar_set_value(s_bar_hum, v, LV_ANIM_OFF);
        } else {
            s_hum_x10 = 0;
            lv_label_set_text(s_lbl_hum_val, "--");
            lv_bar_set_value(s_bar_hum, 0, LV_ANIM_OFF);
        }
    }
}

/* ======================================================================== */
/* Public API                                                               */
/* ======================================================================== */

void ui_lvgl_init(void)
{
    s_ready = 0u;

    /* Sentinels force the first sync pass to paint the real state. */
    s_door_state = 0u;
    s_last_src = 0xFFu;
    s_time_valid = 0u;
    s_time_h = 0xFFu;
    s_time_m = 0xFFu;
    s_temp_valid = 0xFFu;
    s_temp_x10 = 0;
    s_hum_valid = 0xFFu;
    s_hum_x10 = 0;
    s_welcome_state = WELCOME_HIDDEN;
    s_welcome_opa = 0u;
    s_welcome_from = 0u;
    s_welcome_t0 = 0u;

    ui_build();

    ui_apply_door(door_get_state());
    if(door_get_state() == DOOR_OPEN) {
        /* not reachable in the normal boot order (door starts locked),
         * but keep the screen consistent if it ever is */
        lv_obj_clear_flag(s_lbl_welcome, LV_OBJ_FLAG_HIDDEN);
        ui_welcome_set_opa((uint8_t)LV_OPA_COVER);
        s_welcome_state = WELCOME_SHOWN;
    }
    ui_update_last_src();
    ui_update_time();
    ui_update_env();

    s_ready = 1u;
}

void ui_lvgl_task(uint32_t now_ms)
{
    if(s_ready == 0u) {
        return;
    }

    ui_update_door(now_ms);
    ui_welcome_task(now_ms);
    ui_update_last_src();
    ui_update_time();
    ui_update_env();
}
