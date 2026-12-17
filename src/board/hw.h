/* STM32F103 register map used by the Clearblue board layer. */
#pragma once
#include <stdint.h>

#define REG32(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define REG16(a) (*(volatile uint16_t *)(uintptr_t)(a))

#define FLASH_BASE 0x08000000u
#define SRAM_BASE  0x20000000u
#define SRAM_SIZE  0x0000C000u
#define SETTINGS_PAGE 0x0807F000u
/* A page of its own ahead of it for the board (touch calibration and
   whatever follows). Kept apart from the Doom page because writing either
   one erases the whole page, so sharing would wipe the other out. The block
   cache in nor.c ends one page earlier to match. */
#define BOARD_PAGE    (SETTINGS_PAGE - 0x800u)

#define RCC_CR      REG32(0x40021000u)
#define RCC_CFGR    REG32(0x40021004u)
#define RCC_APB2RSTR REG32(0x4002100Cu)
#define RCC_AHBENR  REG32(0x40021014u)
#define RCC_APB2ENR REG32(0x40021018u)
#define RCC_APB1ENR REG32(0x4002101Cu)
#define RCC_BDCR    REG32(0x40021020u)
#define RCC_CSR     REG32(0x40021024u)

#define FLASH_ACR   REG32(0x40022000u)
#define FLASH_KEYR  REG32(0x40022004u)
#define FLASH_SR    REG32(0x4002200Cu)
#define FLASH_CR    REG32(0x40022010u)
#define FLASH_AR    REG32(0x40022014u)

#define GPIOA 0x40010800u
#define GPIOB 0x40010C00u
#define GPIOC 0x40011000u
#define GPIOD 0x40011400u
#define GPIOE 0x40011800u
#define GPIO_CRL(p) REG32((p) + 0x00u)
#define GPIO_CRH(p) REG32((p) + 0x04u)
#define GPIO_IDR(p) REG32((p) + 0x08u)
#define GPIO_ODR(p) REG32((p) + 0x0Cu)
#define GPIO_BSRR(p) REG32((p) + 0x10u)
#define GPIO_BRR(p) REG32((p) + 0x14u)

#define AFIO_EXTICR1 REG32(0x40010008u)
#define AFIO_MAPR    REG32(0x40010004u)

#define EXTI_IMR  REG32(0x40010400u)
#define EXTI_RTSR REG32(0x40010408u)
#define EXTI_FTSR REG32(0x4001040Cu)
#define EXTI_PR   REG32(0x40010414u)

#define ADC1_SR   REG32(0x40012400u)
#define ADC1_CR1  REG32(0x40012404u)
#define ADC1_CR2  REG32(0x40012408u)
#define ADC1_SMPR2 REG32(0x40012410u)
#define ADC1_SQR1 REG32(0x4001242Cu)
#define ADC1_SQR3 REG32(0x40012434u)
#define ADC1_DR   REG32(0x4001244Cu)

/* DMA1: channel 4 is SPI2_RX, channel 5 is SPI2_TX. */
#define DMA1_ISR    REG32(0x40020000u)
#define DMA1_IFCR   REG32(0x40020004u)
#define DMA1_CCR4   REG32(0x40020044u)
#define DMA1_CNDTR4 REG32(0x40020048u)
#define DMA1_CPAR4  REG32(0x4002004Cu)
#define DMA1_CMAR4  REG32(0x40020050u)
#define DMA1_CCR5   REG32(0x40020058u)
#define DMA1_CNDTR5 REG32(0x4002005Cu)
#define DMA1_CPAR5  REG32(0x40020060u)
#define DMA1_CMAR5  REG32(0x40020064u)
#define DMA1_TCIF4  (1u << 13)
#define DMA1_CGIF4  (1u << 12)
#define DMA1_CGIF5  (1u << 16)
#define SPI2_DR_ADDR 0x4000380Cu

#define SPI2_CR1 REG32(0x40003800u)
#define SPI2_CR2 REG32(0x40003804u)
#define SPI2_SR  REG32(0x40003808u)
#define SPI2_DR  REG32(0x4000380Cu)

#define USART1_SR REG32(0x40013800u)
#define USART1_DR REG32(0x40013804u)
#define USART1_BRR REG32(0x40013808u)
#define USART1_CR1 REG32(0x4001380Cu)

#define TIM5_CR1  REG32(0x40000C00u)
#define TIM5_CCMR1 REG32(0x40000C18u)
#define TIM5_CCMR2 REG32(0x40000C1Cu)
#define TIM5_CCER REG32(0x40000C20u)
#define TIM5_PSC  REG32(0x40000C28u)
#define TIM5_ARR  REG32(0x40000C2Cu)
#define TIM5_CCR2 REG32(0x40000C38u)
#define TIM5_CCR3 REG32(0x40000C3Cu)

#define PWR_CR    REG32(0x40007000u)
#define PWR_CSR   REG32(0x40007004u)
#define BKP_RTCCR REG32(0x40006C2Cu)
#define RTC_CRL   REG32(0x40002804u)
#define RTC_PRLH  REG32(0x40002808u)
#define RTC_PRLL  REG32(0x4000280Cu)
#define RTC_DIVH  REG32(0x40002810u)
#define RTC_DIVL  REG32(0x40002814u)
#define RTC_CNTH  REG32(0x40002818u)
#define RTC_CNTL  REG32(0x4000281Cu)
#define RTC_ALRH  REG32(0x40002820u)
#define RTC_ALRL  REG32(0x40002824u)
#define RTC_CRH   REG32(0x40002800u)

#define IWDG_KR   REG32(0x40003000u)

#define FSMC_BCR1 REG32(0xA0000000u)
#define FSMC_BTR1 REG32(0xA0000004u)
#define FSMC_BWTR1 REG32(0xA0000104u)

#define LCD_CMD REG16(0x60000000u)
#define LCD_RAM REG16(0x60020000u)
/* Two pixels in one store: the FSMC splits a word access to the 16 bit
   bus into two halfword accesses, and both addresses carry bit 16, which
   is what tells the panel data from command. */
#define LCD_RAM32 REG32(0x60020000u)

#define SCB_CPUID REG32(0xE000ED00u)
#define SCB_ICSR  REG32(0xE000ED04u)
#define SCB_VTOR  REG32(0xE000ED08u)
#define SCB_AIRCR REG32(0xE000ED0Cu)
#define SCB_SCR   REG32(0xE000ED10u)
#define SCB_SHCSR REG32(0xE000ED24u)
#define SCB_CFSR  REG32(0xE000ED28u)
#define SCB_HFSR  REG32(0xE000ED2Cu)
#define SCB_MMFAR REG32(0xE000ED34u)
#define SCB_BFAR  REG32(0xE000ED38u)

#define SYST_CSR REG32(0xE000E010u)
#define SYST_RVR REG32(0xE000E014u)
#define SYST_CVR REG32(0xE000E018u)

#define DEMCR    REG32(0xE000EDFCu)
#define DWT_CTRL REG32(0xE0001000u)
#define DWT_CYCCNT REG32(0xE0001004u)

#define NVIC_ISER0 REG32(0xE000E100u)
#define NVIC_ISER1 REG32(0xE000E104u)

#define PIN_ANALOG 0x0u
#define PIN_PP_50  0x3u
#define PIN_IN     0x4u
/* Input with a pull resistor; ODR picks the direction, 0 = down, 1 = up. */
#define PIN_IN_PULL 0x8u
#define PIN_AF_50  0xBu

static inline void iwdg_kick(void) { IWDG_KR = 0xAAAAu; }

static inline void pin_cfg(uint32_t port, unsigned pin, uint32_t mode)
{
    volatile uint32_t *r = pin < 8u ? &GPIO_CRL(port) : &GPIO_CRH(port);
    unsigned s = (pin & 7u) * 4u;
    *r = (*r & ~(0xFu << s)) | ((mode & 0xFu) << s);
}

static inline void pin_set(uint32_t port, unsigned pin, int high)
{
    GPIO_BSRR(port) = high ? (1u << pin) : (1u << (pin + 16u));
}

void clock_init(void);
uint32_t board_hz(void);
uint32_t board_pclk1(void);
uint32_t board_pclk2(void);
uint32_t board_timclk(void);
