#include "servo.h"
#include "board_config.h"

/* ---------------------------------------------------------------------------
 * SG90 servo PWM for the smart-lock terminal.
 * Reference: D:\stm32_code\1216-SG90-PWM\HARDWARE\PWM\pwm.c (TIM3_PWM_Init)
 *   PA6 -> TIM3_CH1 (GPIO_AF_TIM3), GPIO push-pull, no pull, 100 MHz.
 *   TIM3 sits on APB1: 84 MHz timer clock / 8400 = 10 kHz counter,
 *   period 200 -> 20 ms (50 Hz).
 *   OC1 in PWM mode 2 with active-low polarity:
 *     CCR 5  -> 0.5 ms ->   0 deg (locked)
 *     CCR 10 -> 1.0 ms ->  45 deg
 *     CCR 15 -> 1.5 ms ->  90 deg
 *     CCR 20 -> 2.0 ms -> 135 deg (unlocked)
 *     CCR 25 -> 2.5 ms -> 180 deg
 * TIM3 interrupt is never enabled; the timer only generates PWM.
 * ------------------------------------------------------------------------- */

/* Time base: 84 MHz / 8400 = 10 kHz, 200 counts = 20 ms (50 Hz). */
#define SERVO_TIM_PRESCALER     (8400u - 1u)
#define SERVO_TIM_PERIOD        (200u - 1u)

/**
  * @brief  Configure PA6 as TIM3_CH1 PWM for the SG90 servo.
  * @note   Starts in the closed position (SERVO_PWM_CCR_CLOSE) so the lock
  *         powers up locked.
  */
void servo_init(void)
{
    GPIO_InitTypeDef gpio_init;
    TIM_TimeBaseInitTypeDef time_base_init;
    TIM_OCInitTypeDef oc_init;

    /* Clocks: GPIOA on AHB1, TIM3 on APB1 (84 MHz on the timer bus). */
    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOA, ENABLE);
    RCC_APB1PeriphClockCmd(RCC_APB1Periph_TIM3, ENABLE);

    /* PA6 alternate function TIM3_CH1. */
    gpio_init.GPIO_Pin   = SERVO_GPIO_PIN;
    gpio_init.GPIO_Mode  = GPIO_Mode_AF;
    gpio_init.GPIO_OType = GPIO_OType_PP;
    gpio_init.GPIO_Speed = GPIO_Speed_100MHz;
    gpio_init.GPIO_PuPd  = GPIO_PuPd_NOPULL;
    GPIO_Init(SERVO_GPIO_PORT, &gpio_init);
    GPIO_PinAFConfig(SERVO_GPIO_PORT, SERVO_GPIO_PIN_SRC, SERVO_GPIO_AF);

    /* Time base: 10 kHz counter, 20 ms PWM period (50 Hz). */
    time_base_init.TIM_Prescaler         = SERVO_TIM_PRESCALER;
    time_base_init.TIM_CounterMode       = TIM_CounterMode_Up;
    time_base_init.TIM_Period            = SERVO_TIM_PERIOD;
    time_base_init.TIM_ClockDivision     = TIM_CKD_DIV1;
    time_base_init.TIM_RepetitionCounter = 0;
    TIM_TimeBaseInit(SERVO_TIM, &time_base_init);

    /* Channel 1: PWM mode 2 + active-low polarity, same as the reference.
       Preload the closed compare value before the output is enabled. */
    oc_init.TIM_OCMode       = TIM_OCMode_PWM2;
    oc_init.TIM_OutputState  = TIM_OutputState_Enable;
    oc_init.TIM_OutputNState = TIM_OutputNState_Disable;
    oc_init.TIM_Pulse        = SERVO_PWM_CCR_CLOSE;
    oc_init.TIM_OCPolarity   = TIM_OCPolarity_Low;
    oc_init.TIM_OCNPolarity  = TIM_OCNPolarity_High;
    oc_init.TIM_OCIdleState  = TIM_OCIdleState_Reset;
    oc_init.TIM_OCNIdleState = TIM_OCNIdleState_Reset;
    TIM_OC1Init(SERVO_TIM, &oc_init);

    /* Preload enable and start the timer. */
    TIM_OC1PreloadConfig(SERVO_TIM, TIM_OCPreload_Enable);
    TIM_ARRPreloadConfig(SERVO_TIM, ENABLE);
    TIM_Cmd(SERVO_TIM, ENABLE);

    /* Right after the timer runs, force the closed compare value so the
       lock is guaranteed to power up locked. */
    TIM_SetCompare1(SERVO_TIM, SERVO_PWM_CCR_CLOSE);
}

/**
  * @brief  Set the raw capture/compare value of TIM3 channel 1.
  * @param  ccr  Requested CCR1 value; clamped to the SG90 safe range.
  */
void servo_set_ccr(uint16_t ccr)
{
    if (ccr < SERVO_PWM_CCR_MIN)
    {
        ccr = (uint16_t)SERVO_PWM_CCR_MIN;
    }
    if (ccr > SERVO_PWM_CCR_MAX)
    {
        ccr = (uint16_t)SERVO_PWM_CCR_MAX;
    }
    TIM_SetCompare1(SERVO_TIM, ccr);
}

/**
  * @brief  Move the servo to an angle.
  * @param  deg  Angle in degrees, 0..180; values above 180 are clamped.
  */
void servo_set_angle(uint8_t deg)
{
    if (deg > 180u)
    {
        deg = 180u;
    }
    servo_set_ccr(SERVO_CCR_FOR_DEG(deg));
}

/**
  * @brief  Unlock: move to SERVO_PWM_CCR_OPEN (CCR 20, 135 deg).
  */
void servo_open(void)
{
    servo_set_ccr((uint16_t)SERVO_PWM_CCR_OPEN);
}

/**
  * @brief  Lock: move to SERVO_PWM_CCR_CLOSE (CCR 5, 0 deg).
  */
void servo_close(void)
{
    servo_set_ccr((uint16_t)SERVO_PWM_CCR_CLOSE);
}
