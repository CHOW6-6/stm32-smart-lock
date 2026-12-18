#include "bsp_wdg.h"
#include "sys.h"

void bsp_wdg_init(void)
{
    /* Freeze the watchdog while the core is halted by the debugger so that
     * single stepping over SWD does not trigger a reset. */
    DBGMCU_Config(DBGMCU_IWDG_STOP, ENABLE);

    IWDG_WriteAccessCmd(IWDG_WriteAccess_Enable);
    IWDG_SetPrescaler(IWDG_Prescaler_64);   /* LSI 32 kHz / 64 = 500 Hz */
    IWDG_SetReload(2000);                   /* 2000 / 500 Hz = 4 s */
    IWDG_ReloadCounter();
    IWDG_Enable();
}

void bsp_wdg_feed(void)
{
    IWDG_ReloadCounter();
}
