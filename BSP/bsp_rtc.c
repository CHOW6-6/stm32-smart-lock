#include "bsp_rtc.h"
#include "sys.h"

#define RTC_BKP_MAGIC   0x5A5Au

/* Bring the RTC up on LSI and give it a defined initial time/date.
 * On a warm reset (SWD reset button) the backup domain survives, so the
 * magic register tells us the RTC is already running and holds real time. */
void bsp_rtc_init(void)
{
    RTC_InitTypeDef rtc_init;
    RTC_TimeTypeDef rtc_time;
    RTC_DateTypeDef rtc_date;
    uint32_t guard;

    RCC_APB1PeriphClockCmd(RCC_APB1Periph_PWR, ENABLE);
    PWR_BackupAccessCmd(ENABLE);

    if(RTC_ReadBackupRegister(RTC_BKP_DR0) == RTC_BKP_MAGIC) {
        return;   /* RTC already configured and counting */
    }

    /* LSI ~32 kHz as RTC clock source (bounded wait, never spin forever) */
    RCC_LSICmd(ENABLE);
    guard = 0;
    while(RCC_GetFlagStatus(RCC_FLAG_LSIRDY) == RESET) {
        if(++guard > 2000000u) {
            break;   /* keep going; RTC will just run off if LSI never starts */
        }
    }
    RCC_RTCCLKConfig(RCC_RTCCLKSource_LSI);
    RCC_RTCCLKCmd(ENABLE);

    (void)RTC_WaitForSynchro();

    /* 32 kHz LSI: async 128 * sync 256 = 32768 -> 1 Hz */
    rtc_init.RTC_HourFormat   = RTC_HourFormat_24;
    rtc_init.RTC_AsynchPrediv = 0x7F;
    rtc_init.RTC_SynchPrediv  = 0xFF;
    (void)RTC_Init(&rtc_init);

    rtc_time.RTC_Hours   = 0;
    rtc_time.RTC_Minutes = 0;
    rtc_time.RTC_Seconds = 0;
    rtc_time.RTC_H12     = RTC_H12_AM;

    rtc_date.RTC_Year    = 26;
    rtc_date.RTC_Month   = RTC_Month_January;
    rtc_date.RTC_Date    = 1;
    rtc_date.RTC_WeekDay = RTC_Weekday_Thursday;

    RTC_WriteProtectionCmd(DISABLE);
    (void)RTC_SetTime(RTC_Format_BIN, &rtc_time);
    (void)RTC_SetDate(RTC_Format_BIN, &rtc_date);
    RTC_WriteProtectionCmd(ENABLE);

    RTC_WriteBackupRegister(RTC_BKP_DR0, RTC_BKP_MAGIC);
}

uint8_t bsp_rtc_get(uint8_t *hour, uint8_t *min, uint8_t *sec)
{
    RTC_TimeTypeDef t;

    RTC_GetTime(RTC_Format_BIN, &t);
    *hour = (uint8_t)t.RTC_Hours;
    *min  = (uint8_t)t.RTC_Minutes;
    *sec  = (uint8_t)t.RTC_Seconds;
    return 1;
}

uint8_t bsp_rtc_set(uint8_t hour, uint8_t min, uint8_t sec)
{
    RTC_TimeTypeDef t;
    uint8_t ok;

    if(hour > 23 || min > 59 || sec > 59) {
        return 0;
    }
    t.RTC_Hours   = hour;
    t.RTC_Minutes = min;
    t.RTC_Seconds = sec;
    t.RTC_H12     = RTC_H12_AM;

    RTC_WriteProtectionCmd(DISABLE);
    ok = (RTC_SetTime(RTC_Format_BIN, &t) == SUCCESS) ? 1u : 0u;
    RTC_WriteProtectionCmd(ENABLE);
    return ok;
}
