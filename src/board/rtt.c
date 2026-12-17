/* SEGGER RTT, plus a non-blocking USART1 mirror, and the way back into the
   device's own bootloader. */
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

/* The flasher's knock, and with it a way into the bootloader that needs no
   hands.

   uartflash.py opens every session by sending command 0 over and over until
   the bootloader answers, and the bootloader only listens for the first
   100 ms after a reset. That is why flashing used to mean pulling the power
   at the right moment -- a closed meter has no reset button. It does not have
   to: the game listens for that same knock and restarts itself, and the
   knocking that carries on lands inside the window the restart opens.

   Command 0 carries no data, so the frame never varies and this needs no
   parser -- only a counter over the nine bytes it consists of. A byte that
   does not fit starts the count again, and may itself be the first byte.

   The line is 8E1 here, not 8N1 as it was: that is what the bootloader and
   the flasher speak, and a receiver in the wrong shape sees a parity bit
   where it expects a stop bit and throws the byte away. The log mirror goes
   out in the same shape now, so a terminal watching it wants 8E1 too.

   What this cannot do is wake a sleeping meter. Standby stops the core, and
   with it this interrupt: the knocking then reaches nobody. Measured -- a
   flash right after one succeeded on the knock alone, the same thing minutes
   later, with the meter gone to standby in between, never got in. So: hands
   off only while the meter is awake. From standby it is the power or a reset
   as before. */
void USART1_IRQHandler(void)
{
    uint8_t c;
    if (!(USART1_SR & (1u << 5)))
        return;
    c = (uint8_t)USART1_DR;       /* clears RXNE, and any error flags with it */
    /* Everything arriving goes to the protocol in uartctl.c: it watches for
       the flasher's knock as well as for commands of its own. */
    board_uart_rx(c);
}

void board_usart_init(void)
{
    uint32_t div;
    RCC_APB2ENR |= (1u << 2) | (1u << 14);
    pin_cfg(GPIOA, 9u, PIN_AF_50);
    pin_cfg(GPIOA, 10u, PIN_IN);
    div = (board_pclk2() + 115200u / 2u) / 115200u;
    USART1_BRR = div;
    USART1_CR1 = (1u << 13) | (1u << 3) | (1u << 2)    /* UE, TE, RE */
               | (1u << 12) | (1u << 10)               /* 9 bits, even parity */
               | (1u << 5);                            /* interrupt on RXNE */
    NVIC_ISER1 = 1u << (37u - 32u);                    /* USART1 is IRQ 37 */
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
