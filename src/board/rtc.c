// Real-time clock. The board has a 32.768 kHz crystal on PC14/PC15, and the
// backup domain survives every reset: RCC_BDCR was found holding 0x8103 (LSE
// on, LSE ready, RTC on LSE, RTC enabled) with the counter rising by three in
// three seconds. So this file only sets up what is missing and leaves a
// running clock alone -- resetting the backup domain would stop the crystal
// and lose the time.
//
// The counter counts seconds since 1 January 2000, 00:00. Whether it really
// does is told by a password of our own in a backup register: without it the
// time is unknown and is shown as unknown, rather than inventing one.

#include "board.h"
#include "hw.h"
#include "platform.h"

#define RTC_CRH   REG32(0x40002800u)
#define RTC_CRL   REG32(0x40002804u)
#define RTC_PRLH  REG32(0x40002808u)
#define RTC_PRLL  REG32(0x4000280Cu)
#define RTC_CNTH  REG32(0x40002818u)
#define RTC_CNTL  REG32(0x4000281Cu)
#define BKP_DR2   REG32(0x40006C08u)
#define BKP_DR3   REG32(0x40006C0Cu)
#define PWR_CR    REG32(0x40007000u)

#define RTC_RTOFF (1u << 5)
#define RTC_CNF   (1u << 4)
#define RTC_RSF   (1u << 3)

#define RTC_MARK  0x5A17u    /* "these seconds are our timebase" */

static int rtc_up;

static void rtc_wait_off(void)
{
    uint32_t t = plat_ms();
    while (!(RTC_CRL & RTC_RTOFF)) {
        iwdg_kick();
        if (plat_ms() - t > 200u)
            return;
    }
}

void board_rtc_init(void)
{
    uint32_t t;
    RCC_APB1ENR |= (1u << 28) | (1u << 27);   /* PWR and backup interface */
    PWR_CR |= 1u << 8;                        /* DBP: backup domain writable */

    /* The crystal first, whatever else is already set. RCC_BDCR was once
       found holding 0x8100: RTC enabled and pointed at LSE, but LSEON off. A
       condition that checks only RTCEN and the source takes that for set up
       and leaves a clock standing with no tick. It shows as a time that does
       not advance, and it is a stable state: every further start would skip
       it again. */
    if (!(RCC_BDCR & 2u)) {                   /* LSERDY */
        RCC_BDCR |= 1u;                       /* LSEON */
        t = plat_ms();
        while (!(RCC_BDCR & 2u)) {
            iwdg_kick();
            if (plat_ms() - t > 2000u) {
                rtt_puts("rtc: no 32k crystal\n");
                return;
            }
        }
    }
    if (!(RCC_BDCR & (1u << 15)) || (RCC_BDCR & (3u << 8)) != (1u << 8)) {
        RCC_BDCR = (RCC_BDCR & ~(3u << 8)) | (1u << 8);   /* RTCSEL = LSE */
        RCC_BDCR |= 1u << 15;                             /* RTCEN */
    }
    /* Always set the prescaler, not only when setting up. PRL cannot be read
       back, so no check helps -- and what stood here was the 39 of the old
       standby path, which switched the RTC to LSI and to milliseconds. The
       result: the counter ran on at 820 Hz and the clock jumped by minutes
       after every set. */
    rtc_wait_off();
    RTC_CRL |= RTC_CNF;
    RTC_PRLH = 0u;
    RTC_PRLL = 32767u;                        /* 32768 / (32767 + 1) = 1 Hz */
    RTC_CRL &= ~RTC_CNF;
    rtc_wait_off();
    RTC_CRL &= ~RTC_RSF;
    t = plat_ms();
    while (!(RTC_CRL & RTC_RSF)) {            /* registers synchronised */
        iwdg_kick();
        if (plat_ms() - t > 1000u)
            break;
    }
    rtc_up = 1;
    rtt_printf("rtc %u s, %s\n", (unsigned)board_rtc_get(),
               board_rtc_valid() ? "set" : "not set");
}

uint32_t board_rtc_get(void)
{
    uint32_t hi, lo, hi2;
    if (!rtc_up)
        return 0;
    /* Two registers, one counter: it can roll over between the two reads,
       hence the retry. */
    do {
        hi = RTC_CNTH & 0xFFFFu;
        lo = RTC_CNTL & 0xFFFFu;
        hi2 = RTC_CNTH & 0xFFFFu;
    } while (hi != hi2);
    return (hi << 16) | lo;
}

int board_rtc_valid(void)
{
    return rtc_up && BKP_DR2 == RTC_MARK;
}

int board_rtc_set(uint32_t secs)
{
    if (!rtc_up)
        return -1;
    rtc_wait_off();
    RTC_CRL |= RTC_CNF;
    RTC_CNTH = secs >> 16;
    RTC_CNTL = secs & 0xFFFFu;
    RTC_CRL &= ~RTC_CNF;
    rtc_wait_off();
    BKP_DR2 = RTC_MARK;
    BKP_DR3 = 1u;
    return 0;
}

/* Days since 1 January 2000 into year, month, day. The calculation needs no
   loop over the years and holds far beyond any battery life (method after
   Howard Hinnant, civil calendar from days). */
void board_rtc_civil(uint32_t secs, dmc_time_t *o)
{
    int32_t z = (int32_t)(secs / 86400u) + 730425;   /* days since 0000-03-01 */
    int32_t era, doe, yoe, y, doy, mp, d, m;
    uint32_t rem = secs % 86400u;
    o->hour = (uint8_t)(rem / 3600u);
    o->min = (uint8_t)((rem / 60u) % 60u);
    o->sec = (uint8_t)(rem % 60u);
    o->wday = (uint8_t)((secs / 86400u + 5u) % 7u);  /* 2000-01-01 was a Saturday */
    era = (z >= 0 ? z : z - 146096) / 146097;
    doe = z - era * 146097;
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    y = yoe + era * 400;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp + (mp < 10 ? 3 : -9);
    o->year = (uint16_t)(y + (m <= 2 ? 1 : 0));
    o->mon = (uint8_t)m;
    o->day = (uint8_t)d;
}

uint32_t board_rtc_secs(const dmc_time_t *t)
{
    int32_t y = (int32_t)t->year - (t->mon <= 2 ? 1 : 0);
    int32_t era = (y >= 0 ? y : y - 399) / 400;
    int32_t yoe = y - era * 400;
    int32_t doy = (153 * (t->mon + (t->mon > 2 ? -3 : 9)) + 2) / 5 + t->day - 1;
    int32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int32_t days = era * 146097 + doe - 730425;
    if (days < 0)
        days = 0;
    return (uint32_t)days * 86400u + t->hour * 3600u + t->min * 60u + t->sec;
}
