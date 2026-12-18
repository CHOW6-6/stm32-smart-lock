#include "beep.h"
#include "board_config.h"
#include "sys.h"
#include "delay.h"

/* Buzzer on PF8, active high. Configured as push-pull output, idle low. */
void beep_init(void)
{
    GPIO_InitTypeDef gpio;

    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOF, ENABLE);

    gpio.GPIO_Pin   = BEEP_GPIO_PIN;
    gpio.GPIO_Mode  = GPIO_Mode_OUT;
    gpio.GPIO_OType = GPIO_OType_PP;
    gpio.GPIO_Speed = GPIO_Speed_2MHz;
    gpio.GPIO_PuPd  = GPIO_PuPd_NOPULL;
    GPIO_Init(BEEP_GPIO_PORT, &gpio);

    beep_off();
}

void beep_on(void)
{
    if(BEEP_ON_LEVEL != 0u) {
        GPIO_SetBits(BEEP_GPIO_PORT, BEEP_GPIO_PIN);
    } else {
        GPIO_ResetBits(BEEP_GPIO_PORT, BEEP_GPIO_PIN);
    }
}

void beep_off(void)
{
    if(BEEP_ON_LEVEL != 0u) {
        GPIO_ResetBits(BEEP_GPIO_PORT, BEEP_GPIO_PIN);
    } else {
        GPIO_SetBits(BEEP_GPIO_PORT, BEEP_GPIO_PIN);
    }
}

/* One beep of "ms" milliseconds (blocking, same behaviour as the reference
 * beep_once(); 60 ms is short enough not to disturb the LVGL main loop). */
void beep_once(uint16_t ms)
{
    beep_on();
    delay_ms(ms);
    beep_off();
}

/* Three quick beeps for an unrecognised card: on_ms high, off_ms low,
 * repeated three times (e.g. 50/50 -> 250 ms total). Blocking like
 * beep_once(); only called on the error path of a card swipe. */
void beep_triple(uint16_t on_ms, uint16_t off_ms)
{
    uint8_t i;

    for(i = 0; i < 3u; i++) {
        beep_on();
        delay_ms(on_ms);
        beep_off();
        if(i < 2u) {
            delay_ms(off_ms);
        }
    }
}
