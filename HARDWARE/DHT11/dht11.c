#include "dht11.h"
#include "delay.h"

/* DHT11 driver for PG9 (single-wire, open-drain with external pull-up).
 *
 * Ported from D:\stm32_code\1124-DHT11\sensor.c. The start pulse, the
 * response wait and the per-bit sampling keep the reference delays and the
 * reference timeout bounds exactly (4200 / 80 / 100 loop counts), so the
 * read is bounded even when the sensor is missing or the wire is stuck.
 * delay_us() busy-waits on TIM5 (1 MHz, 1 us per tick); delay_ms() yields with
 * vTaskDelay() once the scheduler runs (see SYSTEM\delay\delay.c). */

/* PG9 as open-drain output: used to drive the start pulse low. */
static void dht11_pin_output(void)
{
    GPIO_InitTypeDef gpio;

    gpio.GPIO_Pin   = DHT11_DATA_PIN;
    gpio.GPIO_Mode  = GPIO_Mode_OUT;
    gpio.GPIO_Speed = GPIO_Speed_2MHz;
    gpio.GPIO_OType = GPIO_OType_OD;
    gpio.GPIO_PuPd  = GPIO_PuPd_NOPULL;
    GPIO_Init(DHT11_DATA_PORT, &gpio);
}

/* PG9 as input: the sensor drives the line during the response and data. */
static void dht11_pin_input(void)
{
    GPIO_InitTypeDef gpio;

    gpio.GPIO_Pin   = DHT11_DATA_PIN;
    gpio.GPIO_Mode  = GPIO_Mode_IN;
    gpio.GPIO_Speed = GPIO_Speed_2MHz;
    gpio.GPIO_OType = GPIO_OType_OD;
    gpio.GPIO_PuPd  = GPIO_PuPd_NOPULL;
    GPIO_Init(DHT11_DATA_PORT, &gpio);
}

void dht11_init(void)
{
    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOG, ENABLE);
}

int8_t dht11_read(uint8_t buf[5])
{
    uint8_t  frame[5] = {0, 0, 0, 0, 0};
    uint8_t  data;
    uint8_t  check_sum;
    uint32_t t;
    int      k;
    int      i;

    /* ---- start signal: idle high, low >= 18 ms, release and wait 30 us ---- */
    dht11_pin_output();

    DHT11_DQ_OUT = 1;
    DHT11_DQ_OUT = 0;
    delay_ms(18);
    DHT11_DQ_OUT = 1;
    delay_us(30);

    dht11_pin_input();

    /* ---- response: sensor pulls low ~80 us, then high ~80 us ---- */

    /* Reference -1 (a): wait for the line to leave idle high. */
    t = 0;
    while(DHT11_DQ_IN == 1)
    {
        delay_us(1);
        t++;

        if(t > 4200u)
            return DHT11_ERR_NO_RESPONSE;
    }

    /* Reference -1 (b): wait for the low phase to end.
     * The reference checks > 80 on this loop, keep it as is. */
    t = 0;
    while(DHT11_DQ_IN == 0)
    {
        delay_us(1);
        t++;

        if(t > 80u)
            return DHT11_ERR_NO_RESPONSE;
    }

    /* Reference -2: second wait for low to end. Kept verbatim from the
     * reference (the line is already high here, so this branch does not
     * spin; the code is preserved for compatibility). */
    t = 0;
    while(DHT11_DQ_IN == 0)
    {
        delay_us(1);
        t++;

        if(t > 80u)
            return DHT11_ERR_RESP_LOW;
    }

    /* Reference -3: wait for the response high phase to end. */
    t = 0;
    while(DHT11_DQ_IN == 1)
    {
        delay_us(1);
        t++;

        if(t > 80u)
            return DHT11_ERR_RESP_HIGH;
    }

    /* ---- 40 data bits, byte by byte, MSB first ----
     * Each bit: low ~50 us, then high 26..28 us ('0') or ~70 us ('1').
     * Sampled 40 us after the low phase ended: still high => '1'. */
    for(k = 0; k < 5; k++)
    {
        data = 0x00;

        for(i = 7; i >= 0; i--)
        {
            /* Reference -4: wait for the bit's low phase to end. */
            t = 0;
            while(DHT11_DQ_IN == 0)
            {
                delay_us(1);
                t++;

                if(t > 100u)
                    return DHT11_ERR_BIT_LOW;
            }

            delay_us(40);

            if(DHT11_DQ_IN == 1)
            {
                data |= (uint8_t)(0x01u << i);

                /* Reference -5: wait for the bit's high phase to end.
                 * As in the reference, t is NOT reset here: the > 100 bound
                 * is shared with the low-phase count of the same bit. */
                while(DHT11_DQ_IN == 1)
                {
                    delay_us(1);
                    t++;

                    if(t > 100u)
                        return DHT11_ERR_BIT_HIGH;
                }
            }
        }

        frame[k] = data;
    }

    /* ---- checksum: buf[4] == (buf[0] + buf[1] + buf[2] + buf[3]) & 0xFF ---- */
    check_sum = (uint8_t)(frame[0] + frame[1] + frame[2] + frame[3]);

    if(frame[4] != check_sum)
        return DHT11_ERR_CHECKSUM;

    /* Publish only a complete, checksum-verified frame. */
    for(k = 0; k < 5; k++)
        buf[k] = frame[k];

    return DHT11_OK;
}
