/* Reset, clock and SysTick for the STM32F103VCT6. PA13/PA14 stay on SWD. */
#include "hw.h"
#include "platform.h"

#define STACK_PAINT 0x5AC3A55Cu

extern uint32_t __stack_bottom[], __stack_top[];
extern uint32_t __data_start[], __data_end[], __data_load[];
extern uint32_t __ramfunc_start[], __ramfunc_end[], __ramfunc_load[];
extern uint32_t __bss_start[], __bss_end[];
extern uint32_t __dyn_start[];

void Fault_Handler(void);
void SysTick_Handler(void);
void Default_Handler(void);

static uint32_t cpu_hz = 8000000u;
static uint32_t pclk1 = 8000000u;
static uint32_t pclk2 = 8000000u;
static uint32_t timclk = 8000000u;
static volatile uint32_t ms_count;

uint32_t board_hz(void) { return cpu_hz; }
uint32_t board_pclk1(void) { return pclk1; }
uint32_t board_pclk2(void) { return pclk2; }
uint32_t board_timclk(void) { return timclk; }

static void systick_on(void)
{
    SYST_RVR = cpu_hz / 1000u - 1u;
    SYST_CVR = 0;
    SYST_CSR = 7u;
}

static void spin(uint32_t n)
{
    while (n--)
        __asm volatile("nop");
}

/* Match the stock idle levels. PC12 then PC11 brings the rails up.
   PA13 and PA14 stay untouched so SWD keeps working. JTAG on PB3/PB4
   is released; SWD remains. */
static void rails_on(void)
{
    unsigned i;
    RCC_APB2ENR |= 0x7Du;
    AFIO_MAPR = (AFIO_MAPR & ~(7u << 24)) | (2u << 24);
    pin_cfg(GPIOC, 11u, PIN_PP_50);
    pin_cfg(GPIOC, 12u, PIN_PP_50);
    pin_set(GPIOC, 11u, 0);
    pin_set(GPIOC, 12u, 0);
    spin(40000u);
    pin_set(GPIOC, 12u, 1);
    spin(40000u);
    pin_set(GPIOC, 11u, 1);
    spin(80000u);
    for (i = 0; i <= 8u; i++)
        pin_cfg(GPIOB, i, PIN_PP_50);
    for (i = 10; i <= 12u; i++)
        pin_cfg(GPIOB, i, PIN_PP_50);
    pin_set(GPIOB, 0u, 0);
    pin_set(GPIOB, 1u, 0);
    pin_set(GPIOB, 2u, 0);
    for (i = 3; i <= 8u; i++)
        pin_set(GPIOB, i, 1);
    pin_set(GPIOB, 10u, 1);
    pin_set(GPIOB, 11u, 1);
    pin_set(GPIOB, 12u, 1);
    for (i = 0; i <= 5u; i++) {
        pin_cfg(GPIOC, i, PIN_PP_50);
        pin_set(GPIOC, i, 1);
    }
    for (i = 6; i <= 8u; i++) {
        pin_cfg(GPIOC, i, PIN_PP_50);
        pin_set(GPIOC, i, 0);
    }
    /* The backlight stays OFF here. It used to come on at this point, and
       until lcd_init paints the panel's memory black the glass glowed white
       for the whole start-up. plat_init switches it on once the start screen
       is up. */
    pin_cfg(GPIOC, 9u, PIN_PP_50);
    pin_set(GPIOC, 9u, 0);
    pin_cfg(GPIOC, 10u, PIN_PP_50);
    pin_set(GPIOC, 10u, 1);
    pin_cfg(GPIOE, 0u, PIN_PP_50);
    pin_cfg(GPIOE, 1u, PIN_PP_50);
    pin_set(GPIOE, 0u, 1);
    pin_set(GPIOE, 1u, 1);
    pin_cfg(GPIOA, 8u, PIN_PP_50);
    pin_set(GPIOA, 8u, 1);
    pin_cfg(GPIOA, 15u, PIN_PP_50);
    pin_set(GPIOA, 15u, 1);
}

void clock_init(void)
{
    int hse = 0;
    uint32_t t;

    iwdg_kick();
    /* The device's own bootloader hands over with the PLL running at 36 MHz.
       PLLMUL cannot be changed while PLLON is set -- the write goes nowhere,
       and we would stay at 36 MHz with nothing looking wrong afterwards
       except every measured time. So go back to HSI first and switch the PLL
       off. After a real reset that is the state anyway, and it costs a few
       cycles. */
    RCC_CR |= 1u;                               /* HSION */
    while (!(RCC_CR & 2u))                      /* HSIRDY */
        ;
    RCC_CFGR &= ~3u;                            /* SYSCLK = HSI */
    while (RCC_CFGR & (3u << 2))
        ;
    RCC_CR &= ~(1u << 24);                      /* PLL off */
    while (RCC_CR & (1u << 25))
        ;
    rails_on();
    FLASH_ACR = (FLASH_ACR & ~7u) | 2u | (1u << 4);
    RCC_CR |= 1u << 16;
    /* Wait for the crystal, and keep it short. This loop still runs on HSI at
       8 MHz, so every pass costs about a microsecond; the old million cost a
       measured 1.9 seconds on every start -- for a crystal this board does
       not even have fitted (HSERDY never comes up, the device runs on HSI at
       64 MHz).

       Measured: 1000000 passes -> first picture after 2300..2400 ms, 60000 ->
       400..500 ms, 5000 -> 300..400 ms. That is about 14.5 cycles a pass; the
       flash is already set to two wait states here even though the core still
       runs at 8 MHz. A real HSE is up after one or two milliseconds, and ST's
       own limit is 1280 passes. 10000 is eight times that and costs 18 ms. */
    for (t = 0; t < 10000u; t++) {
        if ((t & 0x3FFu) == 0u)
            iwdg_kick();
        if (RCC_CR & (1u << 17)) {
            hse = 1;
            break;
        }
    }
    /* Prescalers first: APB1 must stay at or below 36 MHz. ADC at PCLK2/6. */
    RCC_CFGR = (4u << 8) | (2u << 14);
    if (hse) {
        /* 8 MHz HSE * 9 = 72 MHz. The stock image was built with HSE_VALUE 8 MHz. */
        RCC_CFGR |= (1u << 16) | (7u << 18);
        cpu_hz = 72000000u;
        pclk1 = 36000000u;
        pclk2 = 72000000u;
        timclk = 72000000u;
    } else {
        RCC_CR &= ~(1u << 16);
        /* HSI/2 * 16 = 64 MHz when the crystal does not start. */
        RCC_CFGR = (RCC_CFGR & ~((1u << 16) | (0xFu << 18))) | (0xEu << 18);
        RCC_CFGR |= (4u << 8) | (2u << 14);
        cpu_hz = 64000000u;
        pclk1 = 32000000u;
        pclk2 = 64000000u;
        timclk = 64000000u;
    }
    RCC_CR |= 1u << 24;
    while ((RCC_CR & (1u << 25)) == 0u)
        iwdg_kick();
    RCC_CFGR = (RCC_CFGR & ~3u) | 2u;
    while ((RCC_CFGR & (3u << 2)) != (2u << 2))
        iwdg_kick();
    systick_on();
    DEMCR |= 1u << 24;
    DWT_CYCCNT = 0;
    DWT_CTRL |= 1u;
}

uint32_t plat_ms(void) { return ms_count; }
uint32_t plat_cycles(void) { return DWT_CYCCNT; }
void plat_idle(void) { __asm volatile("wfi"); }

void plat_delay_ms(uint32_t ms)
{
    uint32_t t = ms_count;
    while (ms_count - t < ms)
        iwdg_kick();
}

__attribute__((naked, noreturn, used)) void Reset_Handler(void)
{
    __asm volatile(
        "cpsid i\n"
        "ldr r0, =0x40003000\n" /* IWDG kick, in case the option bytes already run it */
        "ldr r1, =0xAAAA\n"
        "str r1, [r0]\n"
        "ldr r0, =__stack_top\n"
        "mov sp, r0\n"
        "ldr r1, =__stack_bottom\n"
        "ldr r2, =0x5AC3A55C\n"
        "1: str r2, [r1], #4\n"
        "cmp r1, r0\n"
        "blo 1b\n"
        "b reset_c\n");
}

extern const uintptr_t vectors[];

__attribute__((used, noreturn)) void reset_c(void)
{
    unsigned i;
    SYST_CSR = 0;
    for (i = 0; i < 8u; i++) {
        REG32(0xE000E180u + 4u * i) = 0xFFFFFFFFu;
        REG32(0xE000E280u + 4u * i) = 0xFFFFFFFFu;
    }
    /* The address of our own vector table, not a constant: the image sits at
       0x08003000, and the bootloader has already pointed VTOR there -- but
       after a real reset it reads 0. */
    SCB_VTOR = (uint32_t)(uintptr_t)vectors;
    __asm volatile("dsb\nisb");
    for (uint32_t *s = __data_load, *d = __data_start; d < __data_end;)
        *d++ = *s++;
    for (uint32_t *s = __ramfunc_load, *d = __ramfunc_start; d < __ramfunc_end;)
        *d++ = *s++;
    for (uint32_t *p = __bss_start; p < __bss_end; p++)
        *p = 0;
    for (uint32_t *p = __dyn_start; p < (uint32_t *)(void *)__dyn_free; p++)
        *p = 0;
    SCB_SHCSR |= (1u << 16) | (1u << 17) | (1u << 18);
    clock_init();
    __asm volatile("cpsie i");
    app_main();
    plat_power_off();
}

/* Filled in by plat.c. A weak default keeps the link alive if plat is dropped. */
__attribute__((weak)) void board_systick(void) {}

void SysTick_Handler(void)
{
    ms_count++;
    if ((ms_count & 63u) == 0u)
        iwdg_kick();
    board_systick();
}

/* In rtt.c, where USART1 lives: the flasher's knock restarts the meter
   so the bootloader's window opens under it. */
void USART1_IRQHandler(void);

void RTCAlarm_IRQHandler(void)
{
    EXTI_PR = 1u << 17;
    RTC_CRL &= ~(1u << 1);
}

void Default_Handler(void) {}

uint32_t plat_stack_used(void)
{
    const uint32_t *p = __stack_bottom;
    while (p < __stack_top && *p == STACK_PAINT)
        p++;
    return (uint32_t)((uintptr_t)__stack_top - (uintptr_t)p);
}

#define VEC_COUNT 76

__attribute__((section(".vectors"), used)) const uintptr_t vectors[VEC_COUNT] = {
    [0] = (uintptr_t)__stack_top,
    [1] = (uintptr_t)Reset_Handler,
    [2] = (uintptr_t)Default_Handler,
    [3] = (uintptr_t)Fault_Handler,
    [4] = (uintptr_t)Fault_Handler,
    [5] = (uintptr_t)Fault_Handler,
    [6] = (uintptr_t)Fault_Handler,
    [7 ... 10] = 0,
    [11] = (uintptr_t)Default_Handler,
    [12] = (uintptr_t)Default_Handler,
    [13] = 0,
    [14] = (uintptr_t)Default_Handler,
    [15] = (uintptr_t)SysTick_Handler,
    [16 ... VEC_COUNT - 1] = (uintptr_t)Default_Handler,
    [53] = (uintptr_t)USART1_IRQHandler,   /* IRQ 37: the flasher's knock */
    [57] = (uintptr_t)RTCAlarm_IRQHandler,
};
