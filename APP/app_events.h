#ifndef __APP_EVENTS_H
#define __APP_EVENTS_H

#include "stm32f4xx.h"

/* Who asked for the door action. */
typedef enum {
    SRC_NONE = 0,
    SRC_KEYPAD,     /* membrane keypad password */
    SRC_RFID,       /* S50 card on MFRC522      */
    SRC_FP,         /* ZW101 fingerprint        */
    SRC_LCD,        /* LVGL button on TTL-LCD   */
    SRC_TERMINAL    /* USART1 debug terminal    */
} door_src_t;

typedef enum {
    EVT_NONE       = 0,
    EVT_UNLOCK_REQ = 1,
    EVT_LOCK_REQ   = 2
} app_evt_type_t;

typedef struct {
    uint8_t  type;  /* app_evt_type_t */
    uint8_t  src;   /* door_src_t     */
    uint16_t id;    /* source-specific identity: card index (RFID) or
                     * fingerprint template page id (FP), 0 otherwise */
} app_evt_t;

/* Event queue between tasks (post: task context only, e.g. AUTH/TERMINAL
 * tasks or the LVGL button callback in the UI task; get: CTRL task). The
 * queue uses a FreeRTOS critical section so it is safe before the scheduler
 * starts as well. */
void        app_event_init(void);
uint8_t     app_event_post(uint8_t type, uint8_t src);
uint8_t     app_event_post_id(uint8_t type, uint8_t src, uint16_t id);
uint8_t     app_event_get(app_evt_t *out);
const char *door_src_name(uint8_t src);      /* ASCII, for internal logs */
const char *door_src_name_cn(uint8_t src);   /* GBK Chinese, for USART1 terminal */

#endif
