#include "keypad.h"
#include "board_config.h"
#include "bsp_tick.h"
#include "delay.h"

/* ---------------- pin map (identical to 1216-GPIO-keyboard key.h) --------- */
/* columns: GPIO inputs with pull-up */
#define KP_C1   PCin(7)
#define KP_C2   PGin(15)
#define KP_C3   PAin(4)
#define KP_C4   PBin(7)

/* rows: push-pull outputs, idle high */
#define KP_R1   PCout(9)
#define KP_R2   PBout(6)
#define KP_R3   PEout(6)
#define KP_R4   PAout(8)

/* raw value must be identical for this many consecutive samples (~15 ms) */
#define KP_DEBOUNCE_CNT   3u

/* ---------------- key table (identical to reference KEYNUM[4][4]) --------- */
const uint8_t KEYNUM[4][4] = {
    {'*','0','#','D'},
    {'7','8','9','C'},
    {'4','5','6','B'},
    {'1','2','3','A'}
};

/* ---------------- non-blocking debounce state ----------------------------- */
static uint32_t s_last_ms  = 0;   /* tick of the last matrix sample */
static uint8_t  s_candidate = 0;  /* last raw key value seen */
static uint8_t  s_stable    = 0;  /* debounced key value, 0 = none */
static uint8_t  s_cnt       = 0;  /* consecutive identical samples */
static uint8_t  s_armed     = 1;  /* 1 = next press may be reported */

/* Drive one row low at a time, read columns, restore all rows high.
 * Returns the key character of the first pressed key found, or 0. */
static uint8_t keypad_read_raw(void)
{
    uint8_t row;
    uint8_t key = 0;

    for(row = 0; row < 4; row++)
    {
        KP_R1 = 1;
        KP_R2 = 1;
        KP_R3 = 1;
        KP_R4 = 1;
        switch(row)
        {
            case 0: KP_R1 = 0; break;
            case 1: KP_R2 = 0; break;
            case 2: KP_R3 = 0; break;
            case 3: KP_R4 = 0; break;
            default: break;
        }
        delay_us(10);                /* let row/column levels settle */

        if(KP_C1 == 0)      key = KEYNUM[row][0];
        else if(KP_C2 == 0) key = KEYNUM[row][1];
        else if(KP_C3 == 0) key = KEYNUM[row][2];
        else if(KP_C4 == 0) key = KEYNUM[row][3];

        if(key != 0)
        {
            break;                   /* handle one key per scan */
        }
    }

    KP_R1 = 1;                       /* restore idle state */
    KP_R2 = 1;
    KP_R3 = 1;
    KP_R4 = 1;
    return key;
}

void keypad_init(void)
{
    GPIO_InitTypeDef GPIO_InitStruct;

    /* clocks: E, A, B, C, G */
    RCC_AHB1PeriphClockCmd(RCC_AHB1Periph_GPIOE | RCC_AHB1Periph_GPIOA |
                           RCC_AHB1Periph_GPIOB | RCC_AHB1Periph_GPIOC |
                           RCC_AHB1Periph_GPIOG, ENABLE);

    /* columns: inputs with pull-up (PC7, PG15, PA4, PB7) */
    GPIO_InitStruct.GPIO_Mode  = GPIO_Mode_IN;
    GPIO_InitStruct.GPIO_PuPd  = GPIO_PuPd_UP;
    GPIO_InitStruct.GPIO_OType = GPIO_OType_PP;
    GPIO_InitStruct.GPIO_Speed = GPIO_Speed_50MHz;

    GPIO_InitStruct.GPIO_Pin = GPIO_Pin_7;
    GPIO_Init(GPIOC, &GPIO_InitStruct);

    GPIO_InitStruct.GPIO_Pin = GPIO_Pin_15;
    GPIO_Init(GPIOG, &GPIO_InitStruct);

    GPIO_InitStruct.GPIO_Pin = GPIO_Pin_4;
    GPIO_Init(GPIOA, &GPIO_InitStruct);

    GPIO_InitStruct.GPIO_Pin = GPIO_Pin_7;
    GPIO_Init(GPIOB, &GPIO_InitStruct);

    /* rows: push-pull outputs, idle high (PC9, PB6, PE6, PA8) */
    GPIO_InitStruct.GPIO_Mode  = GPIO_Mode_OUT;
    GPIO_InitStruct.GPIO_OType = GPIO_OType_PP;
    GPIO_InitStruct.GPIO_PuPd  = GPIO_PuPd_UP;
    GPIO_InitStruct.GPIO_Speed = GPIO_Speed_50MHz;

    GPIO_InitStruct.GPIO_Pin = GPIO_Pin_9;
    GPIO_Init(GPIOC, &GPIO_InitStruct);

    GPIO_InitStruct.GPIO_Pin = GPIO_Pin_6;
    GPIO_Init(GPIOB, &GPIO_InitStruct);

    GPIO_InitStruct.GPIO_Pin = GPIO_Pin_6;
    GPIO_Init(GPIOE, &GPIO_InitStruct);

    GPIO_InitStruct.GPIO_Pin = GPIO_Pin_8;
    GPIO_Init(GPIOA, &GPIO_InitStruct);

    KP_R1 = 1;
    KP_R2 = 1;
    KP_R3 = 1;
    KP_R4 = 1;

    /* reset debounce state; the first sample needs 3 identical readings */
    s_last_ms   = bsp_tick_ms();
    s_candidate = 0;
    s_stable    = 0;
    s_cnt       = 0;
    s_armed     = 1;
}

char keypad_scan(void)
{
    uint8_t raw;

    if(!bsp_tick_elapsed(&s_last_ms, KEYPAD_SCAN_PERIOD_MS))
    {
        return 0;
    }

    raw = keypad_read_raw();

    /* debounce: same raw value for KP_DEBOUNCE_CNT consecutive samples */
    if(raw == s_candidate)
    {
        if(s_cnt < KP_DEBOUNCE_CNT)
        {
            s_cnt++;
        }
    }
    else
    {
        s_candidate = raw;
        s_cnt       = 1;
    }

    if((s_cnt >= KP_DEBOUNCE_CNT) && (s_candidate != s_stable))
    {
        s_stable = s_candidate;
        if(s_stable == 0)
        {
            /* release confirmed: re-arm for the next press */
            s_armed = 1;
        }
        else if(s_armed)
        {
            s_armed = 0;
            return (char)s_stable;
        }
    }

    return 0;
}
