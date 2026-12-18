#include "door_fsm.h"
#include "board_config.h"
#include "servo.h"
#include "bsp_tick.h"
#include "app_strings_gbk.h"
#include "app_cloud.h"
#include "app_terminal.h"
#include <stdio.h>
#include "app_log.h"

static door_state_t s_state = DOOR_LOCKED;
static uint8_t      s_last_src = SRC_NONE;
static uint32_t     s_opened_ms = 0;
static uint32_t     s_now = 0;

void door_init(void)
{
    servo_init();
    servo_close();
    s_state = DOOR_LOCKED;
    s_last_src = SRC_NONE;
    s_opened_ms = 0;
    s_now = bsp_tick_ms();
}

static void door_do_open(uint8_t src, uint16_t id)
{
    if(s_state == DOOR_LOCKED) {
        servo_open();
        s_state = DOOR_OPEN;
        s_last_src = src;
        s_opened_ms = s_now;
        printf(TXT_DOOR_OPEN "\r\n", door_src_name_cn(src),
               (unsigned)(DOOR_OPEN_HOLD_MS / 1000u));
        /* every real open (LOCKED -> OPEN) is reported to the Bemfa cloud;
         * re-triggering while already open only restarts the hold timer */
        app_cloud_notify_open(src, id);
    } else {
        /* already open: keep the door open for another full hold period */
        s_opened_ms = s_now;
        if(src != SRC_NONE) {
            s_last_src = src;
        }
    }
}

static void door_do_close(uint8_t src)
{
    if(s_state == DOOR_OPEN) {
        uint32_t held = (uint32_t)(s_now - s_opened_ms);
        servo_close();
        s_state = DOOR_LOCKED;
        s_opened_ms = 0;
        printf(TXT_DOOR_CLOSE "\r\n", door_src_name_cn(src),
               (unsigned)(held / 1000u), (unsigned)((held % 1000u) / 100u));
        /* a complete open -> (auto) close cycle ends here: show the terminal
         * menu again so the user can pick the next action */
        terminal_menu_refresh();
    }
}

void door_request_unlock(uint8_t src)
{
    door_do_open(src, 0u);
}

void door_request_lock(uint8_t src)
{
    door_do_close(src);
}

void door_handle_event(const app_evt_t *evt)
{
    if(evt == NULL) {
        return;
    }
    switch(evt->type) {
    case EVT_UNLOCK_REQ:
        door_do_open(evt->src, evt->id);
        break;
    case EVT_LOCK_REQ:
        door_do_close(evt->src);
        break;
    default:
        break;
    }
}

void door_task(uint32_t now_ms)
{
    s_now = now_ms;
    if(s_state == DOOR_OPEN && (uint32_t)(s_now - s_opened_ms) >= DOOR_OPEN_HOLD_MS) {
        door_do_close(SRC_NONE);   /* auto relock */
    }
}

door_state_t door_get_state(void)
{
    return s_state;
}

uint8_t door_get_last_src(void)
{
    return s_last_src;
}

uint32_t door_get_opened_ms(void)
{
    return s_opened_ms;
}

uint32_t door_get_remain_ms(uint32_t now_ms)
{
    uint32_t elapsed;

    if(s_state != DOOR_OPEN) {
        return 0;
    }
    elapsed = (uint32_t)(now_ms - s_opened_ms);
    if(elapsed >= DOOR_OPEN_HOLD_MS) {
        return 0;
    }
    return DOOR_OPEN_HOLD_MS - elapsed;
}
