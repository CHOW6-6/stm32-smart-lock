#include "esp8266.h"
#include "board_config.h"
#include "bsp_tick.h"
#include "delay.h"
#include "sys.h"
#include "FreeRTOS.h"
#include "task.h"
#include <stdio.h>
#include <string.h>

#define ESP_RX_BUF_SIZE     512u
#define ESP_PKT_MAX         256u

static uint8_t  s_rx_buf[ESP_RX_BUF_SIZE];
static volatile uint16_t s_rx_len = 0u;
static volatile uint8_t  s_rx_ovf = 0u;
static uint8_t  s_pkt[ESP_PKT_MAX];

/* USART3 interrupt: one byte per RXNE/ORE, no RTOS calls, no echo. */
void USART3_IRQHandler(void)
{
    uint16_t sr = USART3->SR;

    if((sr & (uint16_t)(USART_SR_RXNE | USART_SR_ORE)) != 0u) {
        uint8_t ch = (uint8_t)(USART3->DR & 0xFFu);
        if(s_rx_len < (ESP_RX_BUF_SIZE - 1u)) {
            s_rx_buf[s_rx_len++] = ch;
        } else {
            s_rx_ovf = 1u;
        }
    }
}

void esp8266_init(void)
{
    GPIO_InitTypeDef  gpio;
    USART_InitTypeDef us;
    NVIC_InitTypeDef  nv;

    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOB, ENABLE);
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_USART3, ENABLE);

    GPIO_PinAFConfig(GPIOB, GPIO_PinSource10, GPIO_AF_USART3);
    GPIO_PinAFConfig(GPIOB, GPIO_PinSource11, GPIO_AF_USART3);

    gpio.GPIO_Pin   = GPIO_Pin_10 | GPIO_Pin_11;
    gpio.GPIO_Mode  = GPIO_Mode_AF;
    gpio.GPIO_OType = GPIO_OType_PP;
    gpio.GPIO_PuPd  = GPIO_PuPd_UP;
    gpio.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_Init(GPIOB, &gpio);

    us.USART_BaudRate            = ESP8266_USART_BAUD;
    us.USART_WordLength          = USART_WordLength_8b;
    us.USART_StopBits            = USART_StopBits_1;
    us.USART_Parity              = USART_Parity_No;
    us.USART_HardwareFlowControl = USART_HardwareFlowControl_None;
    us.USART_Mode                = USART_Mode_Rx | USART_Mode_Tx;
    USART_Init(USART3, &us);

    s_rx_len = 0u;
    s_rx_ovf = 0u;

    nv.NVIC_IRQChannel                   = USART3_IRQn;
    nv.NVIC_IRQChannelPreemptionPriority = 2;
    nv.NVIC_IRQChannelSubPriority        = 0;
    nv.NVIC_IRQChannelCmd                = ENABLE;
    NVIC_Init(&nv);

    USART_ITConfig(USART3, USART_IT_RXNE, ENABLE);
    USART_Cmd(USART3, ENABLE);
}

static void esp_rx_clear(void)
{
    USART_ITConfig(USART3, USART_IT_RXNE, DISABLE);
    s_rx_len = 0u;
    s_rx_ovf = 0u;
    (void)USART3->SR;
    (void)USART3->DR;
    USART_ITConfig(USART3, USART_IT_RXNE, ENABLE);
}

static void esp_send_bytes(const uint8_t *d, uint16_t n)
{
    uint16_t i;
    uint8_t suspend;
    uint32_t t0;

    /* A frame can take up to ~15 ms at 115200; keep it back-to-back so a
     * higher priority task cannot stretch it mid-packet (same idea as the
     * ZW101 zw_send fix).  ISRs stay enabled. */
    suspend = (xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED) ? 1u : 0u;
    if(suspend != 0u) {
        vTaskSuspendAll();
    }
    for(i = 0u; i < n; i++) {
        t0 = bsp_tick_ms();
        while(USART_GetFlagStatus(USART3, USART_FLAG_TXE) == RESET) {
            if((uint32_t)(bsp_tick_ms() - t0) >= 2u) {
                break;
            }
        }
        USART_SendData(USART3, d[i]);
    }
    t0 = bsp_tick_ms();
    while(USART_GetFlagStatus(USART3, USART_FLAG_TC) == RESET) {
        if((uint32_t)(bsp_tick_ms() - t0) >= 5u) {
            break;
        }
    }
    if(suspend != 0u) {
        (void)xTaskResumeAll();
    }
}

static void esp_send_str(const char *s)
{
    esp_send_bytes((const uint8_t *)s, (uint16_t)strlen(s));
}

/* Raw byte search over the receive buffer (responses contain 0x00 bytes, so
 * strstr must not be used). */
static uint8_t rx_contains(const char *tok)
{
    uint16_t n = s_rx_len;
    uint16_t tl = (uint16_t)strlen(tok);
    uint16_t i, j;

    if(tl == 0u) {
        return 1u;
    }
    if(n < tl) {
        return 0u;
    }
    for(i = 0u; i <= (uint16_t)(n - tl); i++) {
        for(j = 0u; j < tl; j++) {
            if(s_rx_buf[i + j] != (uint8_t)tok[j]) {
                break;
            }
        }
        if(j == tl) {
            return 1u;
        }
    }
    return 0u;
}

/* Wait for ok1/ok2 (success) or fail token / ERROR / CLOSED (failure).
 * Returns 1 = ok, -1 = failure, 0 = timeout. */
static int8_t esp_wait(const char *ok1, const char *ok2, const char *fail, uint32_t timeout_ms)
{
    uint32_t t0 = bsp_tick_ms();

    for(;;) {
        if(ok1 != NULL && rx_contains(ok1)) {
            return 1;
        }
        if(ok2 != NULL && rx_contains(ok2)) {
            return 1;
        }
        if(fail != NULL && rx_contains(fail)) {
            return -1;
        }
        if(rx_contains("ERROR") || rx_contains("CLOSED")) {
            return -1;
        }
        if((uint32_t)(bsp_tick_ms() - t0) >= timeout_ms) {
            return 0;
        }
        delay_ms(5);
    }
}

static int8_t esp_cmd(const char *cmd, const char *ok1, const char *ok2,
                      const char *fail, uint32_t timeout_ms)
{
    esp_rx_clear();
    esp_send_str(cmd);
    return esp_wait(ok1, ok2, fail, timeout_ms);
}

uint8_t esp8266_wifi_join(void)
{
    char cmd[128];
    int8_t r;
    uint8_t i;

    /* leave transparent mode (needs >1 s guard around +++), then plain AT */
    esp_rx_clear();
    esp_send_str("+++");
    delay_ms(1100);
    (void)esp_cmd("AT+CIPMODE=0\r\n", "OK", NULL, NULL, 1500);

    r = 0;
    for(i = 0u; i < 3u; i++) {
        r = esp_cmd("AT\r\n", "OK", NULL, NULL, 1000);
        if(r == 1) {
            break;
        }
        delay_ms(200);
    }
    if(r != 1) {
        return 0u;
    }
    if(esp_cmd("ATE0\r\n", "OK", NULL, NULL, 1500) != 1) {
        return 0u;
    }
    if(esp_cmd("AT+CWMODE=1\r\n", "OK", "no change", NULL, 1500) != 1) {
        return 0u;
    }

    (void)snprintf(cmd, sizeof(cmd), "AT+CWJAP=\"%s\",\"%s\"\r\n",
                   CLOUD_WIFI_SSID, CLOUD_WIFI_PASS);
    r = esp_cmd(cmd, "OK", "WIFI GOT IP", "FAIL", 12000);
    if(r != 1) {
        return 0u;
    }
    return 1u;
}

uint8_t esp8266_tcp_connect(void)
{
    char cmd[128];

    (void)esp_cmd("AT+CIPCLOSE\r\n", "OK", NULL, NULL, 800);
    (void)snprintf(cmd, sizeof(cmd), "AT+CIPSTART=\"TCP\",\"%s\",%u\r\n",
                   BEMFA_HOST, (unsigned)BEMFA_PORT);
    if(esp_cmd(cmd, "OK", "ALREADY CONNECTED", NULL, 6000) != 1) {
        return 0u;
    }
    return 1u;
}

static uint16_t mqtt_put_len(uint8_t *p, uint16_t len)
{
    uint16_t i = 0u;

    do {
        uint8_t d = (uint8_t)(len & 0x7Fu);
        len >>= 7;
        if(len != 0u) {
            d |= 0x80u;
        }
        p[i++] = d;
    } while(len != 0u);
    return i;
}

static uint8_t esp_cipsend_begin(uint16_t len)
{
    char cmd[32];

    (void)snprintf(cmd, sizeof(cmd), "AT+CIPSEND=%u\r\n", (unsigned)len);
    if(esp_cmd(cmd, ">", NULL, NULL, 2000) != 1) {
        return 0u;
    }
    return 1u;
}

/* Scan +IPD,<len>:<data> for an MQTT CONNACK (20 02 xx yy).
 * Returns 1 = accepted, -1 = refused, 0 = not seen yet. */
static int8_t esp_connack_scan(void)
{
    uint16_t n = s_rx_len;
    uint16_t i, j;
    static const char tok[] = "+IPD,";

    for(i = 0u; i + 5u <= n; i++) {
        for(j = 0u; j < 5u; j++) {
            if(s_rx_buf[i + j] != (uint8_t)tok[j]) {
                break;
            }
        }
        if(j == 5u) {
            uint16_t p = (uint16_t)(i + 5u);
            uint8_t digits = 0u;
            while(p < n && s_rx_buf[p] >= '0' && s_rx_buf[p] <= '9' && digits < 5u) {
                p++;
                digits++;
            }
            if(p < n && s_rx_buf[p] == ':') {
                p++;
                if((uint16_t)(p + 4u) <= n) {
                    if(s_rx_buf[p] == 0x20u && s_rx_buf[p + 1u] == 0x02u) {
                        return (s_rx_buf[p + 3u] == 0x00u) ? 1 : -1;
                    }
                }
            }
        }
    }
    return 0;
}

uint8_t esp8266_mqtt_connect(void)
{
    uint16_t idx = 0u;
    uint16_t tl = (uint16_t)strlen(BEMFA_UID);
    uint16_t rem;
    uint32_t t0;
    int8_t cr;

    if((uint16_t)(12u + tl) > ESP_PKT_MAX) {
        return 0u;
    }
    s_pkt[idx++] = 0x10u;                       /* CONNECT */
    rem = (uint16_t)(10u + 2u + tl);
    idx = (uint16_t)(idx + mqtt_put_len(&s_pkt[idx], rem));
    s_pkt[idx++] = 0x00u; s_pkt[idx++] = 0x04u; /* protocol name length */
    s_pkt[idx++] = 'M'; s_pkt[idx++] = 'Q'; s_pkt[idx++] = 'T'; s_pkt[idx++] = 'T';
    s_pkt[idx++] = 0x04u;                       /* MQTT 3.1.1 */
    s_pkt[idx++] = 0x02u;                       /* clean session */
    s_pkt[idx++] = 0x00u; s_pkt[idx++] = 0x3Cu; /* keepalive 60 s */
    s_pkt[idx++] = 0x00u; s_pkt[idx++] = (uint8_t)tl;
    memcpy(&s_pkt[idx], BEMFA_UID, tl);
    idx = (uint16_t)(idx + tl);

    if(esp_cipsend_begin(idx) == 0u) {
        return 0u;
    }
    esp_rx_clear();
    esp_send_bytes(s_pkt, idx);

    t0 = bsp_tick_ms();
    for(;;) {
        cr = esp_connack_scan();
        if(cr != 0) {
            return (cr > 0) ? 1u : 0u;
        }
        if((uint32_t)(bsp_tick_ms() - t0) >= 5000u) {
            return 0u;
        }
        delay_ms(5);
    }
}

uint8_t esp8266_mqtt_publish(const char *topic, const uint8_t *payload, uint16_t len)
{
    uint16_t idx = 0u;
    uint16_t tl = (uint16_t)strlen(topic);
    uint16_t rem;
    int8_t r;

    if((uint32_t)4u + tl + len > ESP_PKT_MAX) {
        return 0u;
    }
    s_pkt[idx++] = 0x30u;                       /* PUBLISH, QoS 0 */
    rem = (uint16_t)(2u + tl + len);
    idx = (uint16_t)(idx + mqtt_put_len(&s_pkt[idx], rem));
    s_pkt[idx++] = 0x00u;
    s_pkt[idx++] = (uint8_t)tl;
    memcpy(&s_pkt[idx], topic, tl);
    idx = (uint16_t)(idx + tl);
    if(len > 0u) {
        memcpy(&s_pkt[idx], payload, len);
        idx = (uint16_t)(idx + len);
    }

    if(esp_cipsend_begin(idx) == 0u) {
        return 0u;
    }
    esp_rx_clear();
    esp_send_bytes(s_pkt, idx);
    r = esp_wait("SEND OK", NULL, "SEND FAIL", 3000);
    return (r == 1) ? 1u : 0u;
}

uint8_t esp8266_link_alive(void)
{
    if(rx_contains("CLOSED") || rx_contains("WIFI DISCONNECT")) {
        return 0u;
    }
    return 1u;
}

void esp8266_link_reset(void)
{
    esp_rx_clear();
}

uint8_t esp8266_rx_overflowed(void)
{
    return s_rx_ovf;
}
