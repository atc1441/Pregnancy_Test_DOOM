/* Buttons from the resistive touch bar, the buzzer, and STOP standby. */
#include <string.h>

#include "board.h"
#include "hw.h"
#include "lcd.h"
#include "nor.h"
#include "platform.h"

/* Defaults from the stock firmware: axis A 980..3135, axis B 2734..1309.
   board_touch_apply puts a calibration measured here over them. */
#define X0 980
#define X1 3135
#define Y0 1309
#define Y1 2734

/* The last two are language and backlight. English is the default: the device
   is read by people who did not build it, and the project is written in
   English throughout. German is one tap away in the settings. */
board_set_t board_set = {X0, X1, Y0, Y1, 0, 0, 5, 1, 2400u, 0, {0, 0, 0, 0, 0, 0, 0},
                         1, 100};
static int cal_x0 = X0, cal_x1 = X1, cal_y0 = Y0, cal_y1 = Y1;

void board_touch_apply(void)
{
    /* Nonsense values (too narrow a span) are not taken: better the default
       than a panel on which nothing can be hit any more. */
    int dy = (int)board_set.ty1 - (int)board_set.ty0;
    if (dy < 0)
        dy = -dy;
    if (board_set.tx1 > board_set.tx0 + 300u && dy > 300) {
        cal_x0 = (int)board_set.tx0;
        cal_x1 = (int)board_set.tx1;
        cal_y0 = (int)board_set.ty0;
        cal_y1 = (int)board_set.ty1;
    }
}

static int ready;
static uint32_t stable;
static uint32_t last_raw;
static uint8_t raw_cnt;
static uint8_t evq[8];
static uint8_t ev_w, ev_r;
static uint32_t touch_x, touch_y;
static uint32_t idle_t;      /* plat_ms of the last input */
static uint32_t idle_x, idle_y;
static uint8_t idle_n;
/* The rest reading of the glass: a few samples thrown away, then eight
   averaged. The first conversion after the ADC comes up reads far too low on
   the x axis -- 40 against the 1935 of every sample after it -- and that one
   outlier pulled the average 240 counts off, which ate most of the 300-count
   dead zone that tells a press from a rest. */
#define IDLE_WARM  4u
#define IDLE_AVG   8u
#define IDLE_READY (IDLE_WARM + IDLE_AVG)

static uint8_t snd_vol = SND_HIGH;
static uint8_t snd_buf[SND_MAX];
static uint32_t snd_n, snd_i, snd_step_n;
static uint32_t alert_hz;
static uint8_t snd_div, touch_div;

/* Two bolts against waiting forever, and both are needed:

   SysTick runs from clock_init on, long before plat_init switches the ADC on.
   In between, the SysTick hook calls touch_sample every 10 ms, and that read
   from an ADC nobody had enabled yet -- the conversion never finished and the
   core stayed in the interrupt. Black screen, no log, 243 mA: the start never
   reached its first line. It was always a race; a few more milliseconds
   before adc_init only lost it reliably.

   Checking ADON costs no RAM and is exactly the condition. The limit below
   catches the case where a conversion does not finish for some other
   reason. */
static uint16_t adc_read(unsigned ch)
{
    uint32_t guard = 200000u;
    if (!(ADC1_CR2 & 1u))
        return 0;
    ADC1_SQR3 = ch;
    ADC1_CR2 |= 1u << 22;
    while ((ADC1_SR & 2u) == 0u && --guard)
        ;
    return guard ? (uint16_t)ADC1_DR : 0u;
}

static void axis_x(void)
{
    pin_cfg(GPIOB, 1u, PIN_PP_50);
    pin_set(GPIOB, 1u, 0);
    pin_cfg(GPIOC, 7u, PIN_PP_50);
    pin_set(GPIOC, 7u, 1);
    pin_cfg(GPIOC, 6u, PIN_IN);
    pin_cfg(GPIOB, 0u, PIN_ANALOG);
}

static void axis_y(void)
{
    pin_cfg(GPIOB, 0u, PIN_PP_50);
    pin_set(GPIOB, 0u, 0);
    pin_cfg(GPIOC, 6u, PIN_PP_50);
    pin_set(GPIOC, 6u, 1);
    pin_cfg(GPIOC, 7u, PIN_IN);
    pin_cfg(GPIOB, 1u, PIN_ANALOG);
}

static void settle(void)
{
    volatile unsigned i;
    for (i = 0; i < 400u; i++)
        ;
}

static void touch_read(uint32_t *x, uint32_t *y)
{
    axis_x();
    settle();
    *x = adc_read(8u);
    axis_y();
    settle();
    *y = adc_read(9u);
    touch_x = *x;
    touch_y = *y;
}

void board_touch_raw(uint32_t *x, uint32_t *y)
{
    if (x)
        *x = touch_x;
    if (y)
        *y = touch_y;
}

static int scale(int raw, int a0, int a1, int span)
{
    if (raw < a0)
        raw = a0;
    if (raw > a1)
        raw = a1;
    return (raw - a0) * span / (a1 - a0);
}

/* Raw ADC -> screen coordinates -> the button table in lcd.c. The two used to
   be written out twice and could drift apart; now the drawing and the hit test
   read the same rectangles.

   px and py are still the old landscape pair, because the calibration
   constants were taken in it. The glass is portrait, so screen x is 239 - py
   and screen y is px -- measured, see the note at the top of lcd.c. */
/* From here down the glass belongs to the buttons. 150 and not SCR_BAR_Y:
   the bar starts its edge there, and the four pixels above it are nothing
   anyone aims at anyway. */
#define TOUCH_TOP   150
#define ROUND_GROW  10   /* FIRE: 42 px radius drawn, 52 sensitive -- no more
                            than that, or the disc eats the pad's right arm
                            and the game fires while you turn. */
#define PILL_GROW   16   /* MENU, on every side */
#define PAD_GROW     8   /* how far past its edge the pad still listens */

/* Is this reading a press at all? Far enough from the idle baseline and
   inside the plausible window. It was spelled out in three places that all
   had to agree; now there is one. Says nothing about where the press landed,
   which is the point -- the backlight cares that the glass was touched, not
   whether the touch hit a button. */
static int touch_is_press(uint32_t x, uint32_t y)
{
    if (x < 200u || x > 4000u || y < 200u || y > 4000u)
        return 0;
    return x + 300u <= idle_x || x >= idle_x + 300u
        || y + 300u <= idle_y || y >= idle_y + 300u;
}

static uint32_t zone_of(uint32_t x, uint32_t y)
{
    int px, py, sx, sy, i;
    int px0 = SCR_W, py0 = SCR_H, px1 = 0, py1 = 0;
    if (idle_n < IDLE_READY)
        return 0;
    if (!touch_is_press(x, y))
        return 0;
    px = scale((int)y, cal_y0, cal_y1, SCR_H - 1);
    py = scale((int)x, cal_x0, cal_x1, SCR_W - 1);
    sy = px;
    sx = py;   /* not 239 - py: that came out mirrored left to right on the glass */
    /* The hit areas are bigger than the drawing. A button exactly as big as
       its picture can only be hit with a thumb on 240 px of glass while you
       look at it, and while playing you look somewhere else. So:
         - FIRE and MENU grow by a margin on every side,
         - the pad gets the WHOLE left half of the bar, and which arm was
           meant is decided by the larger deflection from its centre. Missing
           it is no longer possible there.
       The order settles the overlaps: the clearly bounded buttons first, the
       pad catches the rest. */
    if (sy < TOUCH_TOP)
        return 0;
    for (i = 0; i < 6; i++) {
        const struct board_key *k = &board_keys[i];
        int cx, cy, dx, dy, r;
        if (k->shape == KEY_ROUND) {
            cx = k->x + k->w / 2;
            cy = k->y + k->h / 2;
            dx = sx - cx;
            dy = sy - cy;
            r = k->w / 2 + ROUND_GROW;
            if (dx * dx + dy * dy <= r * r)
                return BTN_BIT(k->btn);
        } else if (k->shape == KEY_PILL) {
            if (sx >= k->x - PILL_GROW && sx < k->x + k->w + PILL_GROW
                && sy >= k->y - PILL_GROW && sy < k->y + k->h + PILL_GROW)
                return BTN_BIT(k->btn);
        } else {
            if (k->x < px0) px0 = k->x;
            if (k->y < py0) py0 = k->y;
            if (k->x + k->w > px1) px1 = k->x + k->w;
            if (k->y + k->h > py1) py1 = k->y + k->h;
        }
    }
    if (px1 && sx < px1 + PAD_GROW) {
        int cx = (px0 + px1) / 2, cy = (py0 + py1) / 2;
        int dx = sx - cx, dy = sy - cy;
        int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
        int want = ax > ay ? (dx < 0 ? 2 : 3) : (dy < 0 ? 0 : 1);
        for (i = 0; i < 6; i++)
            if (board_keys[i].shape == KEY_PAD && board_keys[i].dir == want)
                return BTN_BIT(board_keys[i].btn);
    }
    return 0;
}

static void ev_push(unsigned button, int press)
{
    uint8_t n = (uint8_t)((ev_w + 1u) & 7u);
    if (n == ev_r)
        return;
    evq[ev_w] = (uint8_t)(button | (press ? EV_PRESS : 0));
    ev_w = n;
}

/* The one real button on this board. Measured, not taken from the stock
   firmware's map: at rest PA0 reads low and it goes high while the button is
   down, so the switch ties the pin to the rail -- the usual WKUP wiring. The
   internal pull-down keeps the idle level defined. The rest of platform.h's
   button list belongs to another device; those pins are outputs here.
   It joins the touch zones in touch_sample, so it gets the same debounce. */
static void key_init(void)
{
    pin_set(GPIOA, 0u, 0);          /* ODR 0 selects the pull-down */
    pin_cfg(GPIOA, 0u, PIN_IN_PULL);
}

int board_key_down(void)
{
    return (GPIO_IDR(GPIOA) & 1u) != 0u;
}

static void touch_sample(void)
{
    uint32_t x, y, bits;
    /* Not before the ADC is on. adc_read answers 0 until then, and the first
       eight samples are what becomes the idle baseline -- SysTick beats
       adc_init by far more than eighty milliseconds, so the baseline latched
       at 0,0 and stayed there. Against a zero baseline every reading looks
       far from rest, which is the same as having no rest reading at all. */
    if (!(ADC1_CR2 & 1u))
        return;
    touch_read(&x, &y);
    if (idle_n < IDLE_READY) {
        idle_n++;
        if (idle_n > IDLE_WARM) {
            idle_x += x;
            idle_y += y;
            if (idle_n == IDLE_READY) {
                idle_x /= IDLE_AVG;
                idle_y /= IDLE_AVG;
            }
        }
        return;
    }
    bits = zone_of(x, y);
    /* In the game the board's button is FIRE. In the menu it is not folded in
       here: the menu times it itself, so a tap can page and a hold can start.
       board_doom_keys is exactly the "the game owns the glass" flag. */
    if (board_doom_keys && board_key_down())
        bits |= BTN_BIT(BTN_LIGHT);
    /* Any press counts as input. Asking zone_of instead left the glass dark
       everywhere but on a button: the game picture above the bar is a press
       that belongs to no zone, so the backlight stayed dimmed under a finger
       that was plainly there. */
    if (bits || board_key_down() || touch_is_press(x, y))
        idle_t = plat_ms();
    if (bits == last_raw) {
        if (raw_cnt < 3u)
            raw_cnt++;
        if (raw_cnt == 3u && bits != stable) {
            uint32_t diff = bits ^ stable;
            unsigned b;
            for (b = 0; b < BTN_COUNT; b++) {
                if (diff & BTN_BIT(b))
                    ev_push(b, (bits & BTN_BIT(b)) != 0u);
            }
            stable = bits;
        }
    } else {
        last_raw = bits;
        raw_cnt = 0;
    }
}

/* Waits for a touch, averages it and waits for the release. With no
   calibration this can only work raw: a press is whatever lies far enough
   from the idle value and inside the plausible window. */
int board_touch_point(uint32_t *ox, uint32_t *oy, uint32_t timeout_ms)
{
    uint32_t t0 = plat_ms(), sx = 0, sy = 0, n = 0;
    while (plat_ms() - t0 < timeout_ms) {
        uint32_t x, y;
        iwdg_kick();
        touch_read(&x, &y);
        if (!touch_is_press(x, y)) {
            if (n >= 8u)
                break;              /* released, the measurement stands */
            n = sx = sy = 0;
            plat_delay_ms(5);
            continue;
        }
        sx += x;
        sy += y;
        n++;
        plat_delay_ms(5);
    }
    if (n < 8u)
        return 0;
    if (ox)
        *ox = sx / n;
    if (oy)
        *oy = sy / n;
    return 1;
}

/* Where the finger is, in screen pixels, or 0 when the glass is at rest.

   The menu buttons are their own hit boxes and do not go through the key
   zones in zone_of at all: those rectangles belong to the game's pad, and a
   menu that borrows them can only have as many buttons as the pad has arms.
   Reads the pair the SysTick sampler already took, with interrupts held off
   so x and y come from the same sample. */
int board_touch_xy(int *sx, int *sy)
{
    uint32_t x, y, prim;
    __asm volatile("mrs %0, primask" : "=r"(prim));
    __asm volatile("cpsid i");
    x = touch_x;
    y = touch_y;
    if (!prim)
        __asm volatile("cpsie i");
    if (idle_n < IDLE_READY || !touch_is_press(x, y))
        return 0;
    if (sx)
        *sx = scale((int)x, cal_x0, cal_x1, SCR_W - 1);
    if (sy)
        *sy = scale((int)y, cal_y0, cal_y1, SCR_H - 1);
    return 1;
}

int board_touch_pressed(void)
{
    uint32_t x, y;
    if (!idle_n)
        return 0;
    touch_read(&x, &y);
    if (idle_n < IDLE_READY)
        return 0;
    return touch_is_press(x, y);
}

/* ---- The strip reader's two digital-to-analogue converters ----
   The stock firmware writes its setpoints to 0x40007400, which on this part
   is the DAC: channel 1 on PA4, channel 2 on PA5. They set the detector's
   working point; without them PA6 only measures whatever the LED happens to
   deliver. They are what turns the head into an instrument.

   Whether this board is really wired that way is not told by any byte of the
   old firmware. Only a measurement shows it, and board_opt_dac_sweep() is
   there for that. */
#define DAC_CR      REG32(0x40007400u)
#define DAC_DHR12R1 REG32(0x40007408u)
#define DAC_DHR12R2 REG32(0x40007414u)

static void dac_init(void)
{
    RCC_APB1ENR |= 1u << 29;          /* DACEN */
    pin_cfg(GPIOA, 4u, PIN_ANALOG);
    pin_cfg(GPIOA, 5u, PIN_ANALOG);
    DAC_DHR12R1 = 0u;
    DAC_DHR12R2 = 0u;
    DAC_CR = (1u << 0) | (1u << 16);  /* beide Kanaele an, Puffer an */
}

void board_dac1(uint16_t v) { DAC_DHR12R1 = v & 0xFFFu; }
void board_dac2(uint16_t v) { DAC_DHR12R2 = v & 0xFFFu; }


uint32_t board_opt_pa6(void)
{
    pin_cfg(GPIOA, 6u, PIN_ANALOG);
    return adc_read(6u);
}

static uint16_t adc_quiet(unsigned ch)
{
    uint32_t prim;
    uint16_t v;
    __asm volatile("mrs %0, primask" : "=r"(prim));
    __asm volatile("cpsid i");
    v = adc_read(ch);
    if (!prim)
        __asm volatile("cpsie i");
    return v;
}

/* Sweeps DAC1 over its range and reports what PA6 says about it. If the
   detector does not answer, the assumption about this board is wrong, and
   that is worth knowing before a calibration is built on top of it. */

static void opt_wait(void)
{
    uint32_t t = plat_ms();
    while (plat_ms() - t < 3u)
        iwdg_kick();
}

static void opt_high(uint32_t port, unsigned pin)
{
    pin_cfg(port, pin, PIN_PP_50);
    pin_set(port, pin, 1);
}

static void opt_idle(void)
{
    static const uint32_t port[] = {GPIOE, GPIOE, GPIOB, GPIOB, GPIOB, GPIOB, GPIOD};
    static const uint8_t pin[] = {0, 1, 5, 6, 7, 8, 2};
    unsigned i;
    for (i = 0; i < 7u; i++)
        opt_high(port[i], pin[i]);
    for (i = 0; i < 6u; i++)
        opt_high(GPIOC, i);
    opt_high(GPIOC, 10u);
    pin_cfg(GPIOA, 6u, PIN_ANALOG);
    pin_cfg(GPIOA, 7u, PIN_ANALOG);
}

static const struct {
    uint32_t aport;
    uint8_t apin;
    uint8_t cpin;
} opt_zone[5] = {
    {GPIOE, 0, 0},
    {GPIOB, 5, 1},
    {GPIOB, 8, 2},
    {GPIOB, 7, 3},
    {GPIOB, 6, 4},
};

static void opt_zone_on(unsigned z)
{
    opt_idle();
    pin_set(opt_zone[z].aport, opt_zone[z].apin, 0);
    pin_set(GPIOC, opt_zone[z].cpin, 0);
}

/* All seven pairs of the head, not only the five zones: 5 is the channel
   with the four steps (PE1 + PC5), 6 is presence (PD2 + PC5). Active low.
   The mapping was read out of the stock firmware. */
static void opt_pair_on(unsigned i)
{
    static const uint32_t port[7] = {GPIOE, GPIOB, GPIOB, GPIOB, GPIOB, GPIOE, GPIOD};
    static const uint8_t apin[7] = {0, 5, 8, 7, 6, 1, 2};
    static const uint8_t cpin[7] = {0, 1, 2, 3, 4, 5, 5};
    pin_set(port[i], apin[i], 0);
    pin_set(GPIOC, cpin[i], 0);
}

/* The backlight on PC9, as PWM instead of on/off.

   PC9 is channel 4 of TIM8, with no remap, and TIM8 is otherwise unused on
   this board (TIM4 drives the gate of the reader's LEDs, TIM5 the buzzer).
   The remap route through TIM3 would have worked too, but it would have
   pulled the reader's counter pins (PC6..PC8) into alternate function.

   1 kHz: high enough that nothing flickers, low enough that the series
   resistor notices nothing. TIM8 is a timer with a brake -- without MOE in
   BDTR the output stays silent whatever CCR4 holds. */
#define TIM8_CR1   REG32(0x40013400u)
#define TIM8_EGR   REG32(0x40013414u)
#define TIM8_CCMR2 REG32(0x4001341Cu)
#define TIM8_CCER  REG32(0x40013420u)
#define TIM8_PSC   REG32(0x40013428u)
#define TIM8_ARR   REG32(0x4001342Cu)
#define TIM8_CCR4  REG32(0x40013440u)
#define TIM8_BDTR  REG32(0x40013444u)

void board_backlight(int pct)
{
    if (pct < 0)
        pct = 0;
    if (pct > 100)
        pct = 100;
    if (!pct) {
        /* Off means off: the pin as an output at low, so that no timer is
           left running in standby. */
        TIM8_CCER = 0;
        TIM8_CR1 = 0;
        pin_cfg(GPIOC, 9u, PIN_PP_50);
        pin_set(GPIOC, 9u, 0);
        return;
    }
    if (!(TIM8_CR1 & 1u)) {
        RCC_APB2ENR |= 1u << 13;            /* TIM8 */
        pin_cfg(GPIOC, 9u, PIN_AF_50);
        TIM8_PSC = 63u;                     /* 64 MHz / 64 = 1 MHz */
        TIM8_ARR = 999u;                    /* 1 kHz */
        TIM8_CCR4 = (uint32_t)pct * 10u;
        TIM8_CCMR2 = (6u << 12) | (1u << 11);   /* PWM1, Vorladen */
        TIM8_CCER = 1u << 12;               /* CC4E */
        TIM8_BDTR = 1u << 15;               /* MOE */
        TIM8_EGR = 1u;
        TIM8_CR1 = 1u;
        return;
    }
    /* Already running: only move the value. Repeating the setup every time
       would also mean generating UG every time and so resetting the counter --
       and in the menu board_idle_check calls in here a thousand times a
       second. OC4PE makes the new value take effect at the next overflow, so
       without a twitch. */
    TIM8_CCR4 = (uint32_t)pct * 10u;
}

/* The backlight drops to a quarter for the last seconds before the device
   puts itself away, as a warning rather than as a saving: half a minute of
   dimness in the middle of a sitting was read as a fault, and it was not far
   wrong. With the sleep turned off there is nothing to warn about and the
   light stays up. A touch resets idle_t and brings it straight back.
   Nothing is stored: writing CCR4 costs nothing. */
#define DIM_LEAD 5000u

void board_backlight_idle(void)
{
    uint32_t idle = board_idle_ms();
    uint32_t sleep_ms = (uint32_t)board_set.standby_min * 60000u;
    int pct = board_set.bl_pct ? board_set.bl_pct : 100;
    if (sleep_ms > DIM_LEAD && idle > sleep_ms - DIM_LEAD) {
        pct /= 4;
        if (pct < 5)
            pct = 5;
    }
    board_backlight(pct);
}

/* TIM4 channel 4 as PWM. The stock firmware sets CEN on TIM4 while it uses
   the head, with the channel set to a period of timerclock/10000; which pin
   that drives was not in its bytes. With no remap TIM4_CH4 is on PB9, and PB9
   is one of the few pins this board uses nowhere else. That the LEDs hang on
   it is the obvious guess, and it is testable: with the PWM running, an
   enabled zone has to move PA6, and without it must not. */
#define TIM4_CR1   REG32(0x40000800u)
#define TIM4_CCMR2 REG32(0x4000081Cu)
#define TIM4_CCER  REG32(0x40000820u)
#define TIM4_PSC   REG32(0x40000828u)
#define TIM4_ARR   REG32(0x4000082Cu)
#define TIM4_CCR4  REG32(0x40000840u)
#define TIM4_EGR   REG32(0x40000814u)

static void opt_pwm(int on)
{
    if (!on) {
        TIM4_CR1 = 0;
        TIM4_CCER = 0;
        pin_cfg(GPIOB, 9u, PIN_IN);
        return;
    }
    RCC_APB1ENR |= 1u << 2;             /* TIM4 */
    pin_cfg(GPIOB, 9u, PIN_AF_50);
    TIM4_CR1 = 0;
    TIM4_PSC = 0;
    TIM4_ARR = 6399u;                   /* 64 MHz / 6400 = 10 kHz */
    TIM4_CCR4 = 3200u;                  /* halbe Einschaltdauer */
    TIM4_CCMR2 = (6u << 12) | (1u << 11);   /* PWM1, Vorladen */
    TIM4_CCER = 1u << 12;               /* CC4E */
    TIM4_EGR = 1u;                      /* load the values */
    TIM4_CR1 = 1u;                      /* CEN */
}

static uint16_t opt_avg(unsigned ch, unsigned n)
{
    uint32_t sum = 0;
    unsigned i;
    for (i = 0; i < n; i++)
        sum += adc_quiet(ch);
    return (uint16_t)(sum / n);
}

/* ---- How the strip reader actually works ----
   Measured, not assumed:

   * Without the PWM on PB9 (TIM4 channel 4) nothing moves at all: all seven
     channels then give -3..0 counts, which is noise. With the PWM running,
     all of them answer. The PWM is the gate of the LEDs.
   * Only the phase PC10 = low carries. With PC10 = high the answer stays in
     the noise.
   * DAC1 (PA4) sets the working point and acts strongly and monotonically:
     PA6 falls from 2708 at 0 to 0 at about 3070. DAC2 (PA5) does nothing
     measurable on an empty head.

   So a measurement is: PWM on, PC10 low, pair active low, read PA6 -- and
   against a zero taken before and after, because PA6 settles slowly after a
   DAC step and the drift would otherwise pass for signal. */

static uint16_t opt_vref(void)
{
    uint16_t v;
    ADC1_CR2 |= 1u << 23;               /* TSVREFE: interne Referenz an */
    plat_delay_ms(2);
    v = opt_avg(17u, 16u);
    return v;
}

/* Response of all seven channels at a given working point.

   Six passes, averaged. One pass was nowhere near steady enough: with the
   same strip in the head the line figure of zone 3 wandered by half its own
   value. The figures divide one zone by its neighbours, so a few percent on
   the weakest channel comes out multiplied. Each pass costs 0.4 s, and a
   screen that measures on a button press can spend two and a half seconds.
   The count lives in board.h, because the screen draws a bar of it. */
#define OPT_PASSES BOARD_OPT_PASSES

void board_opt_read(uint16_t dac1, int16_t out[7],
                    void (*step)(unsigned done, unsigned total))
{
    int sum[7];
    unsigned i, pass;
    for (i = 0; i < 7u; i++)
        sum[i] = 0;
    pin_cfg(GPIOA, 6u, PIN_ANALOG);
    opt_pwm(1);
    board_dac1(dac1);
    board_dac2(0);
    opt_idle();
    pin_set(GPIOC, 10u, 0);
    plat_delay_ms(60);
    for (pass = 0; pass < OPT_PASSES; pass++) {
        for (i = 0; i < 7u; i++) {
            uint16_t a, on, b;
            opt_idle();
            pin_set(GPIOC, 10u, 0);
            plat_delay_ms(15);
            a = opt_avg(6u, 64u);
            opt_pair_on(i);
            plat_delay_ms(15);
            on = opt_avg(6u, 64u);
            opt_idle();
            pin_set(GPIOC, 10u, 0);
            plat_delay_ms(15);
            b = opt_avg(6u, 64u);
            sum[i] += (int)on - ((int)a + (int)b) / 2;
        }
        /* Two and a half seconds is long enough that a screen has to say so.
           Between passes, never inside one: a conversion runs with interrupts
           masked and wants no company. */
        if (step)
            step(pass + 1u, OPT_PASSES);
    }
    for (i = 0; i < 7u; i++)
        out[i] = (int16_t)(sum[i] / (int)OPT_PASSES);
    opt_pwm(0);
    board_dac1(0);
    opt_idle();
}

/* Finds the working point: the DAC1 value at which PA6 idles at a quarter of
   the internal reference. That is the target the stock firmware aims at too.
   PA6 falls monotonically with DAC1, so a binary search halves the window;
   the window 961..3455 also comes from the old firmware. */
uint16_t board_opt_find_dac1(uint16_t *pa6_out, uint16_t *vref_out)
{
    uint16_t vref = opt_vref();
    int lo = 961, hi = 3455, i;
    int target = vref / 4;
    uint16_t got = 0;
    pin_cfg(GPIOA, 6u, PIN_ANALOG);
    opt_pwm(1);
    board_dac2(0);
    opt_idle();
    pin_set(GPIOC, 10u, 0);
    for (i = 0; i < 12; i++) {
        int mid = (lo + hi) / 2;
        board_dac1((uint16_t)mid);
        plat_delay_ms(25);
        got = opt_avg(6u, 32u);
        if ((int)got > target)
            lo = mid + 1;               /* mehr DAC1 drueckt PA6 herunter */
        else
            hi = mid - 1;
        if (lo > hi)
            break;
    }
    opt_pwm(0);
    board_dac1(0);
    opt_idle();
    if (pa6_out)
        *pa6_out = got;
    if (vref_out)
        *vref_out = vref;
    return (uint16_t)((lo + hi) / 2);
}

/* The two ratios, on a scale of 10000, against the values recorded during
   calibration. With no strip in the head these are naturally two numbers near
   zero; only a strip shifts the zones against each other. */
void board_opt_ratios(const int16_t cal[7], const int16_t now[7], int *r012, int *r234)
{
    int64_t a, b;
    int v;
    a = (int64_t)(cal[0] + cal[2]) * now[1];
    b = (int64_t)cal[1] * (now[0] + now[2]);
    v = b ? (int)(10000 - 10000 * a / b) : 0;
    *r012 = v < -10000 ? -10000 : (v > 10000 ? 10000 : v);
    a = (int64_t)(cal[4] + cal[2]) * now[3];
    b = (int64_t)cal[3] * (now[4] + now[2]);
    v = b ? (int)(10000 - 10000 * a / b) : 0;
    *r234 = v < -10000 ? -10000 : (v > 10000 ? 10000 : v);
}

void board_opt_sweep(void)
{
    unsigned z;
    /* Each zone stays on long enough to see the LED, then the scan
       uses the short settle in opt_wait. */
    for (z = 0; z < 5u; z++) {
        uint32_t t;
        opt_zone_on(z);
        t = plat_ms();
        while (plat_ms() - t < 40u)
            iwdg_kick();
    }
    opt_idle();
}

/* Presence, read the only way the head can read it: by light.

   The presence pair on its own was the wrong thing to ask. PA7 under it gives
   1293 counts with a strip in the head and 1293 counts with the head empty --
   measured both ways on this device -- so the threshold of 640 it used to be
   compared against answered "a strip is in" whatever was in there, and the
   trigger below was held down over an empty head.

   What does answer is a lit zone. The strip takes light off the detector: with
   one in the head it reads 657..674 counts, with the head empty 1053..1071 --
   measured one state at a time, strip out, strip in, with both an unused strip
   and a developed one, which sit in the same band. The paper decides this, not
   the lines printed on it. A gap of 379 counts is wide enough that the
   thresholds below are nowhere near either side of it.

   That is one conversion, not a measurement, once the gate, the working point
   and the zone are standing -- which is why they are set up once and left
   standing while the head is armed, exactly as the pair used to be. */
#define STICK_ZONE 3u
#define STICK_DARK 860u   /* below this there is paper in the beam */
#define STICK_IN_TH 800u  /* and with hysteresis, because a strip sits loose */
#define STICK_OUT_TH 920u

static void stick_drive(void)
{
    pin_cfg(GPIOA, 6u, PIN_ANALOG);
    opt_pwm(1);
    board_dac1(board_set.opt_ok ? board_set.opt_dac1 : 2400u);
    board_dac2(0);
    opt_zone_on(STICK_ZONE);
    pin_set(GPIOC, 10u, 0);
}

static void stick_release(void)
{
    opt_pwm(0);
    board_dac1(0);
    opt_idle();
}

/* PA6 settles slowly after a DAC step: board_opt_scan gives it 60 ms before it
   believes a zone, and this wants the same before it believes a level. */
static void stick_settle(void)
{
    uint32_t t = plat_ms();
    while (plat_ms() - t < 65u)
        iwdg_kick();
}

/* The head as a trigger, for the game.

   A strip in the head is a held trigger, and a trigger has to answer within a
   frame, not within a second. board_stick_present() below sets the head up,
   waits out its settle and lets go again -- fine once a second, hopeless at
   the rate a button is polled: the settle alone would eat more of the budget
   than the renderer gets. So while the game has the head armed the gate, the
   working point and the zone stay standing and a poll is nothing but the
   conversion, about twenty microseconds, cheap enough to sit in SysTick. The
   LED burns the whole time, which is what a measurement does to it anyway,
   only for longer.

   Two agreeing samples 5 ms apart decide. An edge is on record 10 ms after it
   happened: a third of the 30 ms the glass buttons need, and comfortably
   inside the 28 ms of a game tic, so the stick is never the slow part.

   The two bytes below are all of it, and that is not a stylistic choice: the
   fixed core had exactly three spare bytes before this, so the sample counter
   and the divider that a plainer version would want live in bits of these and
   in SysTick's own touch_div. Bit 0 is the decided state, bit 1 the last
   sample. Both belong to the interrupt, the only writer while the head is
   armed, so its read-modify-write cannot be cut in half. */
#define STICK_IN 1u
#define STICK_LAST 2u

static volatile uint8_t stick_armed;
static volatile uint8_t stick_bits;
/* What the last sample saw, for a meter that has to be set up against a head
   nobody can see into. Nothing reads it but a debugger. */
static volatile uint16_t stick_raw;

static void stick_sample(void)
{
    unsigned v = adc_read(6u);
    unsigned b = stick_bits;
    unsigned in = v < ((b & STICK_IN) ? STICK_OUT_TH : STICK_IN_TH) ? STICK_IN : 0u;
    stick_raw = (uint16_t)v;
    /* The last sample and this one have to agree before the state moves. */
    if (in == (b & STICK_LAST) / STICK_LAST && in != (b & STICK_IN)) {
        b ^= STICK_IN;
        /* A stick is input like any other. Without this the meter dims and
           goes to standby under a player who is only using the head. */
        idle_t = plat_ms();
    }
    stick_bits = (uint8_t)((b & STICK_IN) | in * STICK_LAST);
}

void plat_stick_arm(int on)
{
    unsigned in;
    if (!on) {
        if (stick_armed) {
            stick_armed = 0;
            stick_release();
        }
        return;
    }
    if (stick_armed)
        return;
    stick_drive();
    stick_settle();
    /* Seeded from what is in the head right now, so the first tic of a game
       does not see an edge that never happened. */
    in = adc_quiet(6u) < STICK_DARK ? STICK_IN : 0u;
    stick_bits = (uint8_t)(in | in * STICK_LAST);
    stick_armed = 1;
}

int plat_stick_in(void) { return (stick_bits & STICK_IN) != 0u; }

/* Is a stick in the head? One reading, for a screen that asks now and then.
   A few milliseconds, against the hundred and more a full scan costs now that
   it sets up the gate and waits out the DAC. */
int board_stick_present(void)
{
    uint16_t v;
    if (stick_armed)
        return plat_stick_in();
    stick_drive();
    stick_settle();
    v = adc_quiet(6u);
    stick_raw = v;
    stick_release();
    return v < STICK_DARK;
}

void board_opt_scan(board_opt_t *o)
{
    unsigned z;
    if (!o)
        return;
    opt_idle();
    pin_set(GPIOD, 2u, 0);
    pin_set(GPIOC, 5u, 0);
    pin_set(GPIOC, 10u, 0);
    opt_wait();
    /* Presence first, and before the gate goes on: PA7 answers on its own
       level, not on light, and the 640 above was measured in exactly this
       state. */
    o->pa6 = adc_quiet(6u);
    o->pa7 = adc_quiet(7u);
    o->present = o->pa7 > 640u;
    /* The zones below need what board_opt_read also sets up: the LEDs hang on
       the TIM4 gate and the detector needs its working point. Without the two
       every zone reads the bias and the phase difference is settling drift --
       the note above says it outright, all seven channels give -3..0 counts
       with the gate off. The screen that asked this routine for a line was
       deciding on noise. */
    pin_cfg(GPIOA, 6u, PIN_ANALOG);
    opt_pwm(1);
    board_dac1(board_set.opt_ok ? board_set.opt_dac1 : 2400u);
    board_dac2(0);
    opt_idle();
    pin_set(GPIOC, 10u, 0);
    plat_delay_ms(60);          /* PA6 settles slowly after a DAC step */
    for (z = 0; z < 5u; z++) {
        opt_zone_on(z);
        pin_set(GPIOC, 10u, 1);
        opt_wait();
        o->zone_hi[z] = adc_quiet(6u);
        pin_set(GPIOC, 10u, 0);
        opt_wait();
        o->zone_lo[z] = adc_quiet(6u);
        opt_idle();
    }
    opt_pwm(0);
    board_dac1(0);
    opt_idle();
}

static void adc_init(void)
{
    RCC_APB2ENR |= (1u << 3) | (1u << 4) | (1u << 9);
    ADC1_CR2 = 1u;
    plat_delay_ms(1);
    ADC1_CR2 = 1u | (1u << 3);
    while (ADC1_CR2 & (1u << 3))
        ;
    ADC1_CR2 = 1u | (1u << 2);
    while (ADC1_CR2 & (1u << 2))
        ;
    ADC1_SMPR2 = 0x3FFFFFFFu;
    ADC1_SQR1 = 0;
    ADC1_CR2 = 1u | (1u << 20) | (7u << 17);
}

static void tone_out(uint32_t hz, unsigned duty)
{
    uint32_t clk, arr, psc;
    if (!hz || !duty) {
        /* Park both pins low. Leaving them on the timer would hold a DC
           voltage across the piezo, because CH3 is driven inverted. */
        TIM5_CCR2 = 0;
        TIM5_CCR3 = 0;
        TIM5_CCER = 0;
        TIM5_CR1 &= ~1u;
        pin_cfg(GPIOA, 1u, PIN_PP_50);
        pin_set(GPIOA, 1u, 0);
        pin_cfg(GPIOA, 2u, PIN_PP_50);
        pin_set(GPIOA, 2u, 0);
        return;
    }
    clk = board_timclk();
    psc = 0;
    arr = clk / hz;
    while (arr > 0xFFFFu && psc < 0xFFFFu) {
        psc++;
        arr = clk / ((psc + 1u) * hz);
    }
    if (arr < 2u)
        arr = 2u;
    TIM5_PSC = psc;
    TIM5_ARR = arr - 1u;
    TIM5_CCR2 = arr * duty / 100u;
    TIM5_CCR3 = TIM5_CCR2;
    pin_cfg(GPIOA, 1u, PIN_AF_50);
    pin_cfg(GPIOA, 2u, PIN_AF_50);
    TIM5_CCER = (1u << 4) | (1u << 8) | (1u << 9);  /* CC2E, CC3E, CC3P */
    TIM5_CR1 |= 1u;
}

static void buzzer_init(void)
{
    RCC_APB1ENR |= 1u << 3;
    RCC_APB2ENR |= 1u << 2;
    /* PA1 is TIM5 CH2, PA2 is TIM5 CH3 -- the two ends of the piezo. Driving
       PA2 in antiphase instead of tying it low doubles the voltage across the
       element, which is about 6 dB. Duty stays 50 percent, that is already the
       loudest a square wave gets. */
    pin_cfg(GPIOA, 2u, PIN_PP_50);
    pin_set(GPIOA, 2u, 0);
    pin_cfg(GPIOA, 1u, PIN_PP_50);
    pin_set(GPIOA, 1u, 0);
    TIM5_PSC = 0;
    TIM5_ARR = 1000u;
    TIM5_CCMR1 = 0x6800u; /* OC2M PWM1, OC2PE, channel 2 */
    TIM5_CCMR2 = 0x0068u; /* OC3M PWM1, OC3PE, channel 3 */
    TIM5_CCER = 0;
    TIM5_CCR2 = 0;
    TIM5_CCR3 = 0;
}

/* DMX PC-speaker divisors. The sound bytes in DOOM.DAT are DP sample bytes,
   which are INDICES 0..96 into this table -- not divisors. They were being
   used as divisors directly, so 1193181 / byte put every in-game sound
   between 12 kHz and 1.2 MHz. That is why the menu beeps were fine and the
   game was nearly silent: the beeps set their frequency themselves.
   Index 0 is silence; 1..96 run from 175 Hz to 3044 Hz. */
static const uint16_t dp_div[97] = {
       0, 6818, 6628, 6449, 6279, 6087, 5906, 5736, 5575, 5423, 5279, 5120,
    4971, 4830, 4697, 4554, 4435, 4307, 4186, 4058, 3950, 3836, 3728, 3615,
    3519, 3418, 3323, 3224, 3131, 3043, 2960, 2875, 2794, 2711, 2633, 2560,
    2485, 2415, 2348, 2281, 2214, 2153, 2089, 2032, 1975, 1918, 1864, 1810,
    1757, 1709, 1659, 1612, 1565, 1521, 1478, 1435, 1395, 1355, 1316, 1280,
    1242, 1207, 1173, 1140, 1107, 1075, 1045, 1015,  986,  959,  931,  905,
     879,  854,  829,  806,  783,  760,  739,  718,  697,  677,  658,  640,
     621,  604,  586,  570,  553,  538,  522,  507,  493,  479,  465,  452,
     439,
};

/* The piezo is sharply resonant around 3 kHz -- that is the frequency the
   stock firmware drives it at. Doom's effects sit at 175..3044 Hz, so most of
   them land well below resonance and come out weak. Shifting them up by one
   octave moves the common range toward it and is clearly louder. Set to 0 for
   true pitch, 2 for louder still at the cost of sounding like a chipmunk. */
#define SND_OCTAVE 1

void snd_volume(int vol)
{
    if (vol < SND_OFF)
        vol = SND_OFF;
    if (vol > SND_HIGH)
        vol = SND_HIGH;
    snd_vol = (uint8_t)vol;
}

void snd_play(const uint8_t *tones, uint32_t n)
{
    if (!tones)
        n = 0;
    if (n > SND_MAX)
        n = SND_MAX;
    if (n)
        memcpy(snd_buf, tones, n);
    snd_n = n;
    snd_i = 0;
    alert_hz = 0;
}

void snd_stop(void)
{
    snd_n = 0;
    snd_i = 0;
    alert_hz = 0;
    tone_out(0, 0);
}

bool snd_busy(void) { return alert_hz || snd_i < snd_n; }

void snd_tone(uint32_t hz)
{
    alert_hz = hz;
    snd_n = 0;
    tone_out(hz, hz ? 50u : 0u);
}

uint32_t snd_steps(void) { return snd_step_n; }

void board_beep(uint32_t hz, uint32_t ms)
{
    snd_tone(hz);
    plat_delay_ms(ms);
    snd_tone(0);
}

void board_systick(void)
{
    unsigned duty;
    if (++touch_div >= 10u) {
        touch_div = 0;
        touch_sample();
    }
    /* On touch_div, so the head needs no counter of its own: every fifth
       millisecond, which is the 10 ms its two samples want. */
    if (stick_armed && (touch_div == 0u || touch_div == 5u))
        stick_sample();
    if (++snd_div < 7u)
        return;
    snd_div = 0;
    snd_step_n++;
    if (alert_hz)
        return;
    if (snd_i >= snd_n) {
        if (snd_n)
            tone_out(0, 0);
        return;
    }
    /* SND_LOW is a 12 % pulse in the original, and it is also what the engine
       boots with (dmc_boot sets it), so every in-game effect ran at a quarter
       of the drive the menu beeps get. */
    duty = snd_vol == SND_OFF ? 0u : (snd_vol == SND_LOW ? 35u : 50u);
    if (!snd_buf[snd_i] || snd_buf[snd_i] > 96u || !duty)
        tone_out(0, 0);
    else
        tone_out((1193181u / dp_div[snd_buf[snd_i]]) << SND_OCTAVE, duty);
    snd_i++;
}

uint32_t plat_buttons(void) { return stable; }

int plat_event(void)
{
    int ev;
    if (ev_r == ev_w)
        return -1;
    ev = evq[ev_r];
    ev_r = (uint8_t)((ev_r + 1u) & 7u);
    return ev;
}

/* ---- Powering off ----
   STANDBY, not STOP. The reason this works at all: this project never starts
   the independent watchdog. There is only iwdg_kick(), and nowhere the
   0xCCCC that would start it. A running IWDG keeps running in standby and
   would reset the device out of it after its timeout.

   Waking is over WKUP, and WKUP is PA0, the same button the board already
   has. Standby is left by a reset, so the device comes back to the start
   screen on its own. Exactly what a power switch is expected to do.

   The clock keeps running: the backup domain survives standby. The old
   version of this function switched the RTC to LSI and set the prescaler to
   milliseconds, which left the time as rubbish after every standby. The RTC
   is not touched here any more. */
__attribute__((noreturn)) void plat_power_off(void)
{
    rtt_puts("aus\n");
    plat_stick_arm(0);
    lcd_sleep();
    at45_sleep();
    /* Backlight off: it is the largest draw. In standby the pins go high
       impedance anyway, but until then it would keep glowing.
       board_backlight(0) also stops the timer. */
    board_backlight(0);
    /* Let go of the button first, or a still-held button wakes the device
       straight back up: WKUP wakes on the level, not on the edge. The waiting
       happens while SysTick is still running -- plat_delay_ms counts its
       ticks, and without it the wait never ends. That is exactly where this
       function hung on its first attempt. */
    while (board_key_down())
        iwdg_kick();
    plat_delay_ms(60);
    SYST_CSR = 0;
    RCC_APB1ENR |= 1u << 28;            /* PWR */
    PWR_CR |= (1u << 2) | (1u << 3);    /* CWUF, CSBF: clear the old flags */
    PWR_CSR |= 1u << 8;                 /* EWUP: PA0 weckt */
    PWR_CR |= 1u << 1;                  /* PDDS: Standby statt Stop */
    SCB_SCR |= 1u << 2;                 /* SLEEPDEEP */
    for (;;)
        __asm volatile("dsb\nisb\nwfi");
}

/* Restart through a core reset. On this device, leaving Doom means going
   back to the start screen: there is no operating system to return to, and
   the old version went into standby, which looked from the outside like a
   hang -- black screen, and only a touch brought it back. */
__attribute__((noreturn)) void board_restart(void)
{
    SCB_AIRCR = 0x05FA0004u;
    for (;;)
        ;
}

void plat_init(void)
{
    if (ready)
        return;
    if (board_set_load(&board_set, sizeof board_set, BOARD_SET_VERSION) == 0) {
        board_touch_apply();
    } else if (board_set_load(&board_set, BOARD_SET_V4_SIZE, 4) == 0) {
        board_set.bl_pct = 100;
        board_touch_apply();
    } else if (board_set_load(&board_set, BOARD_SET_V3_SIZE, 3) == 0) {
        board_set.lang = 1;     /* settings from before there was a language */
        board_set.bl_pct = 100;
        board_touch_apply();
    }
    /* The panel first, not last: everything that used to come before it ran
       with the glass glowing white. Now the start screen is up after a few
       milliseconds and the rest of the start-up runs visibly under it. */
    lcd_init(0);
    board_boot_begin();
    board_backlight(board_set.bl_pct ? board_set.bl_pct : 100);   /* jetzt Licht */
    board_snd_enable(board_set.snd_on);
    key_init();
    board_usart_init();
    board_boot_step(20);
    board_rtc_init();
    dac_init();
    board_boot_step(40);
    rtt_printf("clearblue doom %u Hz\n", (unsigned)board_hz());
    adc_init();
    buzzer_init();
    board_boot_step(60);
    if (nor_init())
        rtt_puts("nor id bad\n");
    board_boot_step(80);
    board_mbox_init();
    ready = 1;
}

/* The engine's own play loop polls a radio link and a fuel gauge on the board it
   came from. This one has neither. */
/* Sound on or off, from the settings. Doom's own volume path is untouched by
   this; this is the device's switch. */
void board_snd_enable(int on)
{
    snd_volume(on ? SND_HIGH : SND_OFF);
}

uint32_t board_idle_ms(void)
{
    return plat_ms() - idle_t;
}

void board_idle_check(void)
{
    board_backlight_idle();
    if (board_set.standby_min
        && board_idle_ms() > (uint32_t)board_set.standby_min * 60000u)
        plat_power_off();
}

/* The game loop has no other place where the idle time would be noticed; it
   calls these two hooks every round anyway. */
void ble_poll(void) { board_idle_check(); }
void gauge_poll(void) {}
