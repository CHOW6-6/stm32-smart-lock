#include "app_events.h"
#include "app_strings_gbk.h"
#include "FreeRTOS.h"
#include "task.h"

#define EVT_QUEUE_LEN   8

static app_evt_t s_q[EVT_QUEUE_LEN];
static volatile uint8_t s_head = 0;
static volatile uint8_t s_tail = 0;
static uint8_t s_drop_cnt = 0;

void app_event_init(void)
{
    s_head = 0;
    s_tail = 0;
    s_drop_cnt = 0;
}

uint8_t app_event_post(uint8_t type, uint8_t src)
{
    return app_event_post_id(type, src, 0u);
}

uint8_t app_event_post_id(uint8_t type, uint8_t src, uint16_t id)
{
    uint8_t next;
    uint8_t ok = 0;

    taskENTER_CRITICAL();
    next = (uint8_t)((s_head + 1u) % EVT_QUEUE_LEN);
    if(next != s_tail) {
        s_q[s_head].type = type;
        s_q[s_head].src  = src;
        s_q[s_head].id   = id;
        s_head = next;
        ok = 1;
    } else {
        s_drop_cnt++;
    }
    taskEXIT_CRITICAL();
    return ok;
}

uint8_t app_event_get(app_evt_t *out)
{
    uint8_t ok = 0;

    taskENTER_CRITICAL();
    if(s_tail != s_head) {
        *out = s_q[s_tail];
        s_tail = (uint8_t)((s_tail + 1u) % EVT_QUEUE_LEN);
        ok = 1;
    }
    taskEXIT_CRITICAL();
    return ok;
}

const char *door_src_name(uint8_t src)
{
    switch(src) {
    case SRC_KEYPAD:   return "KEYPAD";
    case SRC_RFID:     return "RFID";
    case SRC_FP:       return "FP";
    case SRC_LCD:      return "LCD";
    case SRC_TERMINAL: return "TERMINAL";
    default:           return "NONE";
    }
}

/* GBK encoded Chinese names used in every USART1 message. SRC_NONE is also
 * used for the automatic relock (hold time elapsed), see door_fsm.c. */
const char *door_src_name_cn(uint8_t src)
{
    switch(src) {
    case SRC_KEYPAD:   return TXT_SRC_KEYPAD;
    case SRC_RFID:     return TXT_SRC_RFID;
    case SRC_FP:       return TXT_SRC_FP;
    case SRC_LCD:      return TXT_SRC_LCD;
    case SRC_TERMINAL: return TXT_SRC_TERMINAL;
    case SRC_NONE:     return TXT_SRC_AUTO;
    default:           return TXT_SRC_NONE;
    }
}
