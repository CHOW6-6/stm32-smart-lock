#include "app_cloud.h"
#include "board_config.h"
#include "esp8266.h"
#include "app_store.h"
#include "app_env.h"
#include "app_events.h"
#include "bsp_tick.h"
#include "app_strings_gbk.h"
#include "gbk_utf8.h"
#include <stdio.h>
#include <string.h>
#include "FreeRTOS.h"
#include "task.h"
#include "app_log.h"

#define CLOUD_Q_LEN         8u
#define CLOUD_MSG_MAX       64u
#define CLOUD_FAIL_LOG_MS   30000u
#define CLOUD_BOOT_DELAY_MS 300u

typedef struct {
    uint8_t  src;
    uint16_t id;
} cloud_item_t;

static cloud_item_t s_q[CLOUD_Q_LEN];
static volatile uint8_t s_q_head = 0u;
static volatile uint8_t s_q_tail = 0u;

static volatile uint8_t  s_online = 0u;
static volatile uint8_t  s_wifi_ok = 0u;
static volatile uint32_t s_tx_ok = 0u;
static volatile uint32_t s_tx_fail = 0u;
static volatile uint32_t s_retry_at = 0u;
static volatile uint32_t s_last_env_ms = 0u;
static volatile uint8_t  s_env_now = 0u;
static volatile uint8_t  s_reconnect_req = 0u;
static uint32_t s_last_fail_log = 0u;
static char s_last_msg[48];

static void cloud_copy_name(const uint8_t *name, char out[APP_NAME_LEN + 1u])
{
    memcpy(out, name, APP_NAME_LEN);
    out[APP_NAME_LEN] = '\0';
}

/* Build the GBK door-open message for one event:
 *   fingerprint / card -> "<owner name> + unlock phrase"
 *   keypad / LCD / terminal -> "admin + unlock phrase"
 * Returns 0 for SRC_NONE. */
static uint8_t cloud_build_open_msg(uint8_t src, uint16_t id, char *out, uint16_t max)
{
    uint8_t name[APP_NAME_LEN];
    char nb[APP_NAME_LEN + 1u];
    const char *suffix;
    const char *who;

    memset(name, 0, sizeof(name));
    switch(src) {
    case SRC_FP:
        (void)app_store_fp_name_copy(id, name);
        suffix = TXT_CLOUD_OPEN_FP;
        break;
    case SRC_RFID:
        (void)app_store_card_name_copy((uint8_t)id, name);
        suffix = TXT_CLOUD_OPEN_CARD;
        break;
    case SRC_KEYPAD:
        suffix = TXT_CLOUD_OPEN_PWD;
        break;
    case SRC_LCD:
        suffix = TXT_CLOUD_OPEN_LCD;
        break;
    case SRC_TERMINAL:
        suffix = TXT_CLOUD_OPEN_TERM;
        break;
    default:
        return 0u;
    }
    cloud_copy_name(name, nb);
    if(src == SRC_FP || src == SRC_RFID) {
        who = (nb[0] != '\0') ? nb : TXT_CLOUD_DEFAULT_USER;
    } else {
        who = TXT_CLOUD_ADMIN;
    }
    (void)snprintf(out, max, "%s%s", who, suffix);
    return 1u;
}

static uint8_t cloud_publish_gbk(const char *topic, const char *gbk_msg)
{
    uint8_t utf8[96];
    uint16_t n;

    n = gbk_to_utf8((const uint8_t *)gbk_msg, (uint16_t)strlen(gbk_msg),
                    utf8, (uint16_t)sizeof(utf8));
    if(n == 0u) {
        return 0u;
    }
    return esp8266_mqtt_publish(topic, utf8, n);
}

static void cloud_fail_log(uint32_t now)
{
    if(s_last_fail_log == 0u || (uint32_t)(now - s_last_fail_log) >= CLOUD_FAIL_LOG_MS) {
        s_last_fail_log = now;
        printf(TXT_CLOUD_CONN_FAIL "\r\n");
    }
}

static uint8_t cloud_do_connect(void)
{
    s_wifi_ok = 0u;
    s_online = 0u;
    if(esp8266_wifi_join() == 0u) {
        return 0u;
    }
    s_wifi_ok = 1u;
    printf(TXT_CLOUD_WIFI_OK "\r\n");
    if(esp8266_tcp_connect() == 0u) {
        return 0u;
    }
    if(esp8266_mqtt_connect() == 0u) {
        return 0u;
    }
    s_online = 1u;
    s_last_fail_log = 0u;
    s_last_env_ms = bsp_tick_ms() - CLOUD_ENV_PERIOD_MS;   /* publish env soon */
    printf(TXT_CLOUD_MQTT_OK "\r\n");
    return 1u;
}

void app_cloud_init(void)
{
    uint8_t i;

    s_q_head = 0u;
    s_q_tail = 0u;
    s_online = 0u;
    s_wifi_ok = 0u;
    s_tx_ok = 0u;
    s_tx_fail = 0u;
    s_env_now = 0u;
    s_reconnect_req = 0u;
    s_last_env_ms = 0u;
    s_last_fail_log = 0u;
    s_last_msg[0] = '\0';
    for(i = 0u; i < CLOUD_Q_LEN; i++) {
        s_q[i].src = SRC_NONE;
        s_q[i].id = 0u;
    }
    s_retry_at = bsp_tick_ms() + CLOUD_BOOT_DELAY_MS;
}

void app_cloud_notify_open(uint8_t src, uint16_t id)
{
    uint8_t next;

    if(src == SRC_NONE) {
        return;
    }
    taskENTER_CRITICAL();
    next = (uint8_t)((s_q_head + 1u) % CLOUD_Q_LEN);
    if(next == s_q_tail) {
        /* queue full: drop the oldest event, keep the newest */
        s_q_tail = (uint8_t)((s_q_tail + 1u) % CLOUD_Q_LEN);
    }
    s_q[s_q_head].src = src;
    s_q[s_q_head].id = id;
    s_q_head = next;
    taskEXIT_CRITICAL();
}

static uint8_t cloud_queue_pop(cloud_item_t *out)
{
    uint8_t ok = 0u;

    taskENTER_CRITICAL();
    if(s_q_tail != s_q_head) {
        *out = s_q[s_q_tail];
        s_q_tail = (uint8_t)((s_q_tail + 1u) % CLOUD_Q_LEN);
        ok = 1u;
    }
    taskEXIT_CRITICAL();
    return ok;
}

static uint8_t cloud_queue_len(void)
{
    uint8_t head = s_q_head;
    uint8_t tail = s_q_tail;
    return (uint8_t)((head + CLOUD_Q_LEN - tail) % CLOUD_Q_LEN);
}

void app_cloud_task(uint32_t now_ms)
{
    uint32_t now;
    cloud_item_t it;

    (void)now_ms;

    if(s_reconnect_req != 0u) {
        s_reconnect_req = 0u;
        if(s_online != 0u || s_wifi_ok != 0u) {
            printf(TXT_CLOUD_RECONNECT "\r\n");
        }
        s_online = 0u;
        s_wifi_ok = 0u;
        esp8266_link_reset();
        s_retry_at = bsp_tick_ms();
    }

    if(s_online == 0u) {
        if((int32_t)(bsp_tick_ms() - s_retry_at) < 0) {
            return;
        }
        if(cloud_do_connect() == 0u) {
            now = bsp_tick_ms();
            s_online = 0u;
            esp8266_link_reset();
            s_retry_at = now + CLOUD_RETRY_MS;
            cloud_fail_log(now);
            return;
        }
    }

    now = bsp_tick_ms();
    if(esp8266_link_alive() == 0u) {
        s_online = 0u;
        s_wifi_ok = 0u;
        esp8266_link_reset();
        s_retry_at = now;
        printf(TXT_CLOUD_RECONNECT "\r\n");
        return;
    }

    /* one queued door event per call (kept at the queue head until sent) */
    if(cloud_queue_len() != 0u) {
        char msg[CLOUD_MSG_MAX];

        taskENTER_CRITICAL();
        it = s_q[s_q_tail];
        taskEXIT_CRITICAL();
        msg[0] = '\0';
        if(cloud_build_open_msg(it.src, it.id, msg, (uint16_t)sizeof(msg)) != 0u) {
            if(cloud_publish_gbk(BEMFA_TOPIC_DOOR, msg) != 0u) {
                (void)cloud_queue_pop(&it);
                taskENTER_CRITICAL();
                s_tx_ok++;
                strncpy(s_last_msg, msg, sizeof(s_last_msg) - 1u);
                s_last_msg[sizeof(s_last_msg) - 1u] = '\0';
                taskEXIT_CRITICAL();
                printf(TXT_CLOUD_DOOR_SENT "\r\n", msg);
            } else {
                taskENTER_CRITICAL();
                s_tx_fail++;
                taskEXIT_CRITICAL();
                printf(TXT_CLOUD_DOOR_FAIL "\r\n");
                s_online = 0u;
                s_wifi_ok = 0u;
                esp8266_link_reset();
                s_retry_at = now;
                return;
            }
        } else {
            (void)cloud_queue_pop(&it);
        }
    }

    /* temperature / humidity: every CLOUD_ENV_PERIOD_MS or on request */
    now = bsp_tick_ms();
    if(s_env_now != 0u || (uint32_t)(now - s_last_env_ms) >= CLOUD_ENV_PERIOD_MS) {
        int16_t t = 0, h = 0;
        uint8_t env = app_env_get(&t, &h);
        uint8_t manual = s_env_now;
        char msg[CLOUD_MSG_MAX];

        s_env_now = 0u;
        if((env & 3u) == 3u) {
            (void)snprintf(msg, sizeof(msg), TXT_CLOUD_ENV_FMT,
                           (int)(t / 10), (int)(t % 10), (int)(h / 10), (int)(h % 10));
        } else {
            strncpy(msg, TXT_CLOUD_ENV_INVALID, sizeof(msg) - 1u);
            msg[sizeof(msg) - 1u] = '\0';
        }
        if(cloud_publish_gbk(BEMFA_TOPIC_ENV, msg) != 0u) {
            taskENTER_CRITICAL();
            s_tx_ok++;
            s_last_env_ms = bsp_tick_ms();
            taskEXIT_CRITICAL();
            if(manual != 0u) {
                printf(TXT_CLOUD_ENV_SENT "\r\n", msg);
            }
        } else {
            taskENTER_CRITICAL();
            s_tx_fail++;
            taskEXIT_CRITICAL();
            printf(TXT_CLOUD_ENV_FAIL "\r\n");
            if(manual != 0u) {
                s_env_now = 1u;     /* retry after reconnect */
            }
            s_online = 0u;
            s_wifi_ok = 0u;
            esp8266_link_reset();
            s_retry_at = now;
        }
    }
}

uint8_t app_cloud_is_online(void)
{
    return s_online;
}

void app_cloud_publish_env_now(void)
{
    s_env_now = 1u;
}

void app_cloud_request_reconnect(void)
{
    s_reconnect_req = 1u;
}

void app_cloud_get_status(app_cloud_status_t *st)
{
    if(st == NULL) {
        return;
    }
    taskENTER_CRITICAL();
    st->wifi_ok = s_wifi_ok;
    st->mqtt_ok = s_online;
    st->tx_ok = s_tx_ok;
    st->tx_fail = s_tx_fail;
    st->queue_len = cloud_queue_len();
    strncpy(st->last_msg, s_last_msg, sizeof(st->last_msg) - 1u);
    st->last_msg[sizeof(st->last_msg) - 1u] = '\0';
    taskEXIT_CRITICAL();
}
