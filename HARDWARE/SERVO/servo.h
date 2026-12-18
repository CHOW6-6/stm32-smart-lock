#ifndef __SERVO_H
#define __SERVO_H

#include "stm32f4xx.h"

/* SG90 door-lock servo: PA6 -> TIM3_CH1, 50 Hz PWM (20 ms period).
 * Pin, timer and CCR limits are defined in board_config.h:
 *   CCR 5  -> 0.5 ms ->   0 deg (locked)
 *   CCR 20 -> 2.0 ms -> 135 deg (unlocked)
 *   CCR 25 -> 2.5 ms -> 180 deg */

void servo_init(void);              /* PA6 AF + TIM3 CH1 PWM, powers up closed */
void servo_set_ccr(uint16_t ccr);   /* clamp to SERVO_PWM_CCR_MIN..MAX, then set CCR1 */
void servo_set_angle(uint8_t deg);  /* 0..180 deg (deg > 180 clamped to 180) */
void servo_open(void);              /* SERVO_PWM_CCR_OPEN  (135 deg) */
void servo_close(void);             /* SERVO_PWM_CCR_CLOSE (0 deg)   */

#endif /* __SERVO_H */
