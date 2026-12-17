/* Board helpers that are not part of the Doom platform API. */
#pragma once
#include <stdint.h>

#define VIEW_X0 40
#define VIEW_X1 279
#define PANEL_W 240
#define PANEL_H 320
#define MBOX_ADDR 0x2000B000u

void board_beep(uint32_t hz, uint32_t ms);

/* SCREEN COORDINATES, measured on the glass: x 0..239 to the right, y 0..319
   downward, origin top left with the device held upright. Portrait.
   SCR_UI_H is the content area; below it sits the touch button grid, which is
   on screen in the menu, in the test and in Doom alike. */
#define SCR_W 240
#define SCR_H 320
#define SCR_UI_H 154
#define SCR_BAR_Y 154

void board_fill(int x, int y, int w, int h, uint16_t c);
void board_vgrad(int x, int y, int w, int h, uint16_t top, uint16_t bot);
void board_card(int x, int y, int w, int h, int r, uint16_t fill, uint16_t border);
/* scale 1..4 blows each font pixel up into a scale x scale block. Returns the
   x just past the string. board_text_w gives that width without drawing. */
int board_text(int x, int y, uint16_t fg, uint16_t bg, int scale, const char *s);
int board_text_c(int y, uint16_t fg, uint16_t bg, int scale, const char *s);
int board_text_w(int scale, const char *s);
/* The colour a vertical gradient really has in row y. From scale 2 up the
   font is blended with the background, so the caller has to know it --
   otherwise every glyph carries a halo in the wrong colour. */
uint16_t board_grad_at(int y, int y0, int h, uint16_t top, uint16_t bot);
/* Rounded rectangle with a vertical gradient and a border. */
void board_vcard(int x, int y, int w, int h, int r, uint16_t top, uint16_t bot,
                 uint16_t border);
/* Backlight in percent. 0 is off. Driven by PWM, see plat.c. */
void board_backlight(int pct);
/* The brightness that applies now: the one set, dimmed after idle time. */
void board_backlight_idle(void);

/* Start screen: board_boot_begin() draws it, board_boot_step() fills its bar
   (0..100). plat_init calls both while starting up. */
void board_boot_begin(void);
void board_boot_step(int pct);

/* The six touch buttons. One table, used both to draw them and to hit test a
   touch, so the two can no longer drift apart. */
#define KEY_PAD  0   /* D-pad arm, drawn with an arrow */
#define KEY_ROUND 1  /* round action button */
#define KEY_PILL 2   /* pill shaped button */
struct board_key {
    short x, y, w, h;
    unsigned char btn;
    unsigned char shape;
    unsigned char dir;   /* 0 up, 1 down, 2 left, 3 right (KEY_PAD only) */
    const char *name;
    uint16_t col;
};
extern const struct board_key board_keys[6];
void board_draw_bar(void);
void board_palette_gamma(void);
void board_key_flash(unsigned btn, int on);
/* The one button on the board, PA0: 1 while it is held. In the game it is
   folded into the touch zones as FIRE; the menu times it itself. */
int board_key_down(void);
/* Restart: on this device, leaving Doom means a restart. */
__attribute__((noreturn)) void board_restart(void);
/* Milliseconds since the last input (touch or button). */
void board_snd_enable(int on);
uint32_t board_idle_ms(void);
/* Powers off once the idle time that was set has run out. Called from the
   wait loops, not from SysTick: powering off talks to the panel and the
   flash. */
void board_idle_check(void);

/* ---- Board settings, on a flash page of their own (BOARD_PAGE) ---- */
#define BOARD_SET_VERSION 5
/* Older versions are migrated at startup instead of thrown away -- without
   that, one new byte would cost the touch calibration. Every version appends
   its fields at the end; the ones before stay byte for byte the same.
     3: no language and no brightness   4: no brightness */
#define BOARD_SET_V3_SIZE 30u
#define BOARD_SET_V4_SIZE 32u

typedef struct {
    /* Endpoints of the touch panel, raw from the ADC. The default comes from
       the stock firmware; calibration is done from the start screen. */
    uint16_t tx0, tx1, ty0, ty1;
    uint8_t touch_ok;      /* 1 = measured here, 0 = default */
    uint8_t opt_ok;        /* 1 = strip reader calibrated */
    uint8_t standby_min;   /* idle minutes until power-off, 0 = never */
    uint8_t snd_on;        /* sound on */
    /* Strip reader: the working point and the response of all seven channels
       on an empty head. board_opt_ratios measures against these later. */
    uint16_t opt_dac1;
    uint16_t opt_vref;
    int16_t opt_base[7];
    uint8_t lang;          /* 0 = German, 1 = English */
    uint8_t bl_pct;        /* backlight brightness in percent */
} board_set_t;

extern board_set_t board_set;

/* ---- Control over the test points (uartctl.c) ----
   One received byte, from the USART1 interrupt. The firmware answers memory
   and settings commands itself, so a bench without a debugger can still look
   inside. See docs/uart-control.md. */
void board_uart_rx(uint8_t c);

int board_set_load(void *dst, uint32_t size, uint16_t version);
int board_set_save(const void *src, uint32_t size, uint16_t version);
/* Hands board_set.t* over to the running touch path. */
void board_touch_apply(void);
/* The averaged raw pair of one press. 0 if nothing arrived. */
int board_touch_point(uint32_t *x, uint32_t *y, uint32_t timeout_ms);

/* ---- Echtzeituhr (rtc.c) ----
   Der Zaehler laeuft in Sekunden seit dem 1. Januar 2000, 00:00. */
typedef struct {
    uint16_t year;
    uint8_t mon, day, hour, min, sec, wday;   /* mon 1..12, wday 0 = Montag */
} dmc_time_t;

void board_rtc_init(void);
uint32_t board_rtc_get(void);
int board_rtc_set(uint32_t secs);
/* 1 when the clock was set by this firmware. Otherwise the counter holds
   some leftover value and is not shown as a time. */
int board_rtc_valid(void);
void board_rtc_civil(uint32_t secs, dmc_time_t *o);
uint32_t board_rtc_secs(const dmc_time_t *t);

/* Kept for the older callers; both are board_text/board_fill at scale 1. */
void board_user_fill(int x, int y, int w, int h, uint16_t c);
void board_user_text(int x, int y, uint16_t fg, uint16_t bg, const char *s);
extern int board_doom_keys;
void board_panel_fill(int x, int y, int w, int h, uint16_t c);
void board_panel_text(int x, int y, uint16_t fg, uint16_t bg, const char *s);
int board_blob_ok(void);
uint32_t board_jedec(void);
uint32_t board_blob_bytes(void);
void board_mbox_init(void);
/* Returns 1 when a finished load asked for a reboot. */
int board_mbox_poll(void);
void board_touch_raw(uint32_t *x, uint32_t *y);
/* Where the finger is in screen pixels, 0 when the glass is at rest. For
   screens whose buttons are their own hit boxes instead of the game's pad. */
int board_touch_xy(int *sx, int *sy);
uint32_t board_opt_pa6(void);
/* Working point of the strip reader: DAC1 on PA4, DAC2 on PA5. */
void board_dac1(uint16_t v);
void board_dac2(uint16_t v);
void board_opt_dac_sweep(void);
/* Response of all seven channels (5 zones, step channel, presence) at the
   given working point, measured with the drift taken out. It averages
   BOARD_OPT_PASSES passes and takes seconds; step, when given, is called
   after each with the count so far, so a screen can show how far along it
   is. */
#define BOARD_OPT_PASSES 6u
void board_opt_read(uint16_t dac1, int16_t out[7],
                    void (*step)(unsigned done, unsigned total));
/* Finds and returns the working point at which PA6 sits at a quarter of the
   internal reference while idle. */
uint16_t board_opt_find_dac1(uint16_t *pa6_out, uint16_t *vref_out);
void board_opt_ratios(const int16_t cal[7], const int16_t now[7], int *r012, int *r234);
uint32_t lcd_bus(void);
void nor_view_begin(void);
void nor_view_report(unsigned frame_ms, unsigned span_ms);
unsigned nor_inflate_bench(uint32_t block, unsigned n, int tables);
unsigned nor_spi_bench(uint32_t block, unsigned n, uint32_t bytes);
unsigned nor_miss_bench(uint32_t first, unsigned n);

/* Live optical head. present is PA7 over 640 on the presence pair.
   zone_* are PA6 with the phase high and low. Not a calibrated result. */
typedef struct {
    uint16_t pa6;
    uint16_t pa7;
    uint16_t zone_hi[5];
    uint16_t zone_lo[5];
    int present;
} board_opt_t;
/* Whether a stick is in the head, and nothing else. Cheap enough to ask once
   a second; board_opt_scan is the one that costs. */
int board_stick_present(void);
void board_opt_sweep(void);
void board_opt_scan(board_opt_t *o);
int lcd_is_up(void);
void lcd_sleep(void);
void at45_sleep(void);
void board_usart_init(void);
void rtt_putc(char c);
void rtt_puts(const char *s);
void rtt_printf(const char *f, ...) __attribute__((format(printf, 1, 2)));
