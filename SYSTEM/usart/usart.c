#include "sys.h"
#include "usart.h"

static GPIO_InitTypeDef  GPIO_InitStructure;
static NVIC_InitTypeDef  NVIC_InitStructure;
static USART_InitTypeDef USART_InitStructure;

#pragma import(__use_no_semihosting_swi)

struct __FILE { int handle; };
FILE __stdout;
FILE __stdin;

void usart1_putc(char c)
{
    while(USART_GetFlagStatus(USART1, USART_FLAG_TXE) == RESET) {
        /* bounded by hardware TX time at 115200 baud */
    }
    USART_SendData(USART1, (uint16_t)(uint8_t)c);
}

int fputc(int ch, FILE *f)
{
    (void)f;
    usart1_putc((char)ch);
    return ch;
}

void _sys_exit(int return_code)
{
    (void)return_code;
}

/* ---------------- RX ring buffer (ISR producer / main loop consumer) ------ */
#define U1_RX_SIZE   128u
#define U1_RX_MASK   (U1_RX_SIZE - 1u)

static volatile uint8_t  s_u1_buf[U1_RX_SIZE];
static volatile uint16_t s_u1_head = 0;
static volatile uint16_t s_u1_tail = 0;

void usart1_init(uint32_t baud)
{
    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOA, ENABLE);
    RCC_APB2PeriphClockCmd(RCC_APB2Periph_USART1, ENABLE);

    GPIO_InitStructure.GPIO_Pin   = GPIO_Pin_9 | GPIO_Pin_10;
    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_AF;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
    GPIO_InitStructure.GPIO_OType = GPIO_OType_PP;
    GPIO_InitStructure.GPIO_PuPd  = GPIO_PuPd_NOPULL;
    GPIO_Init(GPIOA, &GPIO_InitStructure);

    GPIO_PinAFConfig(GPIOA, GPIO_PinSource9,  GPIO_AF_USART1);
    GPIO_PinAFConfig(GPIOA, GPIO_PinSource10, GPIO_AF_USART1);

    USART_InitStructure.USART_BaudRate            = baud;
    USART_InitStructure.USART_WordLength          = USART_WordLength_8b;
    USART_InitStructure.USART_StopBits            = USART_StopBits_1;
    USART_InitStructure.USART_Parity              = USART_Parity_No;
    USART_InitStructure.USART_HardwareFlowControl = USART_HardwareFlowControl_None;
    USART_InitStructure.USART_Mode                = USART_Mode_Rx | USART_Mode_Tx;
    USART_Init(USART1, &USART_InitStructure);

    s_u1_head = 0;
    s_u1_tail = 0;

    USART_ITConfig(USART1, USART_IT_RXNE, ENABLE);

    NVIC_InitStructure.NVIC_IRQChannel                   = USART1_IRQn;
    NVIC_InitStructure.NVIC_IRQChannelPreemptionPriority = 2;
    NVIC_InitStructure.NVIC_IRQChannelSubPriority        = 2;
    NVIC_InitStructure.NVIC_IRQChannelCmd                = ENABLE;
    NVIC_Init(&NVIC_InitStructure);

    USART_Cmd(USART1, ENABLE);
}

void USART1_IRQHandler(void)
{
    if(USART_GetITStatus(USART1, USART_IT_RXNE) != RESET) {
        uint8_t d = (uint8_t)USART_ReceiveData(USART1);
        uint16_t next = (uint16_t)((s_u1_head + 1u) & U1_RX_MASK);

        if(next != s_u1_tail) {
            s_u1_buf[s_u1_head] = d;
            s_u1_head = next;
        }
        /* overrun (ORE) is cleared by the SR-then-DR read sequence above */
    }
}

int usart1_getc(void)
{
    int c = -1;

    if(s_u1_tail != s_u1_head) {
        c = (int)s_u1_buf[s_u1_tail];
        s_u1_tail = (uint16_t)((s_u1_tail + 1u) & U1_RX_MASK);
    }
    return c;
}

void usart1_rx_flush(void)
{
    s_u1_tail = s_u1_head;
}
