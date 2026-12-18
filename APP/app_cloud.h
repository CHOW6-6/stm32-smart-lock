#ifndef __APP_CLOUD_H
#define __APP_CLOUD_H

#include "stm32f4xx.h"

/* Bemfa cloud reporter (runs in its own low priority CLOUD task):
 *  - keeps the ESP8266 link up (WiFi -> TCP -> MQTT CONNECT), retries every
 *    CLOUD_RETRY_MS on failure;
 *  - publishes every real door-open transition (door_fsm -> notify_open) to
 *    BEMFA_TOPIC_DOOR as UTF-8 Chinese text, e.g. "<name> + fingerprint
 *    unlock phrase" (GBK text built from app_strings_gbk.h, converted to
 *    UTF-8 with gbk_utf8.c before publishing);
 *  - publishes the current DHT11 temperature/humidity to BEMFA_TOPIC_ENV
 *    every CLOUD_ENV_PERIOD_MS (or immediately on request). */

typedef struct {
    uint8_t  wifi_ok;       /* 1 = WiFi association succeeded */
    uint8_t  mqtt_ok;       /* 1 = MQTT session online */
    uint32_t tx_ok;         /* successful publishes */
    uint32_t tx_fail;       /* failed publishes */
    uint8_t  queue_len;     /* pending door events */
    char     last_msg[48];  /* last door message sent (GBK), "" if none */
} app_cloud_status_t;

void    app_cloud_init(void);
void    app_cloud_task(uint32_t now_ms);
void    app_cloud_notify_open(uint8_t src, uint16_t id);
uint8_t app_cloud_is_online(void);
void    app_cloud_publish_env_now(void);
void    app_cloud_request_reconnect(void);
void    app_cloud_get_status(app_cloud_status_t *st);

#endif
