/* SSD1289 on FSMC bank 1, NE1.

   SCREEN COORDINATES: x 0..239 to the right, y 0..319 downward, origin top
   left with the device held upright. The glass is PORTRAIT, 240 x 320.

   The previous version of this file drew into a 320x240 landscape frame. That
   frame was turned 90 degrees against the glass, so everything on the device
   lay on its side, and a glyph bug on top of that went unnoticed for a while
   because text was being checked against the rotated frame.

   Both mappings below are measured on this device, not taken from a datasheet:

   1. A marker was drawn straight into GRAM over SWD and looked at. The old
      frame's +x ran DOWN the glass and its +y ran LEFT. With screen x,y as
      defined above that gives

          panel_m = 239 - x      (R44 and R4F work in this mirrored axis)
          panel_g = y            (R45, R46, R4E)

   2. Sixteen distinct values were streamed into one 4x4 window and then read
      back pixel by pixel through 1x1 windows, which have no ordering to get
      wrong. Result: m is the FAST axis, and both axes count UP from the
      window's low edge, whatever R4F and R4E are set to.

   So a filled rectangle streams rows top to bottom and, inside a row, right to
   left -- while a one pixel wide vertical run streams plain top to bottom.
   That is why every primitive here is built out of vertical runs: the natural
   order is then also the correct one, and there is no reversal left to get
   backwards. */
#include <string.h>

#include "board.h"
#include "font_ui.h"
#include "hw.h"
#include "lcd.h"
#include "platform.h"

uint16_t pump_lut[256];
volatile struct pump_stats pump_stats;

int board_doom_keys;

static int lcd_up;
static int prof;
static uint32_t bus_timing;
static uint32_t frame_stamp, frame_log;

int lcd_is_up(void) { return lcd_up; }
int lcd_profile(void) { return prof; }
int lcd_flipped(void) { return 0; }
void lcd_flip(int flip) { (void)flip; }
void lcd_backlight(int on) { (void)on; }
uint32_t lcd_bus(void) { return bus_timing; }

static void wr(uint16_t reg, uint16_t val)
{
    LCD_CMD = reg;
    LCD_RAM = val;
}

static void bus_init(void)
{
    static const uint8_t pd[] = {0, 1, 4, 5, 7, 8, 9, 10, 11, 14, 15};
    unsigned i;
    RCC_AHBENR |= 1u << 8;
    RCC_APB2ENR |= (1u << 5) | (1u << 6);
    for (i = 0; i < sizeof pd; i++)
        pin_cfg(GPIOD, pd[i], PIN_AF_50);
    for (i = 7; i <= 15; i++)
        pin_cfg(GPIOE, i, PIN_AF_50);
    pin_cfg(GPIOD, 6u, PIN_PP_50);
    pin_set(GPIOD, 6u, 0);
    plat_delay_ms(20);
    pin_set(GPIOD, 6u, 1);
    plat_delay_ms(120);
    /* Known-good at 64 MHz. bus_speed() tries faster values after the panel is up. */
    FSMC_BTR1 = 0x00000F0Fu;
    FSMC_BWTR1 = 0x00000F0Fu;
    FSMC_BCR1 = 0x5011u;
    bus_timing = 0x00000F0Fu;
}

static void panel_on(void)
{
    /* Register list from the stock firmware (ssd1289 init at 0x080225C2).
       The generic 0xA8A4 / 0x2B00 / R0B=0 set drives only the first gate
       lines, so the rest of this glass stays white. Do not retune R01, R11 or
       the gamma block R30..R3B: 0x70EF and 0x733F both left the glass blank,
       and the menu colours are right as they are. */
    static const uint16_t seq[] = {
        0x0028, 0x0006,
        0x0000, 0x0001,
        0x0010, 0x0000,
        0x0007, 0x0033,
        0x0011, 0x6838,
        0x0002, 0x0600,
        0x0003, 0x6234,
        0x0001, 0x72EF,
        0x000F, 0x0000,
        0x0025, 0xE000,
        0x000B, 0x5208,
        0x000C, 0x0003,
        0x000D, 0x000A,
        0x000E, 0x0300,
        0x001E, 0x00B7,
        0x0044, 0xEF00,
        0x0045, 0x0000,
        0x0046, 0x013F,
        0x0030, 0x0000,
        0x0031, 0x0504,
        0x0032, 0x0104,
        0x0033, 0x0305,
        0x0034, 0x0505,
        0x0035, 0x0401,
        0x0036, 0x0303,
        0x0037, 0x0300,
        0x003A, 0x1200,
        0x003B, 0x0800,
    };
    unsigned i;
    plat_delay_ms(20);
    for (i = 0; i < sizeof seq / sizeof seq[0]; i += 2)
        wr(seq[i], seq[i + 1]);
}

void lcd_sleep(void)
{
    if (!lcd_up)
        return;
    wr(0x0007, 0x0000);
    wr(0x0010, 0x0001);
}

/* ---------------------------------------------------------------- geometry */

/* Window in screen coordinates. R4F and R4E get the LOW edge of each axis,
   which is where the counter starts -- see the measurement note at the top. */
static void scr_window(int x, int y, int w, int h)
{
    int m0 = (SCR_W - 1) - (x + w - 1);
    int m1 = (SCR_W - 1) - x;
    wr(0x0044, (uint16_t)(m0 | (m1 << 8)));
    wr(0x0045, (uint16_t)y);
    wr(0x0046, (uint16_t)(y + h - 1));
    wr(0x004E, (uint16_t)y);
    wr(0x004F, (uint16_t)m0);
    LCD_CMD = 0x0022;
}

static int clip(int *p, int *n, int lim)
{
    if (*p < 0) {
        *n += *p;
        *p = 0;
    }
    if (*p + *n > lim)
        *n = lim - *p;
    return *n > 0;
}

void board_fill(int x, int y, int w, int h, uint16_t c)
{
    long n;
    if (!lcd_up || w <= 0 || h <= 0)
        return;
    if (!clip(&x, &w, SCR_W) || !clip(&y, &h, SCR_H))
        return;
    scr_window(x, y, w, h);
    for (n = (long)w * h; n > 0; n--)
        LCD_RAM = c;
}

/* One pixel wide, n tall, px[0] at the top. The window is a single m column,
   so only the g counter moves and top-first is the order the panel wants. */
static void scr_vrun(int x, int y, const uint16_t *px, int n)
{
    int i;
    if (!lcd_up || x < 0 || x >= SCR_W || n <= 0)
        return;
    if (y < 0) {
        px -= y;
        n += y;
        y = 0;
    }
    if (y + n > SCR_H)
        n = SCR_H - y;
    if (n <= 0)
        return;
    scr_window(x, y, 1, n);
    /* Two pixels a store where the source is word aligned. The panel write
       itself is only about four cycles; what this halves is the loop. */
    if (!((uintptr_t)px & 3u)) {
        const uint32_t *q = (const uint32_t *)(const void *)px;
        for (i = n >> 1; i; i--)
            LCD_RAM32 = *q++;
        if (n & 1)
            LCD_RAM = px[n - 1];
        return;
    }
    for (i = 0; i < n; i++)
        LCD_RAM = px[i];
}

static int clampi(int v, int hi)
{
    if (v < 0)
        return 0;
    return v > hi ? hi : v;
}

static uint16_t scr_rgb(int r, int g, int b)
{
    return (uint16_t)((clampi(r, 31) << 11) | (clampi(g, 63) << 5) | clampi(b, 31));
}

static uint16_t mix(uint16_t a, uint16_t b, int num, int den)
{
    int ar = (a >> 11) & 31, ag = (a >> 5) & 63, ab = a & 31;
    int br = (b >> 11) & 31, bg = (b >> 5) & 63, bb = b & 31;
    if (den <= 0)
        den = 1;
    return scr_rgb(ar + (br - ar) * num / den,
                  ag + (bg - ag) * num / den,
                  ab + (bb - ab) * num / den);
}

void board_vgrad(int x, int y, int w, int h, uint16_t top, uint16_t bot)
{
    int i;
    for (i = 0; i < h; i++)
        board_fill(x, y + i, w, 1, mix(top, bot, i, h - 1));
}

static int isqrt_(int v)
{
    int s = 0;
    while ((s + 1) * (s + 1) <= v)
        s++;
    return s;
}

static void round_fill(int x, int y, int w, int h, int r, uint16_t c)
{
    int i;
    if (r < 0) r = 0;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    for (i = 0; i < h; i++) {
        int dy = (i < r) ? (r - 1 - i) : (i >= h - r ? i - (h - r) : -1);
        int d = (dy < 0) ? 0 : r - isqrt_(r * r - dy * dy);
        board_fill(x + d, y + i, w - 2 * d, 1, c);
    }
}

/* Rounded panel with a one pixel border: the border shape first, the fill
   shape one pixel inside it. */
static void round_grad(int x, int y, int w, int h, int r, uint16_t top, uint16_t bot);

/* Rounded rectangle with a vertical gradient -- the same outline as
   board_card, but every row gets its own colour. An area in a single colour
   looks pasted on, and laying a rectangle over a rounded card just to get a
   gradient eats the corners. */
void board_vcard(int x, int y, int w, int h, int r, uint16_t top, uint16_t bot,
                 uint16_t border)
{
    round_fill(x, y, w, h, r, border);
    round_grad(x + 1, y + 1, w - 2, h - 2, r - 1, top, bot);
}

void board_card(int x, int y, int w, int h, int r, uint16_t fill, uint16_t border)
{
    round_fill(x, y, w, h, r, border);
    round_fill(x + 1, y + 1, w - 2, h - 2, r - 1, fill);
}

/* -------------------------------------------------------------------- text */

/* Two fonts. Up to scale 1 the old 8x8 bitmap: at its own size it is sharp
   and meant to look that way. From scale 2 up the antialiased one from
   font_ui.c -- scaled up, the bitmap was only a scaled-up pixel grid, and
   that is exactly what looked cheap.

   The new font carries four bits of coverage per pixel and is blended with
   the background, so `bg` has to be right: on a gradient, board_grad_at() is
   the colour that really lies there. Anything else gives every glyph a halo
   in the wrong colour.

   The baseline is at y + FONT_UI_CAP, so a capital 'H' sits on exactly the
   same rows as before (7 pixels times scale 2). No row of the interface has
   to move because of it. */

uint16_t board_grad_at(int y, int y0, int h, uint16_t top, uint16_t bot)
{
    int i = y - y0;
    if (h < 2)
        return top;
    if (i < 0)
        i = 0;
    if (i > h - 1)
        i = h - 1;
    return mix(top, bot, i, h - 1);
}

static unsigned ui_at(const ui_face_t *f, const ui_glyph_t *g, int x, int y)
{
    unsigned b;
    if (x < 0 || y < 0 || x >= g->w || y >= g->h)
        return 0;
    b = f->bits[g->off + (unsigned)y * (((unsigned)g->w + 1u) >> 1)
                + ((unsigned)x >> 1)];
    return (x & 1) ? (b & 15u) : (b >> 4);
}

/* Coverage at a point in 8.8 source coordinates, bilinear. At scale 2
   (num == den) this collapses into a plain lookup. */
static unsigned ui_samp(const ui_face_t *f, const ui_glyph_t *g, int fx, int fy)
{
    int x0 = fx >> 8, y0 = fy >> 8;
    unsigned ax = (unsigned)(fx & 255), ay = (unsigned)(fy & 255);
    unsigned t = ui_at(f, g, x0, y0) * (256u - ax) + ui_at(f, g, x0 + 1, y0) * ax;
    unsigned b = ui_at(f, g, x0, y0 + 1) * (256u - ax)
               + ui_at(f, g, x0 + 1, y0 + 1) * ax;
    return (t * (256u - ay) + b * ay) >> 16;
}

static int text_ui(const ui_face_t *f, int x, int y, uint16_t fg, uint16_t bg,
                   int num, int den, const char *s)
{
    int ybase = y + f->cap * num / den;
    for (; *s; s++) {
        unsigned ch = (unsigned char)*s;
        const ui_glyph_t *g;
        int gw, gh, gx0, gy0, cx;
        if (ch < FONT_UI_FIRST || ch > FONT_UI_LAST)
            ch = '?';
        g = &f->g[ch - FONT_UI_FIRST];
        if (x + g->adv * num / den > SCR_W)
            break;
        gw = (g->w * num + den - 1) / den;
        gh = (g->h * num + den - 1) / den;
        gx0 = x + g->ox * num / den;
        gy0 = ybase + g->oy * num / den;
        for (cx = 0; cx < gw; cx++) {
            uint16_t col[64];
            int cy, n = gh > 64 ? 64 : gh;
            for (cy = 0; cy < n; cy++) {
                unsigned a;
                if (num == den) {
                    a = ui_at(f, g, cx, cy);
                } else {
                    int fx = ((cx * 2 + 1) * den * 128) / num - 128;
                    int fy = ((cy * 2 + 1) * den * 128) / num - 128;
                    a = ui_samp(f, g, fx, fy);
                }
                /* 15 should be the foreground colour outright, not 15/16. */
                col[cy] = a ? mix(bg, fg, (int)(a + (a >> 3)), 16) : bg;
            }
            scr_vrun(gx0 + cx, gy0, col, n);
        }
        x += g->adv * num / den;
    }
    return x;
}

/* The interface scales:
     1  the old 8x8 bitmap -- equally wide cells, for columns of digits and
        for everything Doom draws itself
     5  the small antialiased size (cap height 10), the font most used on the
        device
     2  the big size (14), exactly as tall as 8x8 at scale 2 used to be
     3  derselbe, anderthalbfach;  4  doppelt
   5 sits outside the sequence because 1 was taken and the number would
   jede vorhandene Zeile haette umschreiben muessen. */
static const ui_face_t *ui_ratio(int scale, int *num, int *den)
{
    if (scale == 5) {
        *num = *den = 1;
        return &font_ui_small;
    }
    *num = scale >= 4 ? 2 : (scale == 3 ? 3 : 1);
    *den = scale == 3 ? 2 : 1;
    return &font_ui_big;
}


/* Rebuilt from scratch. It walks one glyph COLUMN at a time and hands that
   column to scr_vrun, so font row 0 is the top row because of how the panel
   streams, not because of a correction bolted on afterwards. The bit order is
   the font's own meaning and stays: bit 7 is the leftmost pixel. */
int board_text(int x, int y, uint16_t fg, uint16_t bg, int scale, const char *s)
{
    extern const uint8_t font8x8[95][8];
    uint16_t col[8 * 4];
    if (!s || scale < 1)
        return x;
    if (scale > 5)
        scale = 4;
    if (scale >= 2) {
        int num, den;
        const ui_face_t *f = ui_ratio(scale, &num, &den);
        return text_ui(f, x, y, fg, bg, num, den, s);
    }
    for (; *s; s++) {
        unsigned ch = (unsigned char)*s;
        const uint8_t *g = font8x8[(ch < 32u || ch > 126u ? '?' : ch) - 32u];
        int gx;
        if (x + 8 * scale > SCR_W)
            break;
        for (gx = 0; gx < 8; gx++) {
            uint8_t m = (uint8_t)(0x80u >> gx);
            int gy, r, n = 0;
            for (gy = 0; gy < 8; gy++) {
                uint16_t c = (g[gy] & m) ? fg : bg;
                for (r = 0; r < scale; r++)
                    col[n++] = c;
            }
            for (r = 0; r < scale; r++)
                scr_vrun(x + gx * scale + r, y, col, n);
        }
        x += 8 * scale;
    }
    return x;
}

int board_text_w(int scale, const char *s)
{
    int n = 0;
    if (scale < 1) scale = 1;
    if (scale > 5) scale = 4;
    if (scale >= 2) {
        int num, den, w = 0;
        const ui_face_t *f = ui_ratio(scale, &num, &den);
        for (; s && *s; s++) {
            unsigned ch = (unsigned char)*s;
            if (ch < FONT_UI_FIRST || ch > FONT_UI_LAST)
                ch = '?';
            w += f->g[ch - FONT_UI_FIRST].adv * num / den;
        }
        return w;
    }
    while (s && s[n])
        n++;
    return n * 8 * scale;
}

int board_text_c(int y, uint16_t fg, uint16_t bg, int scale, const char *s)
{
    int w = board_text_w(scale, s);
    return board_text(w >= SCR_W ? 0 : (SCR_W - w) / 2, y, fg, bg, scale, s);
}

void board_user_fill(int x, int y, int w, int h, uint16_t c) { board_fill(x, y, w, h, c); }
void board_panel_fill(int x, int y, int w, int h, uint16_t c) { board_fill(x, y, w, h, c); }
void board_user_text(int x, int y, uint16_t fg, uint16_t bg, const char *s)
{
    board_text(x, y, fg, bg, 1, s);
}
void board_panel_text(int x, int y, uint16_t fg, uint16_t bg, const char *s)
{
    board_text(x, y, fg, bg, 1, s);
}

/* -------------------------------------------------------------- button bar */

/* Two columns by three rows under the content area. Thumb sized: 114 x 52.
   plat.c hit tests against this very table, so drawing and touch cannot drift
   apart the way the old six-cell strip and zone_of() could. */
/* Handheld layout: a D-pad on the left, a big round FIRE on the right, MENU as
   a pill underneath. Up is forward, so the mapping needs no labels on the pad.
   plat.c hit tests against this very table, so drawing and touch cannot drift
   apart the way the old six-cell strip and zone_of() could. */
/* The D-pad out of one measure: an arm is ARM wide and tall, so the pad is
   3*ARM square. The arms were 36 px, smaller than the fingertip meant to hit
   them -- 42 px is about 11 mm on this glass. Everything else follows from
   it, including the fillers in board_draw_bar: changing one number is
   enough. */
#define ARM   42
#define PADX  4
#define PADY  172

const struct board_key board_keys[6] = {
    {PADX + ARM, PADY,           ARM, ARM, BTN_VA,    KEY_PAD,   0, "FWD",  0x2186u},
    {PADX,       PADY + ARM,     ARM, ARM, BTN_MODE,  KEY_PAD,   2, "LEFT", 0x2186u},
    {PADX + 2 * ARM, PADY + ARM, ARM, ARM, BTN_SAVE,  KEY_PAD,   3, "RGHT", 0x2186u},
    {PADX + ARM, PADY + 2 * ARM, ARM, ARM, BTN_HOLD,  KEY_PAD,   1, "BACK", 0x2186u},
    {140, 176, 84, 84, BTN_LIGHT, KEY_ROUND, 0, "FIRE", 0xA000u},
    {140, 282, 84, 32, BTN_POWER, KEY_PILL,  0, "MENU", 0x3186u},
};

/* Rounded rectangle with a vertical gradient: the same outline as
   round_fill, but every row gets its own colour. The buttons live on it -- an
   area in one colour looks pasted on, while a gradient from light at the top
   to dark at the bottom looks like a body with light falling on it. */
static void round_grad(int x, int y, int w, int h, int r, uint16_t top, uint16_t bot)
{
    int i;
    if (r < 0)
        r = 0;
    if (r > w / 2)
        r = w / 2;
    if (r > h / 2)
        r = h / 2;
    for (i = 0; i < h; i++) {
        int dy = (i < r) ? (r - 1 - i) : (i >= h - r ? i - (h - r) : -1);
        int d = (dy < 0) ? 0 : r - isqrt_(r * r - dy * dy);
        board_fill(x + d, y + i, w - 2 * d, 1, mix(top, bot, i, h - 1));
    }
}

/* Filled triangle, apex pointing dir. Built from one pixel rows so it needs no
   buffer and clips through board_fill like everything else. */
static void arrow(int cx, int cy, int s, int dir, uint16_t c)
{
    int i;
    for (i = 0; i < s; i++) {
        if (dir == 0)
            board_fill(cx - i, cy + i - s / 2, 2 * i + 1, 1, c);
        else if (dir == 1)
            board_fill(cx - i, cy + s / 2 - i, 2 * i + 1, 1, c);
        else if (dir == 2)
            board_fill(cx + i - s / 2, cy - i, 1, 2 * i + 1, c);
        else
            board_fill(cx + s / 2 - i, cy - i, 1, 2 * i + 1, c);
    }
}

/* So that the four arms and the hub make up *one* gradient and not four,
   every arm takes only its own slice out of the pad's span. Otherwise you see
   at every joint where a gradient starts again. */
#define CROSS_Y0 PADY
#define CROSS_H  (3 * ARM)
#define CROSS_C  0x2186u

static uint16_t cross_shade(int y)
{
    int i = y - CROSS_Y0;
    if (i < 0)
        i = 0;
    if (i > CROSS_H - 1)
        i = CROSS_H - 1;
    return mix(mix(CROSS_C, 0xFFFFu, 11, 32), mix(CROSS_C, 0x0000u, 13, 32),
               i, CROSS_H - 1);
}

/* One button: shadow underneath, border, body with a gradient, highlight on
   top. The order is that of a button seen from the front -- whatever lies
   further down is drawn first. */
static void draw_key(const struct board_key *k, uint16_t c)
{
    int cx = k->x + k->w / 2, cy = k->y + k->h / 2;
    uint16_t hi = mix(c, 0xFFFFu, 11, 32);     /* Koerper oben */
    uint16_t lo = mix(c, 0x0000u, 13, 32);     /* Koerper unten */
    uint16_t rim = mix(c, 0xFFFFu, 20, 32);    /* the border catches the light */
    uint16_t sh = 0x1082u;                     /* shadow on the bar */
    if (k->shape == KEY_ROUND) {
        int r = k->w / 2, i;
        round_fill(k->x + 1, k->y + 3, k->w, k->h, r, sh);
        round_fill(k->x, k->y, k->w, k->h, r, rim);
        round_grad(k->x + 3, k->y + 3, k->w - 6, k->h - 6, (k->w - 6) / 2, hi, lo);
        /* The highlight has to follow the circle. As a plain rectangle it
           stuck out past the edge at the top left -- on a round button. */
        for (i = 0; i < 14; i++) {
            int row = 7 + i;
            int dy = (r - 1) - row;
            int d = r - isqrt_(r * r - dy * dy) + 5;
            board_fill(k->x + d, k->y + row, k->w - 2 * d, 1,
                       mix(hi, 0xFFFFu, 11 - (i * 9) / 14, 32));
        }
        /* Text with a shadow under it: on a gradient, white text does not
           carry otherwise. */
        board_text(cx - board_text_w(2, k->name) / 2 + 1, cy - 7, lo, lo, 2, k->name);
        board_text(cx - board_text_w(2, k->name) / 2, cy - 8, 0xFFFFu, hi, 2, k->name);
    } else if (k->shape == KEY_PILL) {
        round_fill(k->x + 1, k->y + 2, k->w, k->h, k->h / 2, sh);
        round_fill(k->x, k->y, k->w, k->h, k->h / 2, rim);
        round_grad(k->x + 1, k->y + 1, k->w - 2, k->h - 2, (k->h - 2) / 2, hi, lo);
        board_text(cx - board_text_w(1, k->name) / 2, cy - 4, 0xDEFBu, mix(hi, lo, 1, 2),
                   1, k->name);
    } else {
        /* The arms of the pad get no border and no shadow of their own: they
           are not four tiles on a plate but four sides of one body. Only the
           gradient and the arrow. With a border it looked like four bright
           tiles on a dark cross, busier than the old version. */
        if (c == k->col) {
            hi = cross_shade(k->y);
            lo = cross_shade(k->y + k->h - 1);
        }
        round_grad(k->x + 1, k->y + 1, k->w - 2, k->h - 2, 6, hi, lo);
        /* The arrow grows with the arm, or a small arrow sits lost on a big
           button. */
        arrow(cx + 1, cy + 1, ARM / 3, k->dir, mix(lo, 0x0000u, 16, 32));
        arrow(cx, cy, ARM / 3, k->dir, 0xF79Eu);
    }
}

/* The panel's own gradient, named rather than written twice: board_draw_bar
   lays it down and anything that has to match it reads the same numbers. */
#define GRAD_Y (SCR_BAR_Y - 2)
#define GRAD_H (SCR_H - (SCR_BAR_Y - 2))
#define GRAD_TOP 0x18E3u
#define GRAD_BOT 0x0000u


void board_draw_bar(void)
{
    int i;
    /* The bar itself: a gradient instead of black, or the buttons float on a
       surface with no depth. */
    board_vgrad(0, GRAD_Y, SCR_W, GRAD_H, GRAD_TOP, GRAD_BOT);
    board_fill(0, SCR_BAR_Y - 4, SCR_W, 2, 0xFD20u);
    board_fill(0, SCR_BAR_Y - 2, SCR_W, 1, 0x4208u);
    /* The pad is one body: shadow, border, and inside it the four arms,
       which bring their own gradient. The hub in the middle gets the same
       gradient so the cross reads as continuous. */
    round_fill(PADX + ARM + 2, PADY + 2, ARM - 2, 3 * ARM, 9, 0x0841u);
    round_fill(PADX + 2, PADY + ARM + 2, 3 * ARM - 2, ARM - 2, 9, 0x0841u);
    round_fill(PADX + ARM + 1, PADY, ARM - 2, 3 * ARM, 9, 0x4A69u);
    round_fill(PADX + 1, PADY + ARM + 1, 3 * ARM - 2, ARM - 2, 9, 0x4A69u);
    round_grad(PADX + ARM + 1, PADY + ARM + 1, ARM - 2, ARM - 2, 2,
               cross_shade(PADY + ARM + 1), cross_shade(PADY + 2 * ARM - 2));
    for (i = 0; i < 6; i++)
        draw_key(&board_keys[i], board_keys[i].col);
}

/* Lights a key up while it is held. The shell calls this around its beep, so a
   tap is visible as well as audible. */
void board_key_flash(unsigned btn, int on)
{
    int i;
    if (!on) {
        /* Going back means redrawing the bar. Since the pad's arms lost their
           own borders, a single button can no longer be restored on its
           own -- it sits inside the pad's gradient. */
        board_draw_bar();
        return;
    }
    for (i = 0; i < 6; i++)
        if (board_keys[i].btn == btn) {
            draw_key(&board_keys[i], mix(board_keys[i].col, 0xFFFFu, 18, 32));
            return;
        }
}

/* ------------------------------------------------------------ bring-up */

/* 32 pixels written and read back. The first GRAM read is a dummy. */
static int burst_ok(uint16_t c)
{
    uint16_t d;
    int i;
    scr_window(0, 0, 32, 1);
    for (i = 0; i < 32; i++)
        LCD_RAM = c;
    scr_window(0, 0, 1, 1);
    d = LCD_RAM;
    d = LCD_RAM;
    return d == c;
}

static void bus_speed(void)
{
    static const uint32_t tryv[] = {
        /* Two faster candidates first: no address cycle, one or two data
           cycles. The burst test below checks every choice, so a setting that
           is too fast fails on its own. */
        0x00000100u, 0x00000200u,
        0x00000201u, 0x00000301u, 0x00000402u, 0x00000603u, 0x00000A05u, 0x00000F0Fu
    };
    unsigned i;
    for (i = 0; i < sizeof tryv / sizeof tryv[0]; i++) {
        FSMC_BTR1 = tryv[i];
        FSMC_BWTR1 = tryv[i];
        if (burst_ok(0xF800u) && burst_ok(0x07E0u)) {
            bus_timing = tryv[i];
            rtt_printf("fsmc %08x\n", (unsigned)tryv[i]);
            return;
        }
    }
    FSMC_BTR1 = 0x00000F0Fu;
    FSMC_BWTR1 = 0x00000F0Fu;
    bus_timing = 0x00000F0Fu;
    rtt_puts("fsmc slow\n");
}

void lcd_init(int profile)
{
    uint16_t id;
    prof = profile;
    bus_init();
    panel_on();
    lcd_up = 1;
    bus_speed();
    LCD_CMD = 0x0000;
    id = LCD_RAM;
    id = LCD_RAM;
    rtt_printf("lcd up id %04x %dx%d\n", id, SCR_W, SCR_H);
    board_fill(0, 0, SCR_W, SCR_H, 0x0000u);
}

void lcd_recover(void)
{
    pin_set(GPIOD, 6u, 1);
}

/* ------------------------------------------------- engine view -> screen */

/* Doom renders 320x200. It gets the top 240x150 of the glass, which is the
   same 1.6 aspect, so the scale is a plain 3/4 on both axes and nothing is
   stretched. Everything below SCR_BAR_Y belongs to the buttons. */
#define EV_W 320
#define EV_H 200
#define VIEW_W 240
#define VIEW_H 150
#define SXOF(ex) (((ex) * 3) >> 2)
#define SYOF(ey) (((ey) * 3) >> 2)

/* The core has only tens of bytes of slack under the frame, so this is sized
   to the tallest run that is ever emitted: one Doom view column. Text columns
   are at most 8 * 4 and build their own buffer on the stack. */
static uint16_t colbuf[VIEW_H];

/* Doom's palette is the VGA curve. The panel gamma is already right for the
   menu's own colours, so only indexed Doom pixels are darkened (gamma 1.8). */
static const uint8_t gamma5[32] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 5, 6, 6, 7, 8,
    9, 10, 11, 12, 13, 14, 15, 17, 18, 19, 20, 22, 23, 25, 26, 28,
};
static const uint8_t gamma6[64] = {
    0, 0, 0, 0, 0, 1, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5,
    6, 7, 7, 8, 9, 9, 10, 11, 12, 12, 13, 14, 15, 16, 17, 18,
    19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34,
    36, 37, 38, 39, 40, 42, 43, 44, 45, 47, 48, 49, 51, 52, 53, 55,
};

/* Applied once per palette change, in board_palette_gamma(), not per pixel.
   Per pixel it was three table lookups and shifts on every one of the 36000
   pixels a view writes -- measured as a third of the 33 ms the blit took. */
static uint16_t doom_rgb(uint16_t c)
{
    unsigned r = gamma5[(c >> 11) & 31u];
    unsigned g = gamma6[(c >> 5) & 63u];
    unsigned b = gamma5[c & 31u];
    return (uint16_t)((r << 11) | (g << 5) | b);
}

/* lcd_begin/lcd_push is the engine's generic path (its own text goes through
   it). Engine coordinates in, Doom window out, same 3/4 as the view. */
static int open_, cur_x, cur_y, ob_x0, ob_y0, ob_x1, ob_y1;
static int acc_n, acc_sx, acc_sy, acc_prev, acc_last_sx;

static void acc_flush(void)
{
    if (acc_n > 0)
        scr_vrun(acc_sx, acc_sy, colbuf, acc_n);
    acc_n = 0;
    acc_prev = -1;
}

void lcd_begin(int x0, int y0, int x1, int y1)
{
    acc_flush();
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= EV_W) x1 = EV_W - 1;
    if (y1 >= EV_H) y1 = EV_H - 1;
    ob_x0 = x0; ob_y0 = y0; ob_x1 = x1; ob_y1 = y1;
    cur_x = x0; cur_y = y0;
    open_ = x1 >= x0 && y1 >= y0;
    acc_n = 0;
    acc_prev = -1;
    acc_last_sx = -1;
}

void lcd_push(uint16_t c)
{
    if (!open_)
        return;
    {
        int sy = SYOF(cur_y);
        if (sy != acc_prev) {              /* 3/4 drops every fourth row */
            if (acc_n == 0) {
                acc_sx = SXOF(cur_x);
                acc_sy = sy;
            }
            if (acc_n < VIEW_H)
                colbuf[acc_n++] = c;
            acc_prev = sy;
        }
    }
    if (++cur_y > ob_y1) {
        int sx = SXOF(cur_x);
        cur_y = ob_y0;
        if (sx != acc_last_sx) {           /* and every fourth column */
            acc_last_sx = sx;
            acc_flush();
        } else {
            acc_n = 0;
            acc_prev = -1;
        }
        if (++cur_x > ob_x1)
            open_ = 0;
    }
}

void lcd_push_n(const uint16_t *px, uint32_t n)
{
    while (n--)
        lcd_push(*px++);
}

void lcd_end(void)
{
    acc_flush();
    open_ = 0;
}

void lcd_fill(int x0, int y0, int x1, int y1, uint16_t c)
{
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= EV_W) x1 = EV_W - 1;
    if (y1 >= EV_H) y1 = EV_H - 1;
    if (x1 < x0 || y1 < y0)
        return;
    acc_flush();
    open_ = 0;
    board_fill(SXOF(x0), SYOF(y0),
               SXOF(x1) - SXOF(x0) + 1, SYOF(y1) - SYOF(y0) + 1, c);
}

/* ------------------------------------------------------------- Doom pump */

static int pump_on, pump_x, pump_x1, pump_y0, pump_y1, pump_h, pump_dbl;
static int last_sx;
/* Column mapping of the window being pumped. The 3D view is 320 engine
   columns wide and the glass is 240, so SXOF throws away every fourth one --
   fine for a wall, ruinous for an 8 px font, which loses two columns of every
   character. A window that is narrow enough to fit the glass outright does
   not need that: it goes across one to one, shifted so that the engine's
   centre line lands on the glass's. The menus are such windows, the view is
   not, so the game keeps exactly the rendering it had. */
static int pump_raw, pump_raw_req, pump_zoom = 1, pump_xo, pump_yo;

/* A screen asks for this over its whole box, not per piece: the compositor
   cuts a screen into runs of dirty columns, and deciding per piece would send
   a narrow run one way while a wide one of the same screen went the other --
   the picture would come apart down the middle.

   What it grants: the box is centred on the glass and blown up as far as it
   still fits. Centred, because a fixed shift puts the engine's centre line on
   the glass's, and a screen that is not itself centred in the engine's 320
   columns -- the options page starts at column 60 -- then sits off to one
   side. Blown up, because unsqueezing alone was not enough: the glyphs of the
   menu patches are ten rows tall, and ten rows on this glass is exactly what
   "cannot read it" means. */
void pump_raw_window(int x0, int x1, int y0, int y1)
{
    int w = x1 - x0 + 1, h = y1 - y0 + 1, z;
    pump_raw_req = 0;
    if (w <= 0 || h <= 0 || w > SCR_W || h > VIEW_H)
        return;
    for (z = 3; z > 1; z--)
        if (w * z <= SCR_W && h * z <= VIEW_H)
            break;
    pump_raw_req = 1;
    pump_zoom = z;
    pump_xo = (SCR_W - w * z) / 2 - x0 * z;
    pump_yo = (VIEW_H - h * z) / 2 - y0 * z;
}

void pump_raw_off(void)
{
    pump_raw_req = 0;
}

void pump_begin(int x0, int x1, int y0, int y1, int flags)
{
    int h = y1 - y0 + 1;
    uint32_t now = plat_ms();
    nor_view_begin();
    if (frame_stamp && now - frame_log >= 500u) {
        nor_view_report((unsigned)(now - frame_stamp), (unsigned)(now - frame_log));
        frame_log = now;
    }
    frame_stamp = now;
    acc_flush();
    if (h <= 0 || h > EV_H + 40 || x0 < 0 || x1 < x0 || x1 >= EV_W || y0 < 0)
        plat_panic("pump window");
    pump_on = 0;
    pump_x = x0;
    pump_x1 = x1;
    pump_y0 = y0;
    pump_y1 = y1;
    pump_h = h;
    pump_raw = pump_raw_req;
    {
        extern int detailshift;
        /* One submitted column covers 1 << detailshift engine columns. The
           flag only says "more than one"; the count comes from the level. */
        pump_dbl = (flags & PUMP_DOUBLE) ? (1 << detailshift) : 1;
    }
    last_sx = -1;
    /* board_doom_keys is the single owner flag: shell.c clears it when the
       menu takes the glass back, so the first full view wipes the menu away
       and repaints the buttons. */
    if (!board_doom_keys && y0 == 0 && y1 >= EV_H - 1) {
        board_fill(0, 0, SCR_W, SCR_BAR_Y, 0x0000u);
        board_draw_bar();
        board_doom_keys = 1;
    }
    pump_on = 1;
}

void pump_submit(const uint8_t *cols, int ncols)
{
    if (!pump_on || ncols <= 0 || !cols)
        return;
    /* The view is R_VIEWH = VIEW_H rows and the window is VIEW_H rows of
       glass, so a rendered row is a screen row: no 3/4 drop here any more.
       Everything below belongs to the buttons. */
    if (pump_y0 >= VIEW_H)
        return;
    while (ncols > 0 && pump_x <= pump_x1) {
        int i, n = 0, prev = -1, r;
        int z = pump_raw ? pump_zoom : 1;
        for (i = 0; i < pump_h; i++) {
            int ey = pump_y0 + i;
            uint16_t c;
            if (!pump_raw && ey >= VIEW_H)
                break;
            (void)prev;
            c = pump_lut[cols[i]];
            for (r = 0; r < z && n < VIEW_H; r++)
                colbuf[n++] = c;
        }
        for (r = 0; r < pump_dbl && pump_x <= pump_x1; r++, pump_x++) {
            if (n <= 0)
                continue;
            if (!pump_raw) {
                int sx = SXOF(pump_x);
                if (sx == last_sx)
                    continue;
                last_sx = sx;
                scr_vrun(sx, pump_y0, colbuf, n);
            } else {
                int sy = pump_y0 * z + pump_yo, k;
                for (k = 0; k < z; k++) {
                    int sx = pump_x * z + pump_xo + k;
                    if (sx < 0 || sx >= SCR_W || sy < 0 || sy + n > SCR_BAR_Y)
                        continue;
                    scr_vrun(sx, sy, colbuf, n);
                }
            }
        }
        cols += pump_h;
        ncols--;
    }
}

void pump_sync(int max) { (void)max; }
int pump_pending(void) { return 0; }
void pump_end(void) { pump_on = 0; }

/* The engine fills pump_lut with the raw palette; darken it here so the blit
   can copy straight through. Doom's palette is the VGA curve and the panel
   gamma already suits the menu's own colours, so only indexed Doom pixels are
   darkened. */
void board_palette_gamma(void)
{
    unsigned i;
    for (i = 0; i < 256u; i++)
        pump_lut[i] = doom_rgb(pump_lut[i]);
}
