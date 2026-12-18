#ifndef __DOOR_FSM_H
#define __DOOR_FSM_H

#include "stm32f4xx.h"
#include "app_events.h"

/* Single source of truth for the lock state.
 * LOCKED --(EVT_UNLOCK_REQ)--> OPEN  [servo open angle, hold timer starts]
 * OPEN   --(hold 5 s or EVT_LOCK_REQ)--> LOCKED [servo close angle]
 * While OPEN, a new unlock request only restarts the hold timer. */

typedef enum {
    DOOR_LOCKED = 0,
    DOOR_OPEN   = 1
} door_state_t;

void         door_init(void);
void         door_task(uint32_t now_ms);
void         door_handle_event(const app_evt_t *evt);
door_state_t door_get_state(void);
uint8_t      door_get_last_src(void);
uint32_t     door_get_opened_ms(void);          /* tick when door last opened */
uint32_t     door_get_remain_ms(uint32_t now_ms);

#endif
