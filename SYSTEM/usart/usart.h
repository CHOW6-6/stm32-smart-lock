#ifndef __USART_H
#define __USART_H

#include "stdio.h"
#include "stm32f4xx_conf.h"
#include "sys.h"

/* USART1: debug terminal + printf (PA9 TX / PA10 RX, 115200 8N1).
 * RX bytes are queued by the RXNE interrupt into a 128-byte ring buffer and
 * consumed by the terminal module in the main loop. */
void usart1_init(uint32_t baud);
void usart1_putc(char c);     /* blocking TXE poll + send one byte on USART1 */
int  usart1_getc(void);       /* pop one received byte, -1 when empty */
void usart1_rx_flush(void);

#endif
