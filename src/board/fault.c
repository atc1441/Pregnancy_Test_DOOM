/* Fault screen. The hook (res_crash) runs after the first lines and may add more. */
#include "board.h"
#include "hw.h"
#include "nor.h"
#include "platform.h"

static struct plat_fault cur;
static void (*hook)(void);
static int busy;
static int row;

void plat_fault_get(struct plat_fault *f) { *f = cur; }
void plat_fault_hook(void (*fn)(void)) { hook = fn; }

void plat_fault_line(const char *label, uint32_t value)
{
    char b[40];
    if (!lcd_is_up() || row > 200)
        return;
    plat_fmt(b, (int)sizeof b, "%s %08x", label ? label : "", (unsigned)value);
    board_text(4, row, 0xFFFFu, 0x0000u, 1, b);
    row += 12;
    rtt_puts(b);
    rtt_putc('\n');
}

__attribute__((noreturn)) static void show(void)
{
    if (busy)
        for (;;)
            iwdg_kick();
    busy = 1;
    __asm volatile("cpsid i");
    nor_recover();
    rtt_puts("fault ");
    rtt_puts(cur.msg ? cur.msg : "");
    rtt_putc('\n');
    row = 28;
    if (lcd_is_up()) {
        board_fill(0, 0, SCR_W, SCR_H, 0x0000u);
        board_text(4, 4, 0xFFFFu, 0xF800u, 2, "FAULT");
        if (cur.msg && cur.msg[0])
            board_text(4, 26, 0xFFE0u, 0x0000u, 1, cur.msg);
        plat_fault_line("pc", cur.pc);
        plat_fault_line("lr", cur.lr);
        plat_fault_line("cfsr", cur.cfsr);
        plat_fault_line("hfsr", cur.hfsr);
    }
    if (hook)
        hook();
    for (;;)
        iwdg_kick();
}

struct exc_frame {
    uint32_t r0, r1, r2, r3, r12, lr, pc, psr;
};

void fault_c(uint32_t *sp, uint32_t exc_lr)
{
    cur.exc = SCB_ICSR & 0x1FFu;
    cur.lr = exc_lr;
    cur.cfsr = SCB_CFSR;
    cur.hfsr = SCB_HFSR;
    cur.bfar = SCB_BFAR;
    cur.mmfar = SCB_MMFAR;
    cur.msg = "";
    if ((uintptr_t)sp >= SRAM_BASE && (uintptr_t)sp + 32u <= SRAM_BASE + SRAM_SIZE) {
        struct exc_frame *e = (struct exc_frame *)sp;
        cur.pc = e->pc;
        cur.lr = e->lr;
    } else {
        cur.pc = 0xFFFFFFFFu;
    }
    show();
}

__attribute__((naked)) void Fault_Handler(void)
{
    __asm volatile(
        "tst lr, #4\n"
        "ite eq\n"
        "mrseq r0, msp\n"
        "mrsne r0, psp\n"
        "mov r1, lr\n"
        "b fault_c\n");
}

__attribute__((noreturn)) void plat_panic(const char *msg)
{
    cur.exc = 0;
    cur.pc = 0;
    cur.lr = 0;
    cur.cfsr = SCB_CFSR;
    cur.hfsr = SCB_HFSR;
    cur.bfar = SCB_BFAR;
    cur.mmfar = SCB_MMFAR;
    cur.msg = msg ? msg : "";
    show();
}
