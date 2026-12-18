/**
  ******************************************************************************
  * @file    main.c
  * @brief   Smart Lock / Home Terminal on STM32F407 (Keil MDK, LVGL 8.3.11,
  *          FreeRTOS V11.3.1 preemptive scheduler, 1 ms tick)
  *
  *  Unlock channels (all post one EVT_UNLOCK_REQ into door_fsm):
  *    - 4x4 membrane keypad password (default 123456, 6 digits, '*' clear, '#' ok)
  *    - S50 card on MFRC522 (UID whitelist in AT24C02, enroll via terminal)
  *    - ZW101 fingerprint 1:N match (enroll via terminal)
  *    - LVGL touch button "open" on the 320x240 TTL-LCD
  *  Feedback:
  *    - 0.96" OLED always shows door state + ASCII hint
  *    - TTL-LCD runs scheme C (home-hub split layout): door state, DHT11
  *      temperature/humidity, LSI RTC clock, last unlock source, open button
  *    - USART1 115200 interactive terminal (Chinese multi-level menu)
 *    - ESP8266 WiFi + Bemfa cloud (USART3 PB10/PB11): door-open events and
 *      temperature/humidity are published by the CLOUD task
  *
  *  FreeRTOS task layout (preemptive, 1 ms tick, priorities 0..6):
  *    name   prio  stack(words)  period  owned resources / job
  *    ui      5    1024          10 ms  LVGL (lv_timer_handler), touch input,
  *                                      scheme C widgets via ui_lvgl_task()
  *    auth    4     512           5 ms  keypad, MFRC522 RFID, ZW101 fingerprint
  *                                      state machine, buzzer
  *    term    3     512          10 ms  USART1 command line (may block up to
  *                                      ~1.3 s inside fp count/delete helpers)
  *    oled    2     384          20 ms  SSD1306 OLED panel (software SPI)
  *    env     6     384          20 ms  DHT11 on PG9 (bit-banged, highest
  *                                      priority so the read is not preempted)
  *    cloud   2     640          20 ms  ESP8266 WiFi + Bemfa MQTT (AT + raw
 *                                      MQTT, may block seconds while joining
 *                                      WiFi -> excluded from the 2 s heartbeat)
 *    ctrl    1     384          10 ms  door FSM, event drain into door_fsm,
  *                                      LED0 lock indicator, LED1 heartbeat,
  *                                      IWDG health monitor and feed
  *    Only task_ui touches LVGL; the other tasks publish state through the
  *    door FSM, RTC and DHT11 caches that ui_lvgl_task() samples.
  *
  *  Watchdog: the IWDG (LSI/64, reload 2000, ~4 s) is started right before
  *  the scheduler and is fed only by task_ctrl, and only while all five
  *  worker tasks (ui, auth, term, oled, env) have advanced their heartbeat
  *  within the last 2.0 s. A hung task stops the feed and the IWDG resets
  *  the MCU; if task_ctrl itself hangs nobody feeds it either.
  *
  *  Pin map (all taken from the verified reference projects):
  *    SG90   -> PA6 / TIM3_CH1          (1216-SG90-PWM)
  *    ZW101  -> USART2 PA2/PA3 57600    (1216-ZWT11)
  *    RFID   -> SPI3 PB3/4/5, PG7/8     (1204-oled_RFID; PB14 high releases W25Q128)
  *    OLED   -> PC11/PC8/PC6/PD7/PD6    (1204-oled_RFID)
  *    Keypad -> rows PC9/PB6/PE6/PA8, cols PC7/PG15/PA4/PB7 (1216-GPIO-keyboard)
  *    DHT11  -> PG9 single wire         (1124-DHT11)
 *    ESP8266-> USART3 PB10/PB11 115200 (1217-IOT; Bemfa MQTT)
  *    LCD/touch, AT24C02, USART1 as in the original total-stm32 project.
  ******************************************************************************
  */
#include "sys.h"
#include "delay.h"
#include "usart.h"
#include "led.h"
#include "lcd.h"
#include "key.h"
#include "touch.h"

#include "board_config.h"
#include "bsp_tick.h"
#include "bsp_wdg.h"
#include "bsp_rtc.h"
#include "servo.h"
#include "keypad.h"
#include "mfrc522.h"
#include "oled.h"
#include "dht11.h"
#include "beep.h"
#include "zw101.h"
#include "esp8266.h"
#include "app_events.h"
#include "app_store.h"
#include "door_fsm.h"
#include "app_auth.h"
#include "app_oled.h"
#include "app_env.h"
#include "app_cloud.h"
#include "app_terminal.h"
#include "app_strings_gbk.h"
#include "ui_lvgl.h"

#include "lvgl.h"
#include "lv_port_disp.h"
#include "lv_port_tick.h"
#include "lv_port_indev.h"
#include <stdio.h>

#include "FreeRTOS.h"
#include "task.h"
#include "app_log.h"

/* ---- task configuration --------------------------------------------------- */
/* Priorities must stay below configMAX_PRIORITIES (7). env is the highest
 * because the DHT11 single-wire read is bit-banged and must not be preempted
 * by the other application tasks. */
#define TASK_PRIO_UI            5u
#define TASK_PRIO_AUTH          4u
#define TASK_PRIO_TERM          3u
#define TASK_PRIO_OLED          2u
#define TASK_PRIO_CLOUD         2u
#define TASK_PRIO_ENV           6u
#define TASK_PRIO_CTRL          1u

/* Stack sizes in words (4 bytes each, allocated from the FreeRTOS heap). */
#define TASK_STACK_UI           1024u
#define TASK_STACK_AUTH         512u
#define TASK_STACK_TERM         512u
#define TASK_STACK_OLED         384u
#define TASK_STACK_ENV          384u
#define TASK_STACK_CTRL         384u
#define TASK_STACK_CLOUD        640u

/* Loop periods in milliseconds (the tasks yield with vTaskDelay). */
#define TASK_PERIOD_UI_MS       10u
#define TASK_PERIOD_AUTH_MS     5u
#define TASK_PERIOD_TERM_MS     10u
#define TASK_PERIOD_OLED_MS     20u
#define TASK_PERIOD_ENV_MS      20u
#define TASK_PERIOD_CTRL_MS     10u
#define TASK_PERIOD_CLOUD_MS    20u

/* ---- watchdog health monitor ---------------------------------------------- */
#define WDG_HB_TASKS            5u      /* ui, auth, term, oled, env (cloud excluded: WiFi join can block) */
#define WDG_HB_TIMEOUT_MS       2000u   /* max silence of a worker task */

/* ---- worker heartbeats (bumped once per loop, sampled by task_ctrl) ------- */
static volatile uint16_t hb_ui;
static volatile uint16_t hb_auth;
static volatile uint16_t hb_term;
static volatile uint16_t hb_oled;
static volatile uint16_t hb_env;

/* ---- task entry points ---------------------------------------------------- */
static void task_ui(void *arg);
static void task_auth(void *arg);
static void task_term(void *arg);
static void task_oled(void *arg);
static void task_env(void *arg);
static void task_ctrl(void *arg);
static void task_cloud(void *arg);

static void wdg_health_check(uint32_t now_ms);
static void task_create_failed(const char *name);

int main(void)
{
    u8 rfid_ver;
    zw_result_t fp_hs;

    app_log_init();             /* must be first: routes printf through the logger */

    /* FreeRTOS on Cortex-M4 needs all 4 NVIC priority bits as preempt priority */
    NVIC_PriorityGroupConfig(NVIC_PriorityGroup_4);

    usart1_init(115200);        /* debug terminal + printf, PA9/PA10 */
    printf("\r\n========================================\r\n");
    printf(TXT_BOOT_TITLE "\r\n", FW_VERSION_STR);

    bsp_tick_init();            /* TIM7 1 ms tick (TIM6 stays LVGL tick) */
    bsp_wdg_init();             /* ~4 s IWDG started early: a hang during boot
                                 * resets the MCU instead of a silent black screen;
                                 * delay_ms() feeds it until the scheduler runs,
                                 * then task_ctrl owns the feed */

    LED_Init();                 /* PF9 = lock indicator, PF10 = heartbeat */
    beep_init();                /* PF8 active buzzer, idle low */
    LCD_Init();                 /* FSMC TTL-LCD */
    KEY_Init();                 /* onboard keys (unused, keeps board state tidy) */
    TP_Init();                  /* touch panel */

    /* keep the proven LVGL logical geometry of the original port */
    LCD_Display_Dir(0);
    LCD_Scan_Dir(U2D_R2L);
    lcddev.width  = 320;
    lcddev.height = 240;

    lv_init();
    lv_port_disp_init();
    lv_port_tick_init();
    lv_port_indev_init();
    printf(TXT_BOOT_LVGL "\r\n");

    bsp_rtc_init();             /* LSI RTC, starts 00:00:00 after cold boot */
    app_store_init();           /* AT24C02: password + card whitelist */
    if(app_store_is_present()) {
        printf(TXT_BOOT_EE_OK "\r\n", (unsigned)app_store_card_count());
    } else {
        printf(TXT_BOOT_EE_BAD "\r\n", (unsigned)app_store_card_count());
    }

    app_event_init();
    door_init();                /* SG90 on PA6/TIM3_CH1 -> closed position */

    keypad_init();

    rfid_ver = MFRC522_Init();
    if(rfid_ver == 0x91u || rfid_ver == 0x92u) {
        printf(TXT_BOOT_RFID_OK "\r\n", (unsigned)rfid_ver);
    } else {
        printf(TXT_BOOT_RFID_BAD "\r\n", (unsigned)rfid_ver);
    }


    app_env_init();             /* DHT11 sampling, polled from task_env */

    zw101_init(ZW101_USART_BAUD);
    fp_hs = zw101_handshake();
    if(fp_hs == ZW_OK) {
        printf(TXT_BOOT_FP_OK "\r\n");
    } else {
        printf(TXT_BOOT_FP_BAD "\r\n");
    }

    app_auth_init();
    app_auth_set_fp_ready((fp_hs == ZW_OK) ? 1u : 0u);

    app_oled_init();
    printf(TXT_BOOT_OLED "\r\n");

    ui_lvgl_init();
    printf(TXT_BOOT_UI "\r\n");

    esp8266_init();             /* USART3 PB10/PB11 115200, RX interrupt */
    app_cloud_init();           /* Bemfa reporter state; connects in task_cloud */
    printf(TXT_BOOT_CLOUD "\r\n");

    terminal_init();

    /* Create the application tasks. If one cannot be created the heap is
     * exhausted: report it on USART1 and stop here (the running IWDG will
     * reset the MCU after ~4 s instead of hanging silently). */
    if(xTaskCreate(task_ui, "ui", TASK_STACK_UI, NULL, TASK_PRIO_UI, NULL) != pdPASS) {
        task_create_failed("ui");
    }
    if(xTaskCreate(task_auth, "auth", TASK_STACK_AUTH, NULL, TASK_PRIO_AUTH, NULL) != pdPASS) {
        task_create_failed("auth");
    }
    if(xTaskCreate(task_term, "term", TASK_STACK_TERM, NULL, TASK_PRIO_TERM, NULL) != pdPASS) {
        task_create_failed("term");
    }
    if(xTaskCreate(task_oled, "oled", TASK_STACK_OLED, NULL, TASK_PRIO_OLED, NULL) != pdPASS) {
        task_create_failed("oled");
    }
    if(xTaskCreate(task_env, "env", TASK_STACK_ENV, NULL, TASK_PRIO_ENV, NULL) != pdPASS) {
        task_create_failed("env");
    }
    if(xTaskCreate(task_ctrl, "ctrl", TASK_STACK_CTRL, NULL, TASK_PRIO_CTRL, NULL) != pdPASS) {
        task_create_failed("ctrl");
    }
    if(xTaskCreate(task_cloud, "cloud", TASK_STACK_CLOUD, NULL, TASK_PRIO_CLOUD, NULL) != pdPASS) {
        task_create_failed("cloud");
    }

    vTaskStartScheduler();      /* does not return while the system is healthy */

    /* Only reached if the heap could not hold the idle task. */
    printf("[BOOT] scheduler start failed (heap exhausted)\r\n");
    for(;;) {
    }
}

/* Report a failed xTaskCreate() and stop; the IWDG resets the board. */
static void task_create_failed(const char *name)
{
    printf("[BOOT] task create failed: %s\r\n", name);
    for(;;) {
    }
}

/* ---- task_ui: owns LVGL and the touch panel -------------------------------
 * No other task may call any LVGL function. lv_timer_handler() also reads the
 * touch panel and feeds the LVGL input device. */
static void task_ui(void *arg)
{
    (void)arg;
    for(;;) {
        uint32_t now = bsp_tick_ms();

        (void)lv_timer_handler();   /* LVGL rendering + touch input */
        ui_lvgl_task(now);          /* scheme C widgets, change-driven */
        hb_ui++;
        vTaskDelay(pdMS_TO_TICKS(TASK_PERIOD_UI_MS));
    }
}

/* ---- task_auth: keypad, RFID, fingerprint state machine, buzzer ----------- */
static void task_auth(void *arg)
{
    (void)arg;
    for(;;) {
        uint32_t now = bsp_tick_ms();

        app_auth_task(now);         /* keypad, RFID, fingerprint, beep */
        hb_auth++;
        vTaskDelay(pdMS_TO_TICKS(TASK_PERIOD_AUTH_MS));
    }
}

/* ---- task_term: USART1 command line ---------------------------------------
 * May block up to ~1.3 s inside the fingerprint count/delete helpers; the
 * 2.0 s watchdog window in wdg_health_check() covers that. */
static void task_term(void *arg)
{
    (void)arg;
    for(;;) {
        uint32_t now = bsp_tick_ms();

        terminal_task(now);         /* USART1 command line */
        hb_term++;
        vTaskDelay(pdMS_TO_TICKS(TASK_PERIOD_TERM_MS));
    }
}

/* ---- task_oled: SSD1306 door-state panel (software SPI) ------------------- */
static void task_oled(void *arg)
{
    (void)arg;
    for(;;) {
        uint32_t now = bsp_tick_ms();

        app_oled_task(now);         /* door state + hint, change-driven */
        hb_oled++;
        vTaskDelay(pdMS_TO_TICKS(TASK_PERIOD_OLED_MS));
    }
}

/* ---- task_env: DHT11 sampling every 3 s (inside app_env_task) -------------
 * The 18 ms DHT11 start pulse yields through delay_ms() -> vTaskDelay(), so
 * the bit-bang itself only keeps the CPU for microseconds at a time. */
static void task_env(void *arg)
{
    (void)arg;
    for(;;) {
        uint32_t now = bsp_tick_ms();

        app_env_task(now);          /* DHT11 every 3 s */
        hb_env++;
        vTaskDelay(pdMS_TO_TICKS(TASK_PERIOD_ENV_MS));
    }
}

/* ---- task_cloud: ESP8266 WiFi + Bemfa cloud reporter ----------------------
 * AT commands and MQTT publishes block only this task (delay_ms yields via
 * vTaskDelay inside the driver waits).  It is intentionally NOT part of the
 * watchdog heartbeat set: joining a WiFi AP can legitimately take up to
 * ~12 s while the rest of the system must keep running. */
static void task_cloud(void *arg)
{
    (void)arg;
    for(;;) {
        app_cloud_task(bsp_tick_ms());
        vTaskDelay(pdMS_TO_TICKS(TASK_PERIOD_CLOUD_MS));
    }
}

/* ---- task_ctrl: door FSM, event drain, LEDs, watchdog health monitor ------ */
static void task_ctrl(void *arg)
{
    static uint8_t  last_door_ui = 0xFF;
    static uint32_t last_led = 0;

    (void)arg;
    for(;;) {
        uint32_t now = bsp_tick_ms();
        app_evt_t evt;

        door_task(now);             /* auto relock after 5 s */
        while(app_event_get(&evt)) {
            door_handle_event(&evt);
        }

        /* lock LED follows the door state */
        if((uint8_t)door_get_state() != last_door_ui) {
            last_door_ui = (uint8_t)door_get_state();
            if(last_door_ui == DOOR_OPEN) {
                LED0 = 0;
            } else {
                LED0 = 1;
            }
        }

        if(bsp_tick_elapsed(&last_led, 500u)) {
            LED1 = !LED1;           /* heartbeat */
        }

        wdg_health_check(now);      /* feed IWDG only when all tasks are alive */
        vTaskDelay(pdMS_TO_TICKS(TASK_PERIOD_CTRL_MS));
    }
}

/* ---- watchdog health monitor ----------------------------------------------
 * Every worker task bumps its own heartbeat counter once per loop iteration.
 * task_ctrl samples the five counters every 10 ms; a task counts as alive
 * while its counter has changed within the last WDG_HB_TIMEOUT_MS (2.0 s).
 * The IWDG (~4 s) is only fed when all five workers are alive, so a hung
 * task stops the feed and the MCU resets. The 2.0 s window tolerates the
 * terminal task blocking up to ~1.3 s inside the fingerprint helpers while
 * still catching a hung task before the IWDG expires (worst-case ~2.7 s at fast LSI). task_ctrl is
 * implicitly alive because it performs the check. */
static void wdg_health_check(uint32_t now_ms)
{
    static uint16_t seen[WDG_HB_TASKS];
    static uint32_t changed_at[WDG_HB_TASKS];
    static uint8_t  primed = 0;
    uint16_t hb_now[WDG_HB_TASKS];
    uint8_t  i;
    uint8_t  all_fresh = 1;

    hb_now[0] = hb_ui;
    hb_now[1] = hb_auth;
    hb_now[2] = hb_term;
    hb_now[3] = hb_oled;
    hb_now[4] = hb_env;

    if(!primed) {
        /* first call: take the current counters as the baseline */
        for(i = 0; i < WDG_HB_TASKS; i++) {
            seen[i] = hb_now[i];
            changed_at[i] = now_ms;
        }
        primed = 1;
    }

    for(i = 0; i < WDG_HB_TASKS; i++) {
        if(hb_now[i] != seen[i]) {
            seen[i] = hb_now[i];
            changed_at[i] = now_ms;
        }
        if((uint32_t)(now_ms - changed_at[i]) >= WDG_HB_TIMEOUT_MS) {
            all_fresh = 0;
        }
    }

    if(all_fresh) {
        bsp_wdg_feed();
    }
}

/* ---- FreeRTOS hooks ------------------------------------------------------- */

/* Stack overflow (configCHECK_FOR_STACK_OVERFLOW == 2): stop with interrupts
 * disabled; pcTaskName is visible in the debugger. No printf here because
 * the logger itself may be the victim. */
void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)
{
    (void)xTask;
    (void)pcTaskName;
    taskDISABLE_INTERRUPTS();
    for(;;) {
    }
}

/* pvPortMalloc failed (configUSE_MALLOC_FAILED_HOOK == 1): heap exhausted. */
void vApplicationMallocFailedHook(void)
{
    taskDISABLE_INTERRUPTS();
    for(;;) {
    }
}
