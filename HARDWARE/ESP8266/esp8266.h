#ifndef __ESP8266_H
#define __ESP8266_H

#include "stm32f4xx.h"

/* ESP8266 WiFi module on USART3 (PB10 TX / PB11 RX, 115200 8N1), ported from
 * D:/stm32_code/1217-IOT.  Raw AT + MQTT 3.1.1 client for Bemfa cloud:
 *   esp8266_init()        - USART3 + RX interrupt (call once at boot)
 *   esp8266_wifi_join()   - +++ / CIPMODE=0 / AT / ATE0 / CWMODE=1 / CWJAP
 *   esp8266_tcp_connect() - CIPCLOSE + CIPSTART TCP BEMFA_HOST:BEMFA_PORT
 *   esp8266_mqtt_connect()- MQTT CONNECT (client id = BEMFA_UID), CONNACK check
 *   esp8266_mqtt_publish()- MQTT PUBLISH QoS0, waits for "SEND OK"
 *   esp8266_link_alive()  - 0 when an unsolicited CLOSED / WIFI DISCONNECT
 *                           was seen in the receive buffer
 *   esp8266_link_reset()  - drop the receive buffer before reconnecting
 * All blocking waits are tick based and yield through delay_ms(); only the
 * CLOUD task may call these functions. */

void    esp8266_init(void);
uint8_t esp8266_wifi_join(void);
uint8_t esp8266_tcp_connect(void);
uint8_t esp8266_mqtt_connect(void);
uint8_t esp8266_mqtt_publish(const char *topic, const uint8_t *payload, uint16_t len);
uint8_t esp8266_link_alive(void);
void    esp8266_link_reset(void);
uint8_t esp8266_rx_overflowed(void);

#endif
