#ifndef __ZW101_H
#define __ZW101_H

#include "stm32f4xx.h"

/* ============================================================================
 * ZW101 fingerprint module driver
 *   USART2: PA2 = TX, PA3 = RX, 8N1, 57600 baud, RXNE interrupt.
 *   Frame: EF 01 FF FF FF FF 01 PID LEN CMD [params...] CHK_H CHK_L
 *          checksum = 16-bit sum of bytes[6 .. last-2]
 *          response byte[9] = confirmation code (0x00 ok, 0x02 no finger,
 *          0x09 not found, ...)
 *   Frames and command codes are identical to the proven reference driver
 *   (1216-ZWT11/HARDWARE/SFM/sfm.c). End-of-frame detection is done in
 *   software with the 1 ms bsp_tick_ms() time base (TIM3 is used by the servo
 *   PWM on this board and is never touched by this driver).
 *
 * Blocking calls : zw101_init, zw101_handshake (boot only), zw101_delete_all,
 *                  zw101_get_count (terminal helpers, ~1.2 s worst case).
 * Non-blocking   : zw101_identify_step / zw101_enroll_step, call repeatedly
 *                  from the main loop; every call returns in a few ms at most
 *                  (one command frame is ~3 ms on the wire at 57600 baud).
 * ========================================================================== */

/* Number of finger presses needed for one enrollment. */
#define ZW101_ENROLL_TIMES      5u

typedef enum {
    ZW_IDLE = 0,
    ZW_BUSY,
    ZW_OK,
    ZW_NOFINGER,
    ZW_FAIL,
    ZW_TIMEOUT,
    ZW_ERROR
} zw_result_t;

/* PA2/PA3 AF + USART2 8N1 + RXNE IRQ (NVIC pre 2, sub 0); resets the state
 * machines and buffers. baud == 0 selects ZW101_USART_BAUD (57600).
 * Call once at boot, after bsp_tick_init() and delay_init(). */
void        zw101_init(uint32_t baud);

/* One-shot 0x35 handshake, blocks up to 800 ms. ZW_OK / ZW_TIMEOUT / ZW_ERROR */
zw_result_t zw101_handshake(void);

/* ---- identify (1:N search), non-blocking --------------------------------
 * ZW_BUSY    : command in flight, call again
 * ZW_NOFINGER: no finger on the sensor (also returned during the pacing gap)
 * ZW_OK      : matched; zw101_last_page_id() / zw101_last_score() are valid
 * ZW_FAIL    : GenChar rejected, or Search found no match
 * ZW_TIMEOUT : no response within 600 ms (state reset)
 * ZW_ERROR   : malformed/overflowed frame or unexpected module status
 * Also returns ZW_BUSY without touching the bus while an enrollment is active. */
zw_result_t zw101_identify_step(void);
uint16_t    zw101_last_page_id(void);
uint16_t    zw101_last_score(void);

/* ---- enrollment, non-blocking -------------------------------------------
 * zw101_enroll_begin()  : restart at stage 1 (aborts any identify in flight)
 * zw101_enroll_step()   : ZW_NOFINGER while waiting for the finger of the
 *                         current stage (paced >= 80 ms), ZW_BUSY while
 *                         processing, ZW_OK when the template is stored
 *                         (last page id set), ZW_FAIL if the module refuses,
 *                         ZW_TIMEOUT / ZW_ERROR on failure; ZW_IDLE if no
 *                         enrollment is active. Every final result returns
 *                         the state machine to idle (stage 0).
 * zw101_enroll_stage()  : 0 idle, 1..5 collecting press N, 6 merging/storing
 * zw101_enroll_cancel() : abort and return to idle */
void        zw101_enroll_begin(void);
zw_result_t zw101_enroll_step(void);
uint8_t     zw101_enroll_stage(void);
void        zw101_enroll_cancel(void);

/* ---- terminal helpers (blocking, bounded ~1.2 s) ------------------------- */
zw_result_t zw101_delete_all(void);            /* 0x0D */
zw_result_t zw101_get_count(uint16_t *count);  /* 0x1D, ZW_FAIL = module refused */

#endif /* __ZW101_H */
