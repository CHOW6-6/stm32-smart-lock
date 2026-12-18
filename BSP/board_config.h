#ifndef __BOARD_CONFIG_H
#define __BOARD_CONFIG_H

#include "stm32f4xx.h"

/* ============================================================================
 * Smart Lock / Home Terminal - central board configuration
 * Every pin / parameter below is taken from the verified reference projects in
 * D:\stm32_code (see README.md "pin map"). Do not guess pins here.
 * ========================================================================== */

#define FW_VERSION_STR          "1.1.0"

/* ---------------- SG90 lock servo  (ref: 1216-SG90-PWM) --------------------
 * PA6 -> TIM3_CH1, 50 Hz (20 ms period). PWM2 + low polarity:
 *   CCR 5  -> 0.5 ms ->   0 deg  (locked)
 *   CCR 20 -> 2.0 ms -> 135 deg  (unlocked)
 * -------------------------------------------------------------------------- */
#define SERVO_GPIO_PORT         GPIOA
#define SERVO_GPIO_PIN          GPIO_Pin_6
#define SERVO_GPIO_PIN_SRC      GPIO_PinSource6
#define SERVO_GPIO_AF           GPIO_AF_TIM3
#define SERVO_TIM               TIM3
#define SERVO_PWM_CCR_MIN       5u
#define SERVO_PWM_CCR_MAX       25u
#define SERVO_PWM_CCR_CLOSE     5u
#define SERVO_PWM_CCR_OPEN      20u
#define SERVO_CCR_FOR_DEG(d)    ((uint16_t)((d) / 9u + 5u))  /* 0..180 deg -> 5..25 */

/* ---------------- door behaviour ------------------------------------------ */
#define DOOR_OPEN_HOLD_MS       5000u

/* ---------------- 4x4 membrane keypad (ref: 1216-GPIO-keyboard) ------------ */
#define KEYPAD_SCAN_PERIOD_MS   5u

/* ---------------- buzzer, PF8 active high (ref: 1204-oled_RFID/beep.c) ----- */
#define BEEP_GPIO_PORT          GPIOF
#define BEEP_GPIO_PIN           GPIO_Pin_8
#define BEEP_ON_LEVEL           1u      /* high level drives the active buzzer */
#define BEEP_SWIPE_MS           60u     /* one short beep on a valid card read  */
#define BEEP_ERR_ON_MS          50u     /* unrecognised card: fast triple beep  */
#define BEEP_ERR_OFF_MS         50u     /*   on 50 ms / off 50 ms, repeated x3  */

/* ---------------- OLED alert (big 24 px text area) ------------------------ */
#define OLED_ALERT_MS           2000u   /* "识别错误" shown for 2 s, then door state returns */


/* ---------------- ZW101 fingerprint, USART2 PA2/PA3 (ref: 1216-ZWT11) ------ */
#define ZW101_USART_BAUD        57600u

/* ---------------- DHT11, PG9 single wire (ref: 1124-DHT11) ----------------- */
#define APP_ENV_PERIOD_MS       3000u
#define APP_ENV_RETRY_MS        1000u

/* ---------------- password / card whitelist / names ----------------------- */
#define APP_PWD_LEN             6
#define APP_PWD_DEFAULT         "123456"
#define APP_PWD_MAX_FAIL        3
#define APP_PWD_LOCKOUT_MS      30000u
#define APP_CARD_MAX            8
#define APP_NAME_LEN            8u    /* GBK bytes: 4 Chinese chars or 8 ASCII */
#define APP_FP_NAME_MAX         8u    /* named fingerprint templates */
/* AT24C02 map: 40..53 touch calib (untouched), 64..244 config v2 (181 B),
 * 255 24cxx test byte.  v1 config lived at 96 and is migrated on first boot. */
#define APP_STORE_BASE_ADDR     64u

/* ---------------- ESP8266 WiFi + Bemfa cloud, USART3 PB10/PB11 ------------
 * Ported from D://stm32_code//1217-IOT (HARDWARE/ESP8266): PB10 = TX, PB11 = RX,
 * 115200 8N1.  The module joins the AP below and opens a raw MQTT session to
 * bemfa.com:9501 (client id = BEMFA_UID, no user/password).  Topics must
 * exist in the Bemfa MQTT console: DOOR004 (door events) and TEMP004 (env).
 * Payloads are converted from GBK to UTF-8 before publishing. */
#define ESP8266_USART_BAUD      115200u
#define CLOUD_WIFI_SSID         "111"
#define CLOUD_WIFI_PASS         "12345678"
#define BEMFA_HOST              "bemfa.com"
#define BEMFA_PORT              9501u
#define BEMFA_UID               "397cfad033a74b17ab01d19414de4fe8"
#define BEMFA_TOPIC_DOOR        "DOOR004"
#define BEMFA_TOPIC_ENV         "TEMP004"
#define CLOUD_ENV_PERIOD_MS     10000u   /* publish temp/hum every 10 s */
#define CLOUD_RETRY_MS          5000u    /* reconnect back-off */

#endif
