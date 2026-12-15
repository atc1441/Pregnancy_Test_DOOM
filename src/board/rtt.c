/* SEGGER RTT, plus a non-blocking USART1 mirror (8N1). */
#include <stdarg.h>

#include "board.h"
#include "hw.h"
#include "platform.h"

struct rtt_buf {
    const char *name;
    uint8_t *buf;
    unsigned size;
    volatile unsigned w;
    volatile unsigned r;
    unsigned flags;
};

struct rtt_cb {
    char id[16];
    int max_up;
    int max_down;
    struct rtt_buf up;
    struct rtt_buf down;
};

static uint8_t up_mem[1024];
static uint8_t down_mem[32];

__attribute__((used, aligned(16))) struct rtt_cb rtt_cb = {
    "SEGGER RTT", 1, 1,
    {"Terminal", up_mem, sizeof up_mem, 0, 0, 0},
    {"Terminal", down_mem, sizeof down_mem, 0, 0, 0},
};

static int usart_on;

void board_usart_init(void)
{
    uint32_t div;
    RCC_APB2ENR |= (1u << 2) | (1u << 14);
    pin_cfg(GPIOA, 9u, PIN_AF_50);
    pin_cfg(GPIOA, 10u, PIN_IN);
    div = (board_pclk2() + 115200u / 2u) / 115200u;
    USART1_BRR = div;
    USART1_CR1 = (1u << 13) | (1u << 3) | (1u << 2);
    usart_on = 1;
}

void rtt_putc(char c)
{
    struct rtt_buf *u = &rtt_cb.up;
    unsigned w = u->w;
    unsigned n = w + 1u;
    if (n >= u->size)
        n = 0;
    if (n == u->r)
        return;
    u->buf[w] = (uint8_t)c;
    u->w = n;
    if (usart_on && (USART1_SR & (1u << 7)))
        USART1_DR = (uint8_t)c;
}

void rtt_puts(const char *s)
{
    while (s && *s)
        rtt_putc(*s++);
}

void rtt_printf(const char *f, ...)
{
    char b[128];
    va_list ap;
    int n, i;
    va_start(ap, f);
    n = plat_vfmt(b, (int)sizeof b, f, ap);
    va_end(ap);
    if (n > (int)sizeof b - 1)
        n = (int)sizeof b - 1;
    for (i = 0; i < n; i++)
        rtt_putc(b[i]);
}
