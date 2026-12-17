/* A way into the running firmware over the three test points, for benches
   with no debugger.

   The bootloader already lets a closed device be re-flashed through PA9/PA10
   (docs/uart-bootloader.md), but it can only erase, write and read flash: it
   is gone the moment the application starts, and it knows nothing about what
   the application is doing. Everything this project needed to look at while
   the game ran -- what the strip reader sees, whether a stick is in the head,
   what the settings hold -- came over SWD. That works on a bench with a
   J-Link and nowhere else.

   So the firmware answers for itself here, in the same frame format the
   bootloader speaks, with commands of its own numbered from 0x40 up. A host
   tool that can already build and parse those frames (src/tools/uartflash.py)
   needs no second parser, and no command can be mistaken for a bootloader
   command: the numbers do not overlap.

       68 L L 68 00 00 CMD data[L] CS 16      to the device
       68 L L 68 80 00 CMD data[L] CS 16      back

   CS is (dir + 0 + CMD + sum(data)) & 0xFF, as in the bootloader.

   Reading and writing memory is deliberately unguarded in one direction and
   guarded in the other: a read of any address is harmless and often the whole
   point (peripheral registers, the frame region, a global), while a write
   goes only to RAM and to the peripheral block. Flash is left to the
   bootloader, which erases properly; writing single words into programmed
   flash would only clear bits and leave a mess that looks like a bug
   somewhere else entirely.

   It all happens in the USART1 interrupt. A reply of 200 bytes takes about
   17 ms at 115200, which a frame of the game would notice -- so the longest
   answer is capped well below that, and nothing here runs while a level is
   being drawn unless somebody asks it to. */

#include <string.h>

#include "board.h"
#include "hw.h"
#include "platform.h"

/* The knock of the flasher: command 0 of the bootloader, which this firmware
   answers by restarting so that the bootloader's own window opens. Kept here
   with the rest of the protocol now that there is a protocol. */
static const uint8_t knock[9] = {0x68, 0, 0, 0x68, 0, 0, 0, 0, 0x16};

enum {
    UC_HELLO = 0x40,   /* -> signature, version, uptime, a word about the state */
    UC_READ  = 0x41,   /* addr(4) + len(1)        -> addr(4) + the bytes */
    UC_WRITE = 0x42,   /* addr(4) + bytes         -> addr(4) + how many landed */
    UC_SET_GET = 0x43, /* -> the whole board_set */
    UC_SET_PUT = 0x44, /* off(1) + bytes          -> off(1) + how many landed */
    UC_SET_SAVE = 0x45,/* -> 1 on success         (writes settings to flash) */
    UC_BOOT = 0x46,    /* -> nothing; restarts into the bootloader's window */
    UC_TIME = 0x47,    /* secs(4) or nothing -> secs(4), valid(1) */
};

#define UC_MAXDATA 72          /* the largest payload taken in */
#define UC_MAXREAD 120         /* the largest answered in one go */

static uint8_t uc_buf[UC_MAXDATA];
static uint8_t uc_n;           /* bytes of the frame gathered so far */
static uint8_t uc_len;         /* its L */
static uint8_t uc_cmd;
static uint8_t uc_state;
static uint8_t uc_knock;       /* how much of the knock has matched */

static void tx(uint8_t c)
{
    while (!(USART1_SR & (1u << 7)))
        ;
    USART1_DR = c;
}

static void reply(uint8_t cmd, const uint8_t *data, unsigned n)
{
    unsigned i, cs;
    tx(0x68); tx((uint8_t)n); tx((uint8_t)n); tx(0x68);
    tx(0x80); tx(0x00); tx(cmd);
    cs = 0x80u + cmd;
    for (i = 0; i < n; i++) {
        tx(data[i]);
        cs += data[i];
    }
    tx((uint8_t)cs);
    tx(0x16);
}

/* Readable: flash, SRAM, the peripheral block, the system area. Anything else
   would fault, and a fault from a diagnostic command is a poor trade. */
static int readable(uint32_t a, unsigned n)
{
    uint32_t e = a + n;
    if (e < a)
        return 0;
    if (a >= 0x08000000u && e <= 0x08080000u) return 1;   /* flash */
    if (a >= 0x20000000u && e <= 0x20010000u) return 1;   /* SRAM */
    if (a >= 0x40000000u && e <= 0x40030000u) return 1;   /* peripherals */
    if (a >= 0x60000000u && e <= 0x60100000u) return 1;   /* FSMC: the panel */
    if (a >= 0xE0000000u && e <= 0xE0100000u) return 1;   /* core registers */
    if (a >= 0x1FFFF000u && e <= 0x1FFFF810u) return 1;   /* system memory */
    return 0;
}

/* Writable: RAM and peripherals only. Flash belongs to the bootloader. */
static int writable(uint32_t a, unsigned n)
{
    uint32_t e = a + n;
    if (e < a)
        return 0;
    if (a >= 0x20000000u && e <= 0x20010000u) return 1;
    if (a >= 0x40000000u && e <= 0x40030000u) return 1;
    if (a >= 0x60000000u && e <= 0x60100000u) return 1;
    return 0;
}

static void do_cmd(void)
{
    uint8_t out[16];
    uint32_t addr;
    unsigned n;

    switch (uc_cmd) {
    case UC_HELLO: {
        /* "CBD" and a version, then the uptime, so a host can tell at once
           that it is talking to the game and not to the bootloader. */
        static const uint8_t sig[4] = {'C', 'B', 'D', 1};
        uint32_t ms = plat_ms();
        memcpy(out, sig, 4);
        memcpy(out + 4, &ms, 4);
        out[8] = (uint8_t)board_blob_ok();
        /* The buffered state, not board_stick_present(): that one lights the
           beam and waits 65 ms for it to settle, which inside an interrupt
           would stall everything including the game. */
        out[9] = (uint8_t)plat_stick_in();
        reply(UC_HELLO, out, 10);
        break;
    }
    case UC_READ:
        if (uc_len < 5)
            break;
        memcpy(&addr, uc_buf, 4);
        n = uc_buf[4];
        if (n > UC_MAXREAD)
            n = UC_MAXREAD;
        if (!readable(addr, n)) {
            reply(UC_READ, (const uint8_t *)"", 0);
            break;
        }
        /* The address goes back with the data so a host can match answer to
           question without keeping state. */
        tx(0x68); tx((uint8_t)(n + 4)); tx((uint8_t)(n + 4)); tx(0x68);
        tx(0x80); tx(0x00); tx(UC_READ);
        {
            unsigned cs = 0x80u + UC_READ, i;
            const uint8_t *p = (const uint8_t *)(uintptr_t)addr;
            for (i = 0; i < 4; i++) {
                uint8_t b = (uint8_t)(addr >> (8 * i));
                tx(b);
                cs += b;
            }
            for (i = 0; i < n; i++) {
                tx(p[i]);
                cs += p[i];
            }
            tx((uint8_t)cs);
            tx(0x16);
        }
        break;
    case UC_WRITE:
        if (uc_len < 5)
            break;
        memcpy(&addr, uc_buf, 4);
        n = (unsigned)uc_len - 4u;
        if (!writable(addr, n))
            n = 0;
        else
            memcpy((void *)(uintptr_t)addr, uc_buf + 4, n);
        memcpy(out, &addr, 4);
        out[4] = (uint8_t)n;
        reply(UC_WRITE, out, 5);
        break;
    case UC_SET_GET:
        reply(UC_SET_GET, (const uint8_t *)&board_set,
              sizeof board_set > UC_MAXREAD ? UC_MAXREAD : sizeof board_set);
        break;
    case UC_SET_PUT:
        if (uc_len < 2)
            break;
        n = (unsigned)uc_len - 1u;
        if (uc_buf[0] + n > sizeof board_set)
            n = 0;
        else
            memcpy((uint8_t *)&board_set + uc_buf[0], uc_buf + 1, n);
        out[0] = uc_buf[0];
        out[1] = (uint8_t)n;
        reply(UC_SET_PUT, out, 2);
        break;
    case UC_SET_SAVE:
        out[0] = (uint8_t)(board_set_save(&board_set, sizeof board_set,
                                          BOARD_SET_VERSION) == 0);
        reply(UC_SET_SAVE, out, 1);
        break;
    case UC_TIME: {
        /* With four bytes it sets the clock, without them it only reads it.
           Going through board_rtc_set rather than the registers matters: the
           RTC wants its backup domain unlocked, a configuration window
           entered and the write waited out, and getting that sequence wrong
           from outside leaves the clock stopped rather than wrong. */
        uint32_t secs;
        if (uc_len >= 4) {
            memcpy(&secs, uc_buf, 4);
            board_rtc_set(secs);
        }
        secs = board_rtc_get();
        memcpy(out, &secs, 4);
        out[4] = (uint8_t)board_rtc_valid();
        reply(UC_TIME, out, 5);
        break;
    }
    case UC_BOOT:
        reply(UC_BOOT, (const uint8_t *)"", 0);
        board_restart();
        break;
    default:
        break;
    }
}

/* One received byte through the frame state machine. Anything out of place
   throws it back to the start, exactly as the bootloader's parser does. */
void board_uart_rx(uint8_t c)
{
    /* The flasher's knock runs alongside: it is a bootloader frame, so the
       state machine below would reject it, and it has to restart the meter
       rather than be answered. */
    if (c == knock[uc_knock]) {
        if (++uc_knock >= sizeof knock)
            board_restart();
    } else {
        uc_knock = c == knock[0];
    }

    switch (uc_state) {
    case 0: uc_state = c == 0x68 ? 1u : 0u; break;
    case 1: uc_len = c; uc_state = 2; break;
    case 2: uc_state = c == uc_len ? 3u : 0u; break;
    case 3: uc_state = c == 0x68 ? 4u : 0u; break;
    case 4: uc_state = c == 0x00 ? 5u : 0u; break;   /* direction: to us */
    case 5: uc_state = c == 0x00 ? 6u : 0u; break;
    case 6:
        uc_cmd = c;
        uc_n = 0;
        /* Only our own numbers; a bootloader frame is not ours to answer. */
        uc_state = (c >= UC_HELLO && c <= UC_TIME && uc_len <= UC_MAXDATA)
                 ? (uc_len ? 7u : 8u) : 0u;
        break;
    case 7:
        uc_buf[uc_n++] = c;
        if (uc_n >= uc_len)
            uc_state = 8;
        break;
    case 8: {
        unsigned cs = uc_cmd, i;
        for (i = 0; i < uc_len; i++)
            cs += uc_buf[i];
        uc_state = (uint8_t)(c == (uint8_t)cs) * 9u;
        break;
    }
    case 9:
        if (c == 0x16)
            do_cmd();
        uc_state = 0;
        break;
    default:
        uc_state = 0;
        break;
    }
}
