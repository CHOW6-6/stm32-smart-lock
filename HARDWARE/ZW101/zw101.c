#include "zw101.h"
#include "sys.h"
#include "board_config.h"
#include "bsp_tick.h"
#include "delay.h"
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"

/* Set to 1 to dump every received response frame on USART1 (debug only). */
#define ZW101_DEBUG_EN          0

#if ZW101_DEBUG_EN
#include <stdio.h>
#endif

/* ---------------- tunables ------------------------------------------------ */
#define ZW_RX_BUF_SIZE          64u     /* ISR receive buffer (one frame <= 17 bytes) */
#define ZW_FRAME_MAX            17u     /* largest command frame (Search) */
#define ZW_FRAME_OVERHEAD       9u      /* header(6) + PID(1) + LEN(2) before the payload */
#define ZW_RESP_MIN_LEN         12u     /* smallest valid response (LEN = 3) */

#define ZW101_GAP_MS            3u      /* RX idle time that marks the end of a frame */
#define ZW101_PROBE_GAP_MS      80u     /* min gap between two GetImage commands */
#define ZW101_RESULT_GAP_MS     300u    /* quiet time after a final result */
#define ZW101_ENROLL_GAP_MS     80u     /* pacing while waiting for the finger */
#define ZW101_RELEASE_WAIT_MS   3000u   /* max wait for the finger lift between presses */
#define ZW101_CMD_TIMEOUT_MS    600u    /* response timeout of one command */
#define ZW101_HS_TIMEOUT_MS     800u    /* handshake */
#define ZW101_TERM_TIMEOUT_MS   1200u   /* blocking terminal helpers */
#define ZW101_TX_TXE_MS         2u      /* bounded wait for TXE, per byte */
#define ZW101_TX_TC_MS          5u      /* bounded wait for TC after the last byte */

/* ---------------- frame layout -------------------------------------------- */
#define ZW_HDR0                 0xEFu
#define ZW_HDR1                 0x01u
#define ZW_PID                  0x01u

/* ---------------- command codes (same as reference sfm.c) ----------------- */
#define ZW_CMD_GET_IMAGE_ID     0x01u   /* GetImage, identify            */
#define ZW_CMD_GEN_CHAR         0x02u   /* GenChar, param = buffer 1..5  */
#define ZW_CMD_SEARCH           0x04u   /* Search                        */
#define ZW_CMD_REG_MODEL        0x05u   /* RegModel                      */
#define ZW_CMD_STORE            0x06u   /* Store, buf id + page id       */
#define ZW_CMD_DELETE_ALL       0x0Du   /* Delete all templates          */
#define ZW_CMD_READ_COUNT       0x1Du   /* Read valid template count     */
#define ZW_CMD_GET_IMAGE_ENR    0x29u   /* GetImage, enroll              */
#define ZW_CMD_HANDSHAKE        0x35u   /* Handshake                     */

/* ---------------- confirmation codes (response byte[9]) ------------------- */
#define ZW_ACK_OK               0x00u
#define ZW_ACK_NO_FINGER        0x02u
#define ZW_ACK_NOT_FOUND        0x09u

/* ---------------- internal helper results --------------------------------- */
#define ZW_BLK_TIMEOUT          ((int16_t)-1)
#define ZW_BLK_ERROR            ((int16_t)-2)

#define ZW_POLL_PENDING         ((int8_t)1)
#define ZW_POLL_TIMEOUT         ((int8_t)-1)
#define ZW_POLL_BAD             ((int8_t)-2)

/* ---------------- receive path --------------------------------------------
 * TIM3 drives the servo PWM on this board, so the frame watchdog is software:
 * a frame is complete when at least one byte is buffered and the line has
 * been idle for ZW101_GAP_MS (1 ms tick base from TIM7). */
static volatile uint8_t  s_rx_buf[ZW_RX_BUF_SIZE];
static volatile uint16_t s_rx_cnt = 0;
static volatile uint8_t  s_rx_overflow = 0;
static volatile uint32_t s_rx_last_ms = 0;

/* Frame copied out of the ISR buffer. */
static uint8_t  s_resp[ZW_RX_BUF_SIZE];

/* Results of the last successful identify / enrollment. */
static uint16_t s_last_page_id = 0;
static uint16_t s_last_score = 0;

/* Time at which the command currently in flight was sent. */
static uint32_t s_cmd_start_ms = 0;

/* ---------------- bus ownership -------------------------------------------
 * The module is shared between the AUTH task (non-blocking identify/enroll
 * step calls) and the TERMINAL task (blocking count/delete helpers and
 * enroll begin/cancel issued through app_auth). One mutex guards the
 * command/response bus and both state machines. It is created in
 * zw101_init() while the boot is still single-threaded. */
static SemaphoreHandle_t s_zw_mtx = NULL;

/* TRUE once the mutex exists and the scheduler is running. Before that the
 * code is single-threaded and no locking is needed. */
static uint8_t zw_rtos_active(void)
{
    if (s_zw_mtx == NULL) {
        return 0u;
    }
    if (xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED) {
        return 0u;
    }
    return 1u;
}

/* Blocking acquire / release for the quick public helpers. */
static void zw_bus_lock(void)
{
    if (zw_rtos_active()) {
        (void)xSemaphoreTake(s_zw_mtx, portMAX_DELAY);
    }
}

static void zw_bus_unlock(void)
{
    if (zw_rtos_active()) {
        (void)xSemaphoreGive(s_zw_mtx);
    }
}

/* ---------------- identify state machine ---------------------------------- */
enum {
    ID_IDLE = 0,        /* ready to send GetImage (subject to pacing) */
    ID_WAIT_IMAGE,      /* GetImage(0x01) in flight */
    ID_WAIT_GENCHAR,    /* GenChar(0x02, buf 1) in flight */
    ID_WAIT_SEARCH      /* Search(0x04, buf 1, 0..0xFFFF) in flight */
};

static uint8_t  s_id_step = ID_IDLE;
static uint32_t s_id_next_ms = 0;      /* earliest time for the next GetImage */

/* ---------------- enroll state machine ------------------------------------ */
enum {
    EN_IDLE = 0,
    EN_IMG_SEND,        /* waiting for the pacing gap, then GetImage(0x29) */
    EN_IMG_WAIT,        /* GetImage(0x29) in flight */
    EN_GEN_WAIT,        /* GenChar(0x02, buf idx+1) in flight */
    EN_MERGE_WAIT,      /* RegModel(0x05) in flight */
    EN_COUNT_WAIT,      /* ReadCount(0x1D) for the free page id */
    EN_STORE_WAIT,      /* Store(0x06, buf 1, page id) in flight */
    EN_VERIFY_WAIT      /* optional ReadCount(0x1D) after the store */
};

static uint8_t  s_en_step = EN_IDLE;
static uint8_t  s_en_idx = 0;           /* 0..4 -> character buffer s_en_idx + 1 */
static uint32_t s_en_next_ms = 0;       /* earliest time for the next GetImage */
static uint16_t s_en_page_id = 0;       /* page id chosen for the new template */
static uint8_t  s_en_need_release = 0;  /* wait until the finger is lifted */
static uint32_t s_en_release_ms = 0;    /* start of the finger-lift wait */

/* ============================================================================
 * USART2 interrupt: store one byte, note the time of the last byte.
 * No echo, no printf, no timer access in the ISR.
 * ========================================================================== */
void USART2_IRQHandler(void)
{
    uint8_t d;

    if (USART_GetITStatus(USART2, USART_IT_RXNE) != RESET) {
        d = (uint8_t)USART_ReceiveData(USART2);
        if (s_rx_cnt < ZW_RX_BUF_SIZE) {
            s_rx_buf[s_rx_cnt] = d;
            s_rx_cnt = (uint16_t)(s_rx_cnt + 1u);
        } else {
            s_rx_overflow = 1u;
        }
        s_rx_last_ms = bsp_tick_ms();
        USART_ClearITPendingBit(USART2, USART_IT_RXNE);
    } else if (USART_GetFlagStatus(USART2, USART_FLAG_ORE) != RESET) {
        /* overrun: the SR/DR read sequence clears ORE and RXNE */
        (void)USART_ReceiveData(USART2);
        s_rx_overflow = 1u;
    }
}

/* ============================================================================
 * Small time helpers (wrap-around safe, 1 ms tick)
 * ========================================================================== */
static uint8_t zw_time_reached(uint32_t now, uint32_t target_ms)
{
    return (uint8_t)(((int32_t)(now - target_ms)) >= 0);
}

static uint8_t zw_elapsed(uint32_t now, uint32_t start_ms, uint32_t ms)
{
    return (uint8_t)((uint32_t)(now - start_ms) >= ms);
}

/* ============================================================================
 * Frame builders (identical to the reference sfm.c)
 * ========================================================================== */
static uint16_t zw_sum16(const uint8_t *data, uint8_t len)
{
    uint16_t sum = 0;
    uint8_t  i;

    for (i = 0; i < len; i++) {
        sum = (uint16_t)(sum + data[i]);
    }
    return sum;
}

/* EF 01 FF FF FF FF 01 00 03 CMD CHK_H CHK_L  (12 bytes) */
static uint8_t zw_build_cmd(uint8_t *buf, uint8_t cmd)
{
    uint16_t sum;

    buf[0] = ZW_HDR0; buf[1] = ZW_HDR1;
    buf[2] = 0xFFu;   buf[3] = 0xFFu;
    buf[4] = 0xFFu;   buf[5] = 0xFFu;
    buf[6] = ZW_PID;
    buf[7] = 0x00u;
    buf[8] = 0x03u;
    buf[9] = cmd;

    sum = zw_sum16(&buf[6], 4u);
    buf[10] = (uint8_t)(sum >> 8);
    buf[11] = (uint8_t)(sum & 0xFFu);
    return 12u;
}

/* EF 01 FF FF FF FF 01 00 04 CMD P1 CHK_H CHK_L  (13 bytes) */
static uint8_t zw_build_cmd_1param(uint8_t *buf, uint8_t cmd, uint8_t p1)
{
    uint16_t sum;

    buf[0] = ZW_HDR0; buf[1] = ZW_HDR1;
    buf[2] = 0xFFu;   buf[3] = 0xFFu;
    buf[4] = 0xFFu;   buf[5] = 0xFFu;
    buf[6] = ZW_PID;
    buf[7] = 0x00u;
    buf[8] = 0x04u;
    buf[9] = cmd;
    buf[10] = p1;

    sum = zw_sum16(&buf[6], 5u);
    buf[11] = (uint8_t)(sum >> 8);
    buf[12] = (uint8_t)(sum & 0xFFu);
    return 13u;
}

/* EF 01 FF FF FF FF 01 00 08 04 buf_id start_H start_L num_H num_L CHK_H CHK_L
 * (17 bytes) */
static uint8_t zw_build_search(uint8_t *buf, uint8_t buf_id, uint16_t start_page, uint16_t page_num)
{
    uint16_t sum;

    buf[0] = ZW_HDR0; buf[1] = ZW_HDR1;
    buf[2] = 0xFFu;   buf[3] = 0xFFu;
    buf[4] = 0xFFu;   buf[5] = 0xFFu;
    buf[6] = ZW_PID;
    buf[7] = 0x00u;
    buf[8] = 0x08u;
    buf[9] = ZW_CMD_SEARCH;
    buf[10] = buf_id;
    buf[11] = (uint8_t)(start_page >> 8);
    buf[12] = (uint8_t)(start_page & 0xFFu);
    buf[13] = (uint8_t)(page_num >> 8);
    buf[14] = (uint8_t)(page_num & 0xFFu);

    sum = zw_sum16(&buf[6], 9u);
    buf[15] = (uint8_t)(sum >> 8);
    buf[16] = (uint8_t)(sum & 0xFFu);
    return 17u;
}

/* EF 01 FF FF FF FF 01 00 06 06 buf_id page_H page_L CHK_H CHK_L  (15 bytes) */
static uint8_t zw_build_store(uint8_t *buf, uint8_t buf_id, uint16_t page_id)
{
    uint16_t sum;

    buf[0] = ZW_HDR0; buf[1] = ZW_HDR1;
    buf[2] = 0xFFu;   buf[3] = 0xFFu;
    buf[4] = 0xFFu;   buf[5] = 0xFFu;
    buf[6] = ZW_PID;
    buf[7] = 0x00u;
    buf[8] = 0x06u;
    buf[9] = ZW_CMD_STORE;
    buf[10] = buf_id;
    buf[11] = (uint8_t)(page_id >> 8);
    buf[12] = (uint8_t)(page_id & 0xFFu);

    sum = zw_sum16(&buf[6], 7u);
    buf[13] = (uint8_t)(sum >> 8);
    buf[14] = (uint8_t)(sum & 0xFFu);
    return 15u;
}

/* ============================================================================
 * Receive buffer handling
 * ========================================================================== */

/* Drop everything in the receive path. RXNE interrupt is masked while the
 * buffer is reset so the ISR cannot race with it. */
static void zw_rx_reset(void)
{
    uint16_t guard = 0;

    USART_ITConfig(USART2, USART_IT_RXNE, DISABLE);
    while ((USART_GetFlagStatus(USART2, USART_FLAG_RXNE) != RESET) && (guard < 128u)) {
        (void)USART_ReceiveData(USART2);
        guard++;
    }
    if (USART_GetFlagStatus(USART2, USART_FLAG_ORE) != RESET) {
        (void)USART_ReceiveData(USART2);   /* SR/DR read sequence clears ORE */
    }
    s_rx_cnt      = 0;
    s_rx_overflow = 0;
    s_rx_last_ms  = 0;
    USART_ITConfig(USART2, USART_IT_RXNE, ENABLE);
}

/* True when a complete frame sits in the receive buffer:
 * at least one byte received and no new byte for ZW101_GAP_MS. */
static uint8_t zw_frame_ready(void)
{
    if (s_rx_cnt == 0u) {
        return 0u;
    }
    if ((uint32_t)(bsp_tick_ms() - s_rx_last_ms) >= ZW101_GAP_MS) {
        return 1u;
    }
    return 0u;
}

/* Move the received frame into s_resp[] and return the module confirmation
 * code (byte[9]), or ZW_BLK_ERROR (-2) when the frame is malformed. */
static int16_t zw_take_and_parse(void)
{
    uint16_t n;
    uint16_t i;

    USART_ITConfig(USART2, USART_IT_RXNE, DISABLE);
    n = s_rx_cnt;
    if (n > ZW_RX_BUF_SIZE) {
        n = ZW_RX_BUF_SIZE;
    }
    for (i = 0; i < n; i++) {
        s_resp[i] = s_rx_buf[i];
    }
    s_rx_cnt      = 0;
    s_rx_overflow = 0;
    s_rx_last_ms  = 0;
    USART_ITConfig(USART2, USART_IT_RXNE, ENABLE);

#if ZW101_DEBUG_EN
    printf("[ZW] resp(%u):", (unsigned int)n);
    for (i = 0; i < n; i++) {
        printf(" %02X", (unsigned int)s_resp[i]);
    }
    printf("\r\n");
#endif

    if (n < ZW_RESP_MIN_LEN) {
        return ZW_BLK_ERROR;
    }
    if ((s_resp[0] != ZW_HDR0) || (s_resp[1] != ZW_HDR1)) {
        return ZW_BLK_ERROR;
    }
    /* total frame length = 9 + LEN, LEN = resp[7]<<8 | resp[8] counts the
     * confirmation code + parameters + 2 checksum bytes */
    if (n != (uint16_t)((((uint16_t)s_resp[7] << 8) | s_resp[8]) + ZW_FRAME_OVERHEAD)) {
        return ZW_BLK_ERROR;
    }
    return (int16_t)s_resp[9];
}

/* Send one command frame: flush the receive path first, then push the bytes
 * polling TXE and TC with tick-based bounds (never blocks longer than ~3 ms
 * for a valid frame because TXE/TC are driven by the baud rate). */
static void zw_send(const uint8_t *buf, uint8_t len)
{
    uint8_t  i;
    uint32_t t0;
    uint8_t  suspend;

    zw_rx_reset();

    /* A 17-byte frame takes ~3 ms at 57600 baud and the module expects the
     * bytes back to back. Under FreeRTOS the AUTH task (prio 4) or TERMINAL
     * task (prio 3) could be preempted mid-frame by task_env/task_ui (prio
     * 6/5) for several ms, so task switching is suspended across the byte
     * push + TC wait (vTaskSuspendAll: ISRs stay enabled, no blocking RTOS
     * call inside, bounded ~3 ms). Skipped before the scheduler starts. */
    suspend = (xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED) ? 1u : 0u;
    if (suspend != 0u) {
        vTaskSuspendAll();
    }

    for (i = 0; i < len; i++) {
        t0 = bsp_tick_ms();
        while (USART_GetFlagStatus(USART2, USART_FLAG_TXE) == RESET) {
            if (zw_elapsed(bsp_tick_ms(), t0, ZW101_TX_TXE_MS)) {
                break;
            }
        }
        USART_SendData(USART2, buf[i]);
    }

    /* wait until the last stop bit has left the shift register */
    t0 = bsp_tick_ms();
    while (USART_GetFlagStatus(USART2, USART_FLAG_TC) == RESET) {
        if (zw_elapsed(bsp_tick_ms(), t0, ZW101_TX_TC_MS)) {
            break;
        }
    }

    if (suspend != 0u) {
        (void)xTaskResumeAll();
    }
}

/* ============================================================================
 * Response polling
 * ========================================================================== */

/* Non-blocking poll for the step() state machines.
 *   ZW_POLL_PENDING : response not complete yet (timeout not reached)
 *   ZW_POLL_TIMEOUT : no response within timeout_ms (receive path flushed)
 *   ZW_POLL_BAD     : overflow / malformed frame (receive path flushed)
 *   0               : frame parsed, module confirmation code in *status */
static int8_t zw_poll(uint32_t timeout_ms, int16_t *status)
{
    int16_t st;

    if (!zw_frame_ready()) {
        if (s_rx_overflow) {
            zw_rx_reset();
            return ZW_POLL_BAD;
        }
        if (zw_elapsed(bsp_tick_ms(), s_cmd_start_ms, timeout_ms)) {
            zw_rx_reset();
            return ZW_POLL_TIMEOUT;
        }
        return ZW_POLL_PENDING;
    }
    if (s_rx_overflow) {
        zw_rx_reset();
        return ZW_POLL_BAD;
    }

    st = zw_take_and_parse();
    if (st == ZW_BLK_ERROR) {
        return ZW_POLL_BAD;
    }
    *status = st;
    return 0;
}

/* Blocking command/response, used only by the boot handshake and the terminal
 * helpers. Returns the confirmation code or ZW_BLK_TIMEOUT / ZW_BLK_ERROR. */
static int16_t zw_transact_blocking(const uint8_t *cmd, uint8_t cmd_len, uint32_t timeout_ms)
{
    uint32_t t0;

    zw_send(cmd, cmd_len);
    t0 = bsp_tick_ms();

    for (;;) {
        if (s_rx_overflow) {
            if (zw_frame_ready()) {
                zw_rx_reset();
                return ZW_BLK_ERROR;
            }
        } else if (zw_frame_ready()) {
            return zw_take_and_parse();
        }

        if (zw_elapsed(bsp_tick_ms(), t0, timeout_ms)) {
            zw_rx_reset();
            return ZW_BLK_TIMEOUT;
        }
        delay_ms(1);
    }
}

/* A blocking transaction owns the bus: drop any in-flight step state. */
static void zw_block_prepare(void)
{
    s_id_step = ID_IDLE;
    s_id_next_ms = bsp_tick_ms() + ZW101_RESULT_GAP_MS;
    s_en_step = EN_IDLE;
    s_en_idx = 0;
    s_en_need_release = 0;
    s_en_page_id = 0;
}

/* ============================================================================
 * Identify (1:N search), non-blocking
 *
 *   ID_IDLE --GetImage(0x01)--> ID_WAIT_IMAGE
 *      status 0x00            : GenChar(0x02, buf 1)  -> ID_WAIT_GENCHAR
 *      status 0x02 (no finger): pace 80 ms, ID_IDLE, return ZW_NOFINGER
 *      anything else          : ZW_ERROR
 *   ID_WAIT_GENCHAR
 *      status 0x00            : Search(0x04, buf 1, page 0, num 0xFFFF) -> ID_WAIT_SEARCH
 *      anything else          : ZW_FAIL
 *   ID_WAIT_SEARCH
 *      status 0x00            : page = resp[10..11], score = resp[12..13], ZW_OK
 *      status 0x09            : ZW_FAIL
 *      anything else          : ZW_ERROR
 *   Each command has a 600 ms response timeout -> ZW_TIMEOUT.
 *   After any final result the next GetImage waits ZW101_RESULT_GAP_MS.
 * ========================================================================== */
static zw_result_t zw_identify_finish(zw_result_t res)
{
    s_id_step = ID_IDLE;
    s_id_next_ms = bsp_tick_ms() + ZW101_RESULT_GAP_MS;
    return res;
}

static zw_result_t zw_identify_step_impl(void)
{
    uint8_t  cmd[ZW_FRAME_MAX];
    uint8_t  len;
    uint32_t now;
    int16_t  st = 0;
    int8_t   r;

    if (s_en_step != EN_IDLE) {
        return ZW_BUSY;                 /* the bus belongs to the enrollment */
    }

    now = bsp_tick_ms();

    switch (s_id_step) {
    case ID_IDLE:
        if (!zw_time_reached(now, s_id_next_ms)) {
            return ZW_NOFINGER;         /* pacing gap, do not poll the sensor yet */
        }
        len = zw_build_cmd(cmd, ZW_CMD_GET_IMAGE_ID);
        zw_send(cmd, len);
        s_cmd_start_ms = bsp_tick_ms();
        s_id_step = ID_WAIT_IMAGE;
        return ZW_BUSY;

    case ID_WAIT_IMAGE:
        r = zw_poll(ZW101_CMD_TIMEOUT_MS, &st);
        if (r == ZW_POLL_PENDING) return ZW_BUSY;
        if (r == ZW_POLL_TIMEOUT) return zw_identify_finish(ZW_TIMEOUT);
        if (r == ZW_POLL_BAD)     return zw_identify_finish(ZW_ERROR);
        if (st == ZW_ACK_OK) {
            len = zw_build_cmd_1param(cmd, ZW_CMD_GEN_CHAR, 1u);
            zw_send(cmd, len);
            s_cmd_start_ms = bsp_tick_ms();
            s_id_step = ID_WAIT_GENCHAR;
            return ZW_BUSY;
        }
        if (st == ZW_ACK_NO_FINGER) {
            s_id_step = ID_IDLE;
            s_id_next_ms = bsp_tick_ms() + ZW101_PROBE_GAP_MS;
            return ZW_NOFINGER;
        }
        return zw_identify_finish(ZW_ERROR);

    case ID_WAIT_GENCHAR:
        r = zw_poll(ZW101_CMD_TIMEOUT_MS, &st);
        if (r == ZW_POLL_PENDING) return ZW_BUSY;
        if (r == ZW_POLL_TIMEOUT) return zw_identify_finish(ZW_TIMEOUT);
        if (r == ZW_POLL_BAD)     return zw_identify_finish(ZW_ERROR);
        if (st == ZW_ACK_OK) {
            len = zw_build_search(cmd, 1u, 0u, 0xFFFFu);
            zw_send(cmd, len);
            s_cmd_start_ms = bsp_tick_ms();
            s_id_step = ID_WAIT_SEARCH;
            return ZW_BUSY;
        }
        return zw_identify_finish(ZW_FAIL);

    case ID_WAIT_SEARCH:
        r = zw_poll(ZW101_CMD_TIMEOUT_MS, &st);
        if (r == ZW_POLL_PENDING) return ZW_BUSY;
        if (r == ZW_POLL_TIMEOUT) return zw_identify_finish(ZW_TIMEOUT);
        if (r == ZW_POLL_BAD)     return zw_identify_finish(ZW_ERROR);
        if (st == ZW_ACK_OK) {
            if (s_resp[8] < 7u) {       /* LEN: page id(2) + score(2) + chk(2) + code(1) */
                return zw_identify_finish(ZW_ERROR);
            }
            s_last_page_id = (uint16_t)(((uint16_t)s_resp[10] << 8) | s_resp[11]);
            s_last_score   = (uint16_t)(((uint16_t)s_resp[12] << 8) | s_resp[13]);
            return zw_identify_finish(ZW_OK);
        }
        if (st == ZW_ACK_NOT_FOUND) {
            return zw_identify_finish(ZW_FAIL);
        }
        return zw_identify_finish(ZW_ERROR);

    default:
        s_id_step = ID_IDLE;
        s_id_next_ms = now + ZW101_PROBE_GAP_MS;
        return ZW_BUSY;
    }
}

/* Non-blocking public entry: try-lock only. While the terminal task owns the
 * bus (blocking count/delete, up to ~1.2 s) the AUTH task simply gets
 * ZW_BUSY and retries on its next loop, so the keypad/RFID never stall. */
zw_result_t zw101_identify_step(void)
{
    zw_result_t r;

    if (zw_rtos_active()) {
        if (xSemaphoreTake(s_zw_mtx, (TickType_t)0) != pdTRUE) {
            return ZW_BUSY;
        }
        r = zw_identify_step_impl();
        (void)xSemaphoreGive(s_zw_mtx);
        return r;
    }
    return zw_identify_step_impl();
}

uint16_t zw101_last_page_id(void)
{
    return s_last_page_id;
}

uint16_t zw101_last_score(void)
{
    return s_last_score;
}

/* ============================================================================
 * Enrollment, non-blocking - same command sequence as reference sfm_reg_user()
 *
 *   stage 1..5, per press (i = 0..4, char buffer i+1):
 *     GetImage(0x29) paced every 80 ms while status 0x02 (no finger)
 *     GenChar(0x02, buf i+1)
 *     -> finger must be lifted before the next press is accepted
 *        (release seen as GetImage 0x02, or ZW101_RELEASE_WAIT_MS elapsed)
 *   stage 6:
 *     RegModel(0x05)
 *     ReadCount(0x1D)      -> next page id = count of valid templates
 *     Store(0x06, buf 1, page id) -> zw101_last_page_id() = page id
 *     ReadCount(0x1D)      -> informational verification only
 *   Every command has a 600 ms response timeout (ZW_TIMEOUT).
 *   Module refusal (non-zero status) -> ZW_FAIL.
 *   Overflow / malformed frame / truncated payload -> ZW_ERROR.
 *   Every final result returns the state machine to idle (stage 0).
 * ========================================================================== */
static zw_result_t zw_enroll_finish(zw_result_t res)
{
    s_en_step = EN_IDLE;
    s_en_idx = 0;
    s_en_need_release = 0;
    s_en_page_id = 0;

    /* keep identify quiet for a moment: the finger is still on the sensor */
    s_id_step = ID_IDLE;
    s_id_next_ms = bsp_tick_ms() + ZW101_RESULT_GAP_MS;
    return res;
}

static zw_result_t zw_enroll_step_impl(void)
{
    uint8_t  cmd[ZW_FRAME_MAX];
    uint8_t  len;
    uint32_t now;
    int16_t  st = 0;
    int8_t   r;

    now = bsp_tick_ms();

    switch (s_en_step) {
    case EN_IDLE:
        return ZW_IDLE;

    case EN_IMG_SEND:
        if (!zw_time_reached(now, s_en_next_ms)) {
            return ZW_NOFINGER;         /* pacing gap while waiting for the finger */
        }
        len = zw_build_cmd(cmd, ZW_CMD_GET_IMAGE_ENR);
        zw_send(cmd, len);
        s_cmd_start_ms = bsp_tick_ms();
        s_en_step = EN_IMG_WAIT;
        return ZW_BUSY;

    case EN_IMG_WAIT:
        r = zw_poll(ZW101_CMD_TIMEOUT_MS, &st);
        if (r == ZW_POLL_PENDING) return ZW_BUSY;
        if (r == ZW_POLL_TIMEOUT) return zw_enroll_finish(ZW_TIMEOUT);
        if (r == ZW_POLL_BAD)     return zw_enroll_finish(ZW_ERROR);
        now = bsp_tick_ms();
        if (st == ZW_ACK_OK) {
            if (s_en_need_release) {
                /* a finger is still resting on the sensor: drop the image and
                 * wait until it is lifted so the next press is a new capture */
                if (!zw_elapsed(now, s_en_release_ms, ZW101_RELEASE_WAIT_MS)) {
                    s_en_next_ms = now + ZW101_ENROLL_GAP_MS;
                    s_en_step = EN_IMG_SEND;
                    return ZW_NOFINGER;
                }
                s_en_need_release = 0;  /* no lift reported in time: accept anyway */
            }
            len = zw_build_cmd_1param(cmd, ZW_CMD_GEN_CHAR, (uint8_t)(s_en_idx + 1u));
            zw_send(cmd, len);
            s_cmd_start_ms = bsp_tick_ms();
            s_en_step = EN_GEN_WAIT;
            return ZW_BUSY;
        }
        if (st == ZW_ACK_NO_FINGER) {
            s_en_need_release = 0;
            s_en_next_ms = now + ZW101_ENROLL_GAP_MS;
            s_en_step = EN_IMG_SEND;
            return ZW_NOFINGER;
        }
        return zw_enroll_finish(ZW_FAIL);

    case EN_GEN_WAIT:
        r = zw_poll(ZW101_CMD_TIMEOUT_MS, &st);
        if (r == ZW_POLL_PENDING) return ZW_BUSY;
        if (r == ZW_POLL_TIMEOUT) return zw_enroll_finish(ZW_TIMEOUT);
        if (r == ZW_POLL_BAD)     return zw_enroll_finish(ZW_ERROR);
        if (st != ZW_ACK_OK)      return zw_enroll_finish(ZW_FAIL);
        now = bsp_tick_ms();
        if ((uint8_t)(s_en_idx + 1u) < ZW101_ENROLL_TIMES) {
            s_en_idx++;
            s_en_need_release = 1;
            s_en_release_ms = now;
            s_en_next_ms = now + ZW101_ENROLL_GAP_MS;
            s_en_step = EN_IMG_SEND;
            return ZW_BUSY;             /* next call reports the new stage */
        }
        /* all buffers captured: merge them into one template */
        len = zw_build_cmd(cmd, ZW_CMD_REG_MODEL);
        zw_send(cmd, len);
        s_cmd_start_ms = bsp_tick_ms();
        s_en_step = EN_MERGE_WAIT;
        return ZW_BUSY;

    case EN_MERGE_WAIT:
        r = zw_poll(ZW101_CMD_TIMEOUT_MS, &st);
        if (r == ZW_POLL_PENDING) return ZW_BUSY;
        if (r == ZW_POLL_TIMEOUT) return zw_enroll_finish(ZW_TIMEOUT);
        if (r == ZW_POLL_BAD)     return zw_enroll_finish(ZW_ERROR);
        if (st != ZW_ACK_OK)      return zw_enroll_finish(ZW_FAIL);
        len = zw_build_cmd(cmd, ZW_CMD_READ_COUNT);
        zw_send(cmd, len);
        s_cmd_start_ms = bsp_tick_ms();
        s_en_step = EN_COUNT_WAIT;
        return ZW_BUSY;

    case EN_COUNT_WAIT:
        r = zw_poll(ZW101_CMD_TIMEOUT_MS, &st);
        if (r == ZW_POLL_PENDING) return ZW_BUSY;
        if (r == ZW_POLL_TIMEOUT) return zw_enroll_finish(ZW_TIMEOUT);
        if (r == ZW_POLL_BAD)     return zw_enroll_finish(ZW_ERROR);
        if (st != ZW_ACK_OK)      return zw_enroll_finish(ZW_FAIL);
        if (s_resp[8] < 5u)       return zw_enroll_finish(ZW_ERROR);  /* LEN: count(2) */
        /* next free page id = number of valid templates already stored */
        s_en_page_id = (uint16_t)(((uint16_t)s_resp[10] << 8) | s_resp[11]);
        len = zw_build_store(cmd, 1u, s_en_page_id);
        zw_send(cmd, len);
        s_cmd_start_ms = bsp_tick_ms();
        s_en_step = EN_STORE_WAIT;
        return ZW_BUSY;

    case EN_STORE_WAIT:
        r = zw_poll(ZW101_CMD_TIMEOUT_MS, &st);
        if (r == ZW_POLL_PENDING) return ZW_BUSY;
        if (r == ZW_POLL_TIMEOUT) return zw_enroll_finish(ZW_TIMEOUT);
        if (r == ZW_POLL_BAD)     return zw_enroll_finish(ZW_ERROR);
        if (st != ZW_ACK_OK)      return zw_enroll_finish(ZW_FAIL);
        s_last_page_id = s_en_page_id;
        /* optional verification read, as in the reference implementation */
        len = zw_build_cmd(cmd, ZW_CMD_READ_COUNT);
        zw_send(cmd, len);
        s_cmd_start_ms = bsp_tick_ms();
        s_en_step = EN_VERIFY_WAIT;
        return ZW_BUSY;

    case EN_VERIFY_WAIT:
        r = zw_poll(ZW101_CMD_TIMEOUT_MS, &st);
        if (r == ZW_POLL_PENDING) {
            return ZW_BUSY;
        }
        /* the template is already stored; this read is informational only */
        return zw_enroll_finish(ZW_OK);

    default:
        return zw_enroll_finish(ZW_IDLE);
    }
}

/* Non-blocking public entry: try-lock only, see zw101_identify_step(). */
zw_result_t zw101_enroll_step(void)
{
    zw_result_t r;

    if (zw_rtos_active()) {
        if (xSemaphoreTake(s_zw_mtx, (TickType_t)0) != pdTRUE) {
            return ZW_BUSY;
        }
        r = zw_enroll_step_impl();
        (void)xSemaphoreGive(s_zw_mtx);
        return r;
    }
    return zw_enroll_step_impl();
}

static void zw_enroll_begin_impl(void)
{
    uint32_t now = bsp_tick_ms();

    zw_rx_reset();                      /* drop anything that was in flight */

    s_id_step = ID_IDLE;
    s_id_next_ms = now + ZW101_RESULT_GAP_MS;

    s_en_idx = 0;
    s_en_page_id = 0;
    s_en_need_release = 0;
    s_en_release_ms = now;
    s_en_next_ms = now;                 /* first GetImage right away */
    s_en_step = EN_IMG_SEND;
}

void zw101_enroll_begin(void)
{
    zw_bus_lock();
    zw_enroll_begin_impl();
    zw_bus_unlock();
}

uint8_t zw101_enroll_stage(void)
{
    switch (s_en_step) {
    case EN_IDLE:
        return 0u;
    case EN_IMG_SEND:
    case EN_IMG_WAIT:
    case EN_GEN_WAIT:
        return (uint8_t)(s_en_idx + 1u);    /* collecting press 1..5 */
    default:
        return 6u;                          /* merging / storing */
    }
}

static void zw_enroll_cancel_impl(void)
{
    if (s_en_step == EN_IDLE) {
        return;
    }
    zw_rx_reset();
    (void)zw_enroll_finish(ZW_IDLE);
}

void zw101_enroll_cancel(void)
{
    zw_bus_lock();
    zw_enroll_cancel_impl();
    zw_bus_unlock();
}

/* ============================================================================
 * Public API: init, boot handshake, terminal helpers
 * ========================================================================== */
void zw101_init(uint32_t baud)
{
    GPIO_InitTypeDef  gpio;
    USART_InitTypeDef usart;
    NVIC_InitTypeDef  nvic;
    uint16_t i;
    uint16_t guard = 0;

    /* create the bus mutex before anything can use the module; creation is
     * allowed before the scheduler starts (boot is single-threaded here) */
    if (s_zw_mtx == NULL) {
        s_zw_mtx = xSemaphoreCreateMutex();
    }

    if (baud == 0u) {
        baud = ZW101_USART_BAUD;
    }

    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOA, ENABLE);
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_USART2, ENABLE);

    /* PA2 = USART2_TX, PA3 = USART2_RX, alternate function push-pull */
    gpio.GPIO_Pin   = GPIO_Pin_2 | GPIO_Pin_3;
    gpio.GPIO_Mode  = GPIO_Mode_AF;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    gpio.GPIO_OType = GPIO_OType_PP;
    gpio.GPIO_PuPd  = GPIO_PuPd_NOPULL;
    GPIO_Init(GPIOA, &gpio);

    GPIO_PinAFConfig(GPIOA, GPIO_PinSource2, GPIO_AF_USART2);
    GPIO_PinAFConfig(GPIOA, GPIO_PinSource3, GPIO_AF_USART2);

    /* 8 data bits, 1 stop bit, no parity, no flow control, RX + TX */
    usart.USART_BaudRate            = baud;
    usart.USART_WordLength          = USART_WordLength_8b;
    usart.USART_StopBits            = USART_StopBits_1;
    usart.USART_Parity              = USART_Parity_No;
    usart.USART_HardwareFlowControl = USART_HardwareFlowControl_None;
    usart.USART_Mode                = USART_Mode_Rx | USART_Mode_Tx;
    USART_Init(USART2, &usart);

    nvic.NVIC_IRQChannel                   = USART2_IRQn;
    nvic.NVIC_IRQChannelPreemptionPriority = 2;
    nvic.NVIC_IRQChannelSubPriority        = 0;
    nvic.NVIC_IRQChannelCmd                = ENABLE;
    NVIC_Init(&nvic);

    /* reset the receive buffer and both state machines */
    USART_ITConfig(USART2, USART_IT_RXNE, DISABLE);
    while ((USART_GetFlagStatus(USART2, USART_FLAG_RXNE) != RESET) && (guard < 128u)) {
        (void)USART_ReceiveData(USART2);
        guard++;
    }
    if (USART_GetFlagStatus(USART2, USART_FLAG_ORE) != RESET) {
        (void)USART_ReceiveData(USART2);
    }
    s_rx_cnt      = 0;
    s_rx_overflow = 0;
    s_rx_last_ms  = 0;
    for (i = 0; i < ZW_RX_BUF_SIZE; i++) {
        s_resp[i] = 0;
    }

    s_cmd_start_ms    = 0;
    s_last_page_id    = 0;
    s_last_score      = 0;
    s_id_step         = ID_IDLE;
    s_id_next_ms      = 0;
    s_en_step         = EN_IDLE;
    s_en_idx          = 0;
    s_en_next_ms      = 0;
    s_en_page_id      = 0;
    s_en_need_release = 0;
    s_en_release_ms   = 0;

    USART_ClearITPendingBit(USART2, USART_IT_RXNE);
    USART_ITConfig(USART2, USART_IT_RXNE, ENABLE);
    USART_Cmd(USART2, ENABLE);
}

static zw_result_t zw_handshake_impl(void)
{
    uint8_t cmd[ZW_FRAME_MAX];
    uint8_t len;
    int16_t st;

    zw_block_prepare();
    len = zw_build_cmd(cmd, ZW_CMD_HANDSHAKE);
    st = zw_transact_blocking(cmd, len, ZW101_HS_TIMEOUT_MS);
    if (st == ZW_BLK_TIMEOUT) {
        return ZW_TIMEOUT;
    }
    if (st == ZW_ACK_OK) {
        return ZW_OK;
    }
    return ZW_ERROR;
}

zw_result_t zw101_handshake(void)
{
    zw_result_t r;

    zw_bus_lock();
    r = zw_handshake_impl();
    zw_bus_unlock();
    return r;
}

static zw_result_t zw_delete_all_impl(void)
{
    uint8_t cmd[ZW_FRAME_MAX];
    uint8_t len;
    int16_t st;

    zw_block_prepare();
    len = zw_build_cmd(cmd, ZW_CMD_DELETE_ALL);
    st = zw_transact_blocking(cmd, len, ZW101_TERM_TIMEOUT_MS);
    if (st == ZW_BLK_TIMEOUT) {
        return ZW_TIMEOUT;
    }
    if (st == ZW_BLK_ERROR) {
        return ZW_ERROR;
    }
    if (st == ZW_ACK_OK) {
        return ZW_OK;
    }
    return ZW_FAIL;
}

zw_result_t zw101_delete_all(void)
{
    zw_result_t r;

    zw_bus_lock();
    r = zw_delete_all_impl();
    zw_bus_unlock();
    return r;
}

static zw_result_t zw_get_count_impl(uint16_t *count)
{
    uint8_t cmd[ZW_FRAME_MAX];
    uint8_t len;
    int16_t st;

    if (count == 0) {
        return ZW_ERROR;
    }
    zw_block_prepare();
    len = zw_build_cmd(cmd, ZW_CMD_READ_COUNT);
    st = zw_transact_blocking(cmd, len, ZW101_TERM_TIMEOUT_MS);
    if (st == ZW_BLK_TIMEOUT) {
        return ZW_TIMEOUT;
    }
    if (st == ZW_BLK_ERROR) {
        return ZW_ERROR;
    }
    if (st != ZW_ACK_OK) {
        return ZW_FAIL;
    }
    if (s_resp[8] < 5u) {               /* LEN: count(2) + chk(2) + code(1) */
        return ZW_ERROR;
    }
    *count = (uint16_t)(((uint16_t)s_resp[10] << 8) | s_resp[11]);
    return ZW_OK;
}

zw_result_t zw101_get_count(uint16_t *count)
{
    zw_result_t r;

    zw_bus_lock();
    r = zw_get_count_impl(count);
    zw_bus_unlock();
    return r;
}
