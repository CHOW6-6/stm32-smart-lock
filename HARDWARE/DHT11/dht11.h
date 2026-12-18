#ifndef __DHT11_H
#define __DHT11_H

#include "sys.h"

/* DHT11 temperature / humidity sensor, single-wire data line on PG9.
 * Pin assignment, timing and timeout bounds are taken verbatim from the
 * verified reference project D:\stm32_code\1124-DHT11 (sensor.c / main.c).
 *
 * Frame layout (5 bytes, MSB first on the wire):
 *   buf[0] = humidity integral,  buf[1] = humidity decimal
 *   buf[2] = temperature integral, buf[3] = temperature decimal
 *   buf[4] = checksum = (buf[0] + buf[1] + buf[2] + buf[3]) & 0xFF
 * buf is only valid when dht11_read() returns DHT11_OK (0). */

#define DHT11_DATA_PORT         GPIOG
#define DHT11_DATA_PIN          GPIO_Pin_9
#define DHT11_DATA_NUM          9u
#define DHT11_DQ_IN             PGin(DHT11_DATA_NUM)   /* read  PG9  */
#define DHT11_DQ_OUT            PGout(DHT11_DATA_NUM)  /* write PG9  */

/* dht11_read() result codes. 0 = success, negative = failure.
 * -1 .. -6 are the reference codes, unchanged. */
#define DHT11_OK                0
#define DHT11_ERR_NO_RESPONSE   (-1)  /* bus never pulled low after the start
                                         pulse, or response low never ended */
#define DHT11_ERR_RESP_LOW      (-2)  /* response low phase timed out */
#define DHT11_ERR_RESP_HIGH     (-3)  /* response high phase timed out */
#define DHT11_ERR_BIT_LOW       (-4)  /* data bit low phase timed out */
#define DHT11_ERR_BIT_HIGH      (-5)  /* data bit high phase timed out */
#define DHT11_ERR_CHECKSUM      (-6)  /* buf[4] != sum of buf[0..3] */

/* Enables the GPIOG peripheral clock. Call once before dht11_read(). */
void   dht11_init(void);

/* Blocking single-shot read (~22 ms worst case, every wait loop is bounded).
 * Returns DHT11_OK and fills buf[0..4] on success; returns a negative
 * DHT11_ERR_* code on timeout or checksum mismatch, in which case buf is
 * left untouched. */
int8_t dht11_read(uint8_t buf[5]);

#endif
