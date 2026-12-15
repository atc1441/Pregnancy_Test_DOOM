/* Screen before the engine. Doom starts only from this menu.
   Without a blob, the loop accepts the SWD loader mailbox. */
#include "board.h"
#include "hw.h"
#include "nor.h"
#include "platform.h"
#include "ui.h"

extern int detailLevel;

/* The engine starts its title loop and attract demo unless autostart is set,
   in which case D_DoomMain goes straight into the level. Only E1M1 is wanted
   here, so neither the title nor the demo is worth the textures they drag in.
   All four are plain globals from doomstat.h; declared here so this file does
   not have to pull the engine headers in. */
extern unsigned int autostart;
extern int startskill, startepisode, startmap;
#define SK_MEDIUM 2
/* 1 builds a measuring firmware: the attract demo runs instead of the direct
   start, because the demo is the only workload that provably walks the level.
   Injected button events do not reach the engine the way a real press does. */
#define MEASURE_DEMO 0

/* Portrait layout. The content area is y 0..153; below that sits the touch
   button grid from lcd.c, which stays on the glass in every screen. */
#define HDR_H    40
#define CARD_X   12
#define CARD_W   216
#define CARD_H   24
#define CARD_R   7
#define CARD_Y0  42
#define CARD_DY  26
#define STATUS_Y 146
#define NITEM    3

/* ---- Start screen in the style of the device this board came from ----
   The blue bar on top, under it the light display area with the framed result
   window. The entry appears as a symbol in that window, not as a list: a test
   shows a result, not four lines. */
#define LCD_BG   0xDF3Cu   /* blasses Anzeigegruen */


#define LCD_INK  0x2124u   /* text and frames */
#define LCD_DIM  0x8C71u
#define BAR_HI   0x0AF5u   /* the brand's blue */
#define BAR_LO   0x0231u
/* ---- The test stick ----
   The start screen is the device this board came from: a stick lying across
   the display. The blue cap on the left, the absorbent tip on the right, and
   between them the result window with its two lines, control and test. What
   used to be there was a frame with a symbol in it, which could have been
   anything. */
#define STK_X    6
#define STK_Y    26
#define STK_W    (SCR_W - 2 * STK_X)
#define STK_H    72
#define CAP_W    58                 /* the blue cap on the left */
#define TIP_X    (STK_X + STK_W - 36)   /* the tip on the right */
#define WIN_X    72
#define WIN_Y    33
#define WIN_W    120
#define WIN_H    58
#define LIN_C    82                 /* Kontrollinie */
#define LIN_T    96                /* Testlinie */
#define LIN_W    7
#define LIN_Y    42
#define LIN_H    33
#define C_LINE   0x2A9Bu            /* the blue of the lines */
#define C_TIP    0xDEDBu            /* the tip, a little cooler than the housing */
/* The ground the stick lies on. Not white: a white stick on white ground is
   just an outline. */
#define PNL_HI   0xC618u
#define PNL_LO   0x8410u
#define SYM_CX   152
#define SYM_CY   61

/* The list under the window. The start screen used to show only the selected
   entry, which made paging feel like guesswork because nothing showed what
   came next. Now all three are there with the selected one inverted, and
   since there are only three it needs no scrolling window, just three
   rows. */
#define ROW_X    26
#define ROW_W    (SCR_W - 2 * ROW_X)
#define ROW_Y0   113
#define ROW_DY   12
#define ROW_H    11
/* The bar starts its edge at 150, not at SCR_BAR_Y -- nothing here draws
   below that. */

#define C_BACK   0x0000u
#define C_DIM    0x8410u
#define C_IDLE   0x1082u
#define C_IDLEB  0x2945u
#define C_IDLET  0xA534u

/* ---- Strings, German and English ----
   Switched in the settings; the choice lives on the board page and survives a
   restart. Both columns sit side by side in ONE table, so that a missing
   translation shows while reading and not only when somebody switches. The
   count holds them together: anyone who adds one row and forgets the other
   does not get past the _Static_assert at the end.

   The strings are checked for width (src/tools/textfit.py): 240 px for a full
   row, 208 inside a card, 188 for a row of the start screen. English is
   usually shorter; German is the tight case. */
enum {
    T_OFF, T_ON, T_BACK, T_SAVED, T_FLASHERR,
    T_STICKTEST, T_N_POS, T_N_RUN, T_N_OFF, T_REL_SRV, T_REL_SEL,
    T_SERVICE, T_TOUCHCAL, T_SETCLOCK, T_SENSOR, T_SETTINGS, T_H_NEXTSEL,
    T_SLEEP, T_BRIGHT, T_SOUND, T_LANG, T_LANGNAME, T_SAVEBACK, T_H_NEXTCHG, T_MIN,
    T_H_ARROWS, T_H_FIELD,
    T_MEASURE_B, T_CALIB_B, T_NOTCAL, T_CALIBRATED, T_HEADEMPTY, T_FAILED,
    T_SEEKING, T_MEASURING,
    T_CALIBRATE, T_TAPCROSSES, T_TOOCLOSE, T_UNUSABLE, T_CHECK, T_TAPCENTRE,
    T_MISSED, T_NOTHINGSAVED,
    T_PREGNANCY, T_INSERT, T_H_FIREMEAS, T_NOSTICK, T_LINE, T_NOLINE,
    T_NOCAL2, T_NOVERDICT,
    T_N
};

static const char *const txt[][2] = {
    /* deutsch                          englisch */
    {"AUS",                             "OFF"},
    {"AN",                              "ON"},
    {"ZURUECK",                         "BACK"},
    {"GESPEICHERT",                     "SAVED"},
    {"FLASH FEHLER",                    "FLASH ERROR"},
    {"STICK TEST",                      "STICK TEST"},
    {"SCHWANGER",                       "PREGNANT"},
    {"MESSUNG LAEUFT",                  "TEST RUNNING"},
    {"GERAET AUSSCHALTEN",              "TURN DEVICE OFF"},
    {"LOSLASSEN: WARTUNG",              "RELEASE: SERVICE"},
    {"LOSLASSEN: WAEHLEN",              "RELEASE: SELECT"},
    {"WARTUNG",                         "SERVICE"},
    {"TOUCH KALIBRIEREN",               "TOUCH CALIBRATION"},
    {"UHR STELLEN",                     "SET CLOCK"},
    {"LESEKOPF",                        "SENSOR"},
    {"EINSTELLUNGEN",                   "SETTINGS"},
    {"KURZ WEITER  LANG WAEHLEN",       "SHORT NEXT  LONG SELECT"},
    {"RUHEZEIT",                        "SLEEP"},
    {"HELLIGKEIT",                      "BRIGHTNESS"},
    {"TON",                             "SOUND"},
    {"SPRACHE",                         "LANGUAGE"},
    {"DEUTSCH",                         "ENGLISH"},
    {"SICHERN UND ZURUECK",             "SAVE AND BACK"},
    {"KURZ WEITER  LANG AENDERN",       "SHORT NEXT  LONG CHANGE"},
    {"MIN",                             "MIN"},
    {"PFEILE AENDERN  FIRE SICHERT",    "ARROWS CHANGE  FIRE SAVES"},
    {"KURZ FELD  LANG SICHERT",         "SHORT FIELD  LONG SAVES"},
    {"MESSEN",                          "MEASURE"},
    {"KALIBRIEREN",                     "CALIBRATE"},
    {"NICHT KALIBRIERT",                "NOT CALIBRATED"},
    {"KALIBRIERT",                      "CALIBRATED"},
    {"KOPF MUSS LEER SEIN",             "HEAD MUST BE EMPTY"},
    {"FEHLGESCHLAGEN",                  "FAILED"},
    {"SUCHE ARBEITSPUNKT ...",          "FINDING SETPOINT ..."},
    {"MESSE ...",                       "MEASURING ..."},
    {"KALIBRIEREN",                     "CALIBRATION"},
    {"KREUZE DER REIHE ANTIPPEN",  "TAP THE CROSSES IN ORDER"},
    {"ZU DICHT",                        "TOO CLOSE"},
    {"UNBRAUCHBAR",                     "UNUSABLE"},
    {"PROBE",                           "CHECK"},
    {"MITTE ANTIPPEN",                  "TAP THE CENTRE"},
    {"DANEBEN",                         "MISSED"},
    {"NICHTS GESPEICHERT",              "NOTHING SAVED"},
    {"SCHWANGERSCHAFT",                 "PREGNANCY"},
    {"Stick einlegen",                  "Insert stick"},
    {"FIRE misst, MENU zurueck",        "FIRE measures, MENU back"},
    {"KEIN STICK",                      "NO STICK"},
    {"LINIE DA",                        "LINE FOUND"},
    {"KEINE LINIE",                     "NO LINE"},
    {"Kalibrierung fehlt",              "Not calibrated"},
    {"Rohwerte, kein Urteil",           "Raw values, no verdict"},
};
_Static_assert(sizeof txt / sizeof txt[0] == T_N, "eine Sprache fehlt eine Zeile");

#define T(id) (txt[id][board_set.lang ? 1 : 0])

static void header(const char *title, const char *over)
{
    board_fill(0, 0, SCR_W, SCR_UI_H, C_BACK);
    board_vgrad(0, 0, SCR_W, HDR_H - 2, 0x100Au, 0x0000u);
    if (over)
        board_text_c(2, 0x6B4Du, 0x0000u, 1, over);
    board_text_c(12, 0xFFFFu, 0x0000u, 3, title);
    board_fill(0, HDR_H - 2, SCR_W, 2, 0xFD20u);
    board_doom_keys = 0;   /* the menu owns the glass again */
    board_draw_bar();
}

static void banner(const char *sub)
{
    header("DOOM", "CLEARBLUE");
    if (sub)
        board_text_c(CARD_Y0, 0xFFE0u, 0x0000u, 5, sub);
}

/* 3000 Hz, because that is what the stock firmware uses: its tim5_ch2_pwm50
   sets the period to Timerclock / 3000. A piezo is far quieter off resonance,
   and the earlier 1200..2400 Hz were guesses. */
static int pressed(void)
{
    int ev;
    board_idle_check();        /* idle time up? then power off */
    /* Holding MENU used to power off here. That no longer fits together:
       MENU leads into the service screen from the start screen, and both on
       one button means a press held slightly too long switches the device
       off. Powering off goes through the OFF entry and the idle time; in the
       game, holding stays. */
    ev = plat_event();
    if (ev < 0 || (ev & EV_PRESS) == 0)
        return -1;
    ev &= 7;
    board_key_flash((unsigned)ev, 1);
    board_beep(3000u, 20u);
    plat_delay_ms(70u);
    board_key_flash((unsigned)ev, 0);
    return ev;
}

/* 30 and not 34: board_set grew by the brightness field, and the core is
   full to the byte. The longest line here is 29 characters. */
static char bench_s[30];

static void bench_once(void)
{
    uint8_t buf[64];
    uint32_t t, a, i;
    if (bench_s[0])
        return;
    t = plat_ms();
    for (i = 0; i < 16u; i++)
        nor_read(i * 2048u, buf, 64u);
    a = plat_ms() - t;
    /* What is measured is a full redraw of the start screen rather than a
       black full screen: the same measure of the panel, but it does not erase
       what is currently visible. This very line used to wipe the start screen
       away, leaving the glass black for the rest of the start-up instead of
       showing something.
       The start-up time goes into the same buffer: a variable of its own
       would be four bytes of BSS, and the core is full to four bytes. */
    t = plat_ms();
    board_boot_begin();
    plat_fmt(bench_s, (int)sizeof bench_s, "16blk %ums ui %ums boot %ums",
             (unsigned)a, (unsigned)(plat_ms() - t), (unsigned)plat_ms());
}


/* Filled triangle, point towards dir: 0 up, 1 down. Row by row, so it needs
   no buffer. */
static void tri(int cx, int cy, int w, int h, int dir, uint16_t c)
{
    int i;
    for (i = 0; i < h; i++) {
        int half = (w / 2) * (dir ? i : h - 1 - i) / (h - 1);
        board_fill(cx - half, cy + i, 2 * half + 1, 1, c);
    }
}

/* The test's plus sign: two bars, as wide as actually reads on the glass. */
static void sym_plus(int cx, int cy, uint16_t c)
{
    board_fill(cx - 20, cy - 5, 41, 11, c);
    board_fill(cx - 5, cy - 20, 11, 41, c);
}


/* Hourglass, the original's wait symbol. phase 1 leaves the sand at the
   bottom, phase 0 at the top. */
static void sym_glass(int cx, int cy, int phase, uint16_t c, uint16_t bg)
{
    board_fill(cx - 9, cy - 16, 19, 3, c);
    board_fill(cx - 9, cy + 13, 19, 3, c);
    tri(cx, cy - 12, 17, 12, 1, c);
    tri(cx, cy + 1, 17, 12, 0, c);
    if (phase)
        tri(cx, cy - 10, 11, 8, 1, bg);
    else
        tri(cx, cy + 4, 11, 8, 0, bg);
}


/* The symbol for powering off: a ring with a gap and a bar. */
static void sym_power(int cx, int cy, uint16_t c, uint16_t bg)
{
    board_card(cx - 18, cy - 18, 37, 37, 18, c, c);
    board_card(cx - 12, cy - 12, 25, 25, 12, bg, bg);
    board_fill(cx - 5, cy - 21, 11, 13, bg);
    board_fill(cx - 3, cy - 19, 7, 19, c);
}

/* Doom is the positive result, the stick test is a measurement in progress.
   The hourglass is the original's wait symbol and keeps running as long as it
   is on screen. */
static void draw_symbol(int sel, int phase)
{
    board_fill(SYM_CX - 24, SYM_CY - 22, 49, 46, LCD_BG);
    if (sel == 0)
        sym_plus(SYM_CX, SYM_CY, 0xF800u);
    else if (sel == 1)
        sym_glass(SYM_CX, SYM_CY, phase, LCD_INK, LCD_BG);
    else
        sym_power(SYM_CX, SYM_CY, LCD_INK, LCD_BG);
}

/* The clock in the blue bar. With the clock unset it shows that it is unset
   rather than an invented time. */
/* Background for text. Both surfaces of this device are gradients, and from
   scale 2 up the font blends with whatever the caller names as background. A
   fixed colour gave every glyph a little box -- visible with the old bitmap
   font, a halo with the antialiased one. Here every row takes the colour that
   really lies there. Text inside a card stays with the flat board_text_c:
   there the background is flat. */
static uint16_t panel_bg(int y) { return board_grad_at(y, 26, SCR_UI_H - 26, 0xFFFFu, LCD_BG); }
static uint16_t bar_bg(int y)   { return board_grad_at(y, 0, 24, BAR_HI, BAR_LO); }

/* The row the background colour is taken from: the middle of the text. Scale
   5 is the small antialiased size, not five times anything. */
static int txt_mid(int scale)
{
    return scale == 1 ? 4 : scale == 5 ? 5 : 7 * scale / 2;
}

static int ui_text_c(int y, uint16_t fg, int scale, const char *s)
{
    return board_text_c(y, fg, panel_bg(y + txt_mid(scale)), scale, s);
}

static int ui_bar_c(int y, uint16_t fg, int scale, const char *s)
{
    return board_text_c(y, fg, bar_bg(y + txt_mid(scale)), scale, s);
}

static void menu_clock(void)
{
    char line[8];
    dmc_time_t t;
    if (board_rtc_valid()) {
        board_rtc_civil(board_rtc_get(), &t);
        plat_fmt(line, (int)sizeof line, "%02u:%02u", (unsigned)t.hour, (unsigned)t.min);
    } else {
        plat_fmt(line, (int)sizeof line, "--:--");
    }
    /* It used to be scale 1 on a black box, which on the blue bar was a dark
       patch with small text in it. Now it is as large as the wordmark and on
       the colour the bar has at that point. */
    board_text(SCR_W - 8 - board_text_w(2, line), 5, 0xFFFFu, bar_bg(13), 2, line);
}

/* The clock sits on the right and the wordmark has to stay inside what is
   left, or the two collide. The clock's width is fixed: "00:00" is as wide as
   any other time. */
#define CLK_W (board_text_w(2, "00:00") + 8)

static void menu_title(void)
{
    int w = board_text_w(2, "clearblue");
    int x = (SCR_W - CLK_W - w) / 2;
    if (x < 2)
        x = 2;
    /* A shadow under the text. White on blue does not carry otherwise, and
       the wordmark is the first thing anyone sees. */
    board_text(x + 1, 6, 0x0188u, bar_bg(14), 2, "clearblue");
    board_text(x, 5, 0xFFFFu, bar_bg(13), 2, "clearblue");
}

static const uint8_t note_id[NITEM] = {T_N_POS, T_N_RUN, T_N_OFF};

/* "DOOM" is in no table: a proper name is not translated. What used to stand
   for it was T_N in an id table -- an index exactly one past the end of that
   table, which was never read only because the caller caught it first. That
   is not safety, that is luck. */
static const char *menu_item(int i)
{
    return i == 1 ? T(T_STICKTEST) : i == 2 ? T(T_OFF) : "DOOM";
}

/* One row of the list. msg replaces the name of the selected row, so what
   releasing will do stands exactly where the selection is and not in a footer
   nobody looks at. */
static void menu_row(int i, int sel, const char *msg, uint16_t fill)
{
    int y = ROW_Y0 + i * ROW_DY;
    int on = (i == sel);
    uint16_t bg = on ? fill : LCD_BG;
    board_card(ROW_X, y, ROW_W, ROW_H, 5, bg, LCD_DIM);
    board_text_c(y + 1, on ? 0xFFFFu : LCD_INK, bg, 5,
                 (msg && on) ? msg : menu_item(i));
}

static void menu_rows(int sel)
{
    int i;
    for (i = 0; i < NITEM; i++)
        menu_row(i, sel, 0, LCD_INK);
}

/* ---- Start-up screen ----
   The same picture as the start menu, only without the list and without the
   clock (the real-time clock is not running yet at this point). Where the
   middle row will later be, a progress bar grows: that way the move into the
   menu leaves everything already on screen in place and only changes what has
   to change.

   It is drawn as soon as the panel is up, and the backlight stays off until
   then. The glass used to glow white for the whole start-up. */
static void draw_stick(void);
static void draw_lines(int c_on, int t_on);

void board_boot_begin(void)
{
    board_vgrad(0, 26, SCR_W, SCR_UI_H - 26, PNL_HI, PNL_LO);
    board_vgrad(0, 0, SCR_W, 24, BAR_HI, BAR_LO);
    board_fill(0, 24, SCR_W, 2, 0xFFFFu);
    menu_title();
    draw_stick();
    /* Nothing is decided during start-up: only the control line. */
    draw_lines(1, 0);
    sym_glass(SYM_CX, SYM_CY, 0, LCD_INK, LCD_BG);
    board_card(ROW_X, ROW_Y0 + ROW_DY, ROW_W, ROW_H, 5, LCD_BG, LCD_DIM);
    board_draw_bar();
}

void board_boot_step(int pct)
{
    int w = (ROW_W - 6) * (pct < 0 ? 0 : pct > 100 ? 100 : pct) / 100;
    if (w > 0)
        board_fill(ROW_X + 3, ROW_Y0 + ROW_DY + 3, w, ROW_H - 6, BAR_HI);
}

/* The two lines in the window. Strong: the line is there, blue and solid;
   otherwise it is only hinted at, the way a test line looks before it has
   come up. */
static void draw_lines(int c_on, int t_on)
{
    board_fill(LIN_C, LIN_Y, LIN_W, LIN_H, c_on ? C_LINE : 0xCE79u);
    board_fill(LIN_T, LIN_Y, LIN_W, LIN_H, t_on ? C_LINE : 0xCE79u);
    /* The window's labels, as on the original: C for control, T for test. */
    board_text(LIN_C, LIN_Y + LIN_H + 2, LCD_DIM, LCD_BG, 1, "C");
    board_text(LIN_T, LIN_Y + LIN_H + 2, LCD_DIM, LCD_BG, 1, "T");
}

/* The stick itself. All of it is outline: shadow, body, cap, tip, then the
   recessed window. */
static void draw_stick(void)
{
    int i;
    /* Shadow, then the white body with a gradient from top to bottom -- an
       area in one colour looks pasted on. */
    board_card(STK_X + 2, STK_Y + 3, STK_W, STK_H, 16, 0x6B4Du, 0x6B4Du);
    board_vcard(STK_X, STK_Y, STK_W, STK_H, 16, 0xFFFFu, 0xD69Au, 0x8410u);
    /* The cap: round to the left, straight to the right. A rounded rectangle
       gives four round corners, so the right half is filled back in square --
       with the same gradient, or the seam shows. */
    board_vcard(STK_X, STK_Y, CAP_W, STK_H, 16, BAR_HI, BAR_LO, 0x0210u);
    board_vgrad(STK_X + CAP_W - 20, STK_Y + 1, 20, STK_H - 2, BAR_HI, BAR_LO);
    for (i = 0; i < 3; i++)
        board_fill(STK_X + 8, STK_Y + 7 + i, CAP_W - 22, 1,
                   board_grad_at(i, 0, 3, 0x9EFFu, BAR_HI));
    /* Ridges: a cap without a grip is just a blue patch. */
    for (i = 0; i < 4; i++) {
        int x = STK_X + 14 + 8 * i;
        board_fill(x, STK_Y + 18, 2, STK_H - 36, 0x0210u);
        board_fill(x + 2, STK_Y + 18, 1, STK_H - 36, 0x2C9Fu);
    }
    /* The absorbent tip, cooler than the housing and with a joint where it
       enters the body. */
    board_vcard(TIP_X, STK_Y + 5, STK_W + STK_X - TIP_X, STK_H - 10, 10,
                0xF7BEu, C_TIP, 0x9CD3u);
    board_vgrad(TIP_X, STK_Y + 6, 12, STK_H - 12, 0xF7BEu, C_TIP);
    board_fill(TIP_X - 2, STK_Y + 8, 2, STK_H - 16, 0x8410u);
    /* The window: two cards inside each other give the thick frame that
       board_card, with its single pixel edge, cannot. */
    board_card(WIN_X + 1, WIN_Y + 2, WIN_W, WIN_H, 10, 0x9CD3u, 0x9CD3u);
    board_card(WIN_X, WIN_Y, WIN_W, WIN_H, 10, LCD_INK, LCD_INK);
    board_card(WIN_X + 3, WIN_Y + 3, WIN_W - 6, WIN_H - 6, 8, LCD_BG, LCD_DIM);
}

static void menu_draw(int sel)
{
    board_doom_keys = 0;              /* the menu owns the glass again */
    board_vgrad(0, 26, SCR_W, SCR_UI_H - 26, PNL_HI, PNL_LO);
    board_vgrad(0, 0, SCR_W, 24, BAR_HI, BAR_LO);
    board_fill(0, 24, SCR_W, 2, 0xFFFFu);
    menu_title();
    menu_clock();
    draw_stick();
    /* For DOOM the result is positive: both lines. During the stick test a
       measurement is running, so only the control line. For OFF, nothing. */
    draw_lines(sel != 2, sel == 0);
    draw_symbol(sel, 0);
    /* The result stands under the stick, white on the ground. */
    board_text_c(102, 0xFFFFu, board_grad_at(106, 26, SCR_UI_H - 26, PNL_HI, PNL_LO),
                 5, T(note_id[sel]));
    menu_rows(sel);
    board_draw_bar();
}

static int line_seen(const board_opt_t *o)
{
    int i, d, mx = 0, mn = 10000;
    for (i = 0; i < 5; i++) {
        d = (int)o->zone_lo[i] - (int)o->zone_hi[i];
        if (d < 0)
            d = -d;
        if (d > mx)
            mx = d;
        if (d < mn)
            mn = d;
    }
    return mx > mn + 40 && mx > 80;
}

static void test_screen(void)
{
    board_opt_t o;
    char line[48];
    int i;
    header("TEST", T(T_PREGNANCY));
    board_text_c(44, 0xFFFFu, C_BACK, 5, T(T_INSERT));
    board_text_c(56, C_DIM, C_BACK, 5, T(T_H_FIREMEAS));
    board_card(CARD_X, 68, CARD_W, 32, CARD_R, C_IDLE, C_IDLEB);
    board_opt_sweep();
    for (;;) {
        const char *res;
        uint16_t col, dark;
        int key = pressed();
        /* MENU is the back button everywhere -- this was the only screen
           where it was not. */
        if (key == BTN_HOLD || key == BTN_MODE || key == BTN_POWER)
            return;
        if (key != BTN_LIGHT) {
            plat_idle();
            continue;
        }
        board_opt_scan(&o);
        if (!o.present) {
            board_beep(2200u, 90u);
            res = T(T_NOSTICK);
            col = 0xFD20u;
            dark = 0x3940u;
        } else {
            board_beep(3000u, 40u);
            board_beep(3600u, 60u);
            if (line_seen(&o)) {
                res = T(T_LINE);
                col = 0x07E0u;
                dark = 0x01E0u;
            } else {
                res = T(T_NOLINE);
                col = 0x07FFu;
                dark = 0x01E7u;
            }
        }
        board_card(CARD_X, 68, CARD_W, 32, CARD_R, dark, col);
        board_text((SCR_W - board_text_w(2, res)) / 2, 76, 0xFFFFu, dark, 2, res);

        plat_fmt(line, (int)sizeof line, "PA6 %4u  PA7 %4u", (unsigned)o.pa6, (unsigned)o.pa7);
        board_text_c(106, 0xFFFFu, C_BACK, 1, line);
        plat_fmt(line, (int)sizeof line, "%4u %4u %4u %4u %4u",
                 (unsigned)o.zone_hi[0], (unsigned)o.zone_hi[1], (unsigned)o.zone_hi[2],
                 (unsigned)o.zone_hi[3], (unsigned)o.zone_hi[4]);
        board_text_c(118, 0xFFFFu, C_BACK, 1, line);
        for (i = 0; i < 5; i++) {
            int d = (int)o.zone_lo[i] - (int)o.zone_hi[i];
            if (d < 0)
                d = -d;
            o.zone_lo[i] = (uint16_t)d;
        }
        plat_fmt(line, (int)sizeof line, "d %4u %4u %4u %4u %4u",
                 (unsigned)o.zone_lo[0], (unsigned)o.zone_lo[1], (unsigned)o.zone_lo[2],
                 (unsigned)o.zone_lo[3], (unsigned)o.zone_lo[4]);
        board_text_c(130, 0x07FFu, C_BACK, 1, line);
        /* This row used to be fixed text saying the calibration was missing,
           even right after calibrating. That reads like a bug and was one. Now
           it says what is the case: without calibration it is missing, with
           calibration these are raw values and no verdict. */
        board_text_c(144, board_set.opt_ok ? 0x8C71u : 0xFD20u, C_BACK, 5,
                     T(board_set.opt_ok ? T_NOVERDICT : T_NOCAL2));
    }
}


/* The board's button hangs on PA0 and pulls it high. Measured, not guessed:
   the device watched every pin this board neither drives nor has on a bus,
   every 50 ms from the start screen, and reported the one that moved. PF7 from
   the key list in platform.h cannot be it: the 100-pin package has no port
   F at all. */

/* ---- Touch calibration ----
   Two points are enough for a linear mapping per axis. Then the proof: a third
   point is evaluated with the freshly computed calibration, and only if that
   one lands does it go into flash. A calibration found to be wrong only after
   saving would otherwise cost the device, because the device is operated
   through this glass. */
#define CAL_A  24
#define CAL_B  (SCR_W - 24)
#define CAL_C  48
#define CAL_D  (SCR_H - 48)

static void cross(int x, int y, uint16_t c)
{
    board_fill(x - 14, y - 1, 29, 3, c);
    board_fill(x - 1, y - 14, 3, 29, c);
    board_card(x - 7, y - 7, 15, 15, 7, 0x0000u, c);
}

static int cal_point(int x, int y, uint32_t *rx, uint32_t *ry)
{
    cross(x, y, 0x07E0u);
    if (!board_touch_point(rx, ry, 20000u)) {
        cross(x, y, 0x0000u);
        return 0;
    }
    cross(x, y, 0x0000u);
    cross(x, y, 0x8410u);
    board_beep(2600u, 40u);
    return 1;
}

static void touch_cal(void)
{
    uint32_t ax, ay, bx, by, cx, cy;
    int x0, x1, y0, y1, sx, sy;
    char line[40];
    board_doom_keys = 0;
    board_fill(0, 0, SCR_W, SCR_H, 0x0000u);
    board_text_c(8, 0xFFFFu, 0x0000u, 2, T(T_CALIBRATE));
    board_text_c(28, 0x8410u, 0x0000u, 5, T(T_TAPCROSSES));
    if (!cal_point(CAL_A, CAL_C, &ax, &ay) || !cal_point(CAL_B, CAL_D, &bx, &by))
        return;
    if (bx <= ax + 200u || by <= ay + 200u) {
        board_text_c(SCR_H / 2, 0xF800u, 0x0000u, 2, T(T_TOOCLOSE));
        plat_delay_ms(1500);
        return;
    }
    /* Extrapolate from the two points to the edges of the screen. */
    x0 = (int)ax - CAL_A * ((int)bx - (int)ax) / (CAL_B - CAL_A);
    x1 = x0 + (SCR_W - 1) * ((int)bx - (int)ax) / (CAL_B - CAL_A);
    y0 = (int)ay - CAL_C * ((int)by - (int)ay) / (CAL_D - CAL_C);
    y1 = y0 + (SCR_H - 1) * ((int)by - (int)ay) / (CAL_D - CAL_C);
    if (x1 <= x0 + 300 || y1 <= y0 + 300) {
        board_text_c(SCR_H / 2, 0xF800u, 0x0000u, 2, T(T_UNUSABLE));
        plat_delay_ms(1500);
        return;
    }
    board_set.tx0 = (uint16_t)(x0 < 0 ? 0 : x0);
    board_set.tx1 = (uint16_t)(x1 > 4095 ? 4095 : x1);
    board_set.ty0 = (uint16_t)(y0 < 0 ? 0 : y0);
    board_set.ty1 = (uint16_t)(y1 > 4095 ? 4095 : y1);

    /* The proof: the third point is mapped with the new values. */
    board_fill(0, 0, SCR_W, SCR_H, 0x0000u);
    board_text_c(8, 0xFFFFu, 0x0000u, 2, T(T_CHECK));
    board_text_c(28, 0x8410u, 0x0000u, 5, T(T_TAPCENTRE));
    if (!cal_point(SCR_W / 2, SCR_H / 2, &cx, &cy))
        return;
    sx = ((int)cx - (int)board_set.tx0) * (SCR_W - 1)
         / ((int)board_set.tx1 - (int)board_set.tx0);
    sy = ((int)cy - (int)board_set.ty0) * (SCR_H - 1)
         / ((int)board_set.ty1 - (int)board_set.ty0);
    plat_fmt(line, (int)sizeof line, "TREFFER %d %d", sx, sy);
    board_text_c(SCR_H / 2 + 40, 0x8410u, 0x0000u, 1, line);
    if (sx < SCR_W / 2 - 28 || sx > SCR_W / 2 + 28
        || sy < SCR_H / 2 - 36 || sy > SCR_H / 2 + 36) {
        board_text_c(SCR_H / 2 + 60, 0xF800u, 0x0000u, 2, T(T_MISSED));
        board_text_c(SCR_H / 2 + 80, 0x8410u, 0x0000u, 5, T(T_NOTHINGSAVED));
        board_beep(1200u, 200u);
        plat_delay_ms(2000);
        return;
    }
    board_set.touch_ok = 1;
    board_touch_apply();
    if (board_set_save(&board_set, sizeof board_set, BOARD_SET_VERSION) == 0) {
        board_text_c(SCR_H / 2 + 60, 0x07E0u, 0x0000u, 2, T(T_SAVED));
        board_beep(3000u, 120u);
    } else {
        board_text_c(SCR_H / 2 + 60, 0xF800u, 0x0000u, 2, T(T_FLASHERR));
    }
    plat_delay_ms(1500);
}

/* ---- Setting the clock ----
   Five fields, two rows. On the glass, LEFT and RGHT pick the field, BACK and
   FWD change it, FIRE saves and MENU discards. The board's button can do it
   alone: short moves on, long saves. */
static const uint8_t fld_x[5] = {0, 5, 8, 0, 3};   /* character in its row */
static const uint8_t fld_w[5] = {4, 2, 2, 2, 2};
static const uint8_t fld_ln[5] = {0, 0, 0, 1, 1};

static int days_in(int y, int m)
{
    static const uint8_t d[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0))
        return 29;
    return d[m - 1];
}

/* Width of a piece of s: n characters starting at from. */
static int span_w(const char *s, int from, int n, int scale)
{
    char t[12];
    int i;
    for (i = 0; i < n && i < (int)sizeof t - 1 && s[from + i]; i++)
        t[i] = s[from + i];
    t[i] = 0;
    return board_text_w(scale, t);
}

static void clock_draw(const dmc_time_t *t, int f)
{
    char a[16], b[8];
    int ln, x0, w;
    plat_fmt(a, (int)sizeof a, "%04u-%02u-%02u",
             (unsigned)t->year, (unsigned)t->mon, (unsigned)t->day);
    plat_fmt(b, (int)sizeof b, "%02u:%02u", (unsigned)t->hour, (unsigned)t->min);
    board_fill(0, 44, SCR_W, 70, LCD_BG);
    board_text_c(48, LCD_INK, LCD_BG, 2, a);
    board_text_c(78, LCD_INK, LCD_BG, 3, b);
    /* A bar under the field the buttons are changing. Measured, not
       calculated: since the font became proportional, "2026" and "12" are no
       longer four and two equally wide cells. What stood here was
       fld_x[f] * 16, and the bar sat under half the row. */
    ln = fld_ln[f];
    {
        const char *t = ln == 0 ? a : b;
        int sc = ln == 0 ? 2 : 3;
        x0 = (SCR_W - board_text_w(sc, t)) / 2 + span_w(t, 0, fld_x[f], sc);
        w = span_w(t, fld_x[f], fld_w[f], sc);
        board_fill(x0, ln == 0 ? 66 : 104, w, 3, 0xF800u);
    }
}

static void clock_bump(dmc_time_t *t, int f, int d)
{
    if (f == 0)
        t->year = (uint16_t)(t->year + d < 2000 ? 2000 : (t->year + d > 2099 ? 2099 : t->year + d));
    else if (f == 1)
        t->mon = (uint8_t)((t->mon - 1 + 12 + d) % 12 + 1);
    else if (f == 2)
        t->day = (uint8_t)((t->day - 1 + days_in(t->year, t->mon) + d)
                           % days_in(t->year, t->mon) + 1);
    else if (f == 3)
        t->hour = (uint8_t)((t->hour + 24 + d) % 24);
    else
        t->min = (uint8_t)((t->min + 60 + d) % 60);
    if (t->day > days_in(t->year, t->mon))
        t->day = (uint8_t)days_in(t->year, t->mon);
}

static void clock_screen(void)
{
    dmc_time_t t;
    int f = 0, down_was = 0;
    uint32_t t0 = 0;
    board_doom_keys = 0;
    board_vgrad(0, 26, SCR_W, SCR_UI_H - 26, 0xFFFFu, LCD_BG);
    board_vgrad(0, 0, SCR_W, 24, BAR_HI, BAR_LO);
    board_fill(0, 24, SCR_W, 2, 0xFFFFu);
    ui_bar_c(5, 0xFFFFu, 2, T(T_SETCLOCK));
    ui_text_c(122, LCD_DIM, 5, T(T_H_ARROWS));
    ui_text_c(134, LCD_DIM, 5, T(T_H_FIELD));
    /* With the clock unset, start at 2026-01-01 00:00 rather than at some
       counter value left behind by the stock firmware. */
    board_rtc_civil(board_rtc_valid() ? board_rtc_get() : 820540800u, &t);
    t.sec = 0;
    clock_draw(&t, f);
    board_draw_bar();
    for (;;) {
        int key = pressed();
        int down = board_key_down();
        if (down && !down_was)
            t0 = plat_ms();
        if (!down && down_was) {
            if (plat_ms() - t0 >= 600u) {
                board_rtc_set(board_rtc_secs(&t));
                board_beep(3000u, 120u);
                return;
            }
            f = (f + 1) % 5;
            clock_draw(&t, f);
        }
        down_was = down;
        if (key < 0) {
            plat_idle();
            continue;
        }
        if (key == BTN_POWER)
            return;
        if (key == BTN_MODE)
            f = (f + 4) % 5;
        else if (key == BTN_SAVE)
            f = (f + 1) % 5;
        else if (key == BTN_VA)
            clock_bump(&t, f, 1);
        else if (key == BTN_HOLD)
            clock_bump(&t, f, -1);
        else if (key == BTN_LIGHT) {
            board_rtc_set(board_rtc_secs(&t));
            board_beep(3000u, 120u);
            return;
        }
        clock_draw(&t, f);
    }
}

/* ---- Strip reader ----
   Three rows, and no more are needed: measure, calibrate, back. Calibration
   used to hang on holding the board button, which nobody guesses, and on the
   glass alone it was not possible at all.

   Calibrating means: find the DAC's working point and record what the seven
   channels deliver on an EMPTY head. board_opt_ratios computes the two ratios
   against those values later. That is why the warning appears as soon as the
   row is selected: calibrated with a strip in place, the device measures
   against the wrong zero from then on. */
#define OPT_N   3
#define OPT_Y0  90
#define OPT_DY  18
#define OPT_H   16

static void opt_draw(const int16_t v[7], int measured, int sel)
{
    static const uint8_t it[OPT_N] = {T_MEASURE_B, T_CALIB_B, T_BACK};
    char line[40];
    int r012 = 0, r234 = 0, i;
    board_vgrad(0, 26, SCR_W, SCR_UI_H - 26, 0xFFFFu, LCD_BG);
    board_vgrad(0, 0, SCR_W, 24, BAR_HI, BAR_LO);
    board_fill(0, 24, SCR_W, 2, 0xFFFFu);
    ui_bar_c(5, 0xFFFFu, 2, T(T_SENSOR));
    if (board_set.opt_ok) {
        plat_fmt(line, (int)sizeof line, "%s   DAC1 %u", T(T_CALIBRATED),
                 (unsigned)board_set.opt_dac1);
        ui_text_c(30, LCD_INK, 5, line);
    } else {
        ui_text_c(30, 0xF800u, 5, T(T_NOTCAL));
    }
    if (measured) {
        /* Columns of digits: scale 1, the only font with equally wide cells --
           otherwise %4d does not line up. */
        plat_fmt(line, (int)sizeof line, "Z0 %4d  Z1 %4d  Z2 %4d", v[0], v[1], v[2]);
        ui_text_c(44, LCD_INK, 1, line);
        plat_fmt(line, (int)sizeof line, "Z3 %4d  Z4 %4d  C5 %4d", v[3], v[4], v[5]);
        ui_text_c(56, LCD_INK, 1, line);
        plat_fmt(line, (int)sizeof line, "STICK %4d", v[6]);
        ui_text_c(68, LCD_INK, 1, line);
    }
    if (sel == 1) {
        ui_text_c(80, 0xF800u, 5, T(T_HEADEMPTY));
    } else if (measured && board_set.opt_ok) {
        board_opt_ratios(board_set.opt_base, v, &r012, &r234);
        plat_fmt(line, (int)sizeof line, "V012 %5d   V234 %5d", r012, r234);
        ui_text_c(80, LCD_INK, 1, line);
    }
    for (i = 0; i < OPT_N; i++) {
        int y = OPT_Y0 + i * OPT_DY;
        board_card(16, y, SCR_W - 32, OPT_H, 8, i == sel ? LCD_INK : LCD_BG, LCD_DIM);
        board_text_c(y + 3, i == sel ? 0xFFFFu : LCD_INK,
                     i == sel ? LCD_INK : LCD_BG, 5, T(it[i]));
    }
    board_draw_bar();
}

/* Calibration, with a sanity check. If the search ends at the edge of its
   window or the reference returns nonsense, nothing is stored: a wrong zero is
   worse than none, because every measurement afterwards looks plausible and is
   wrong anyway. */
static int opt_calibrate(int16_t v[7])
{
    uint16_t pa6 = 0, vref = 0, dac;
    unsigned i;
    ui_text_c(80, LCD_INK, 5, T(T_SEEKING));
    dac = board_opt_find_dac1(&pa6, &vref);
    if (dac < 1020u || dac > 3400u || vref < 1200u || vref > 3000u)
        return 0;
    board_set.opt_dac1 = dac;
    board_set.opt_vref = vref;
    board_opt_read(dac, v);
    for (i = 0; i < 7u; i++)
        board_set.opt_base[i] = v[i];
    board_set.opt_ok = 1;
    return board_set_save(&board_set, sizeof board_set, BOARD_SET_VERSION) == 0;
}

static void opt_screen(void)
{
    int16_t v[7] = {0, 0, 0, 0, 0, 0, 0};
    int measured = 0, sel = 0, down_was = 0;
    uint32_t t0 = 0;
    board_doom_keys = 0;
    opt_draw(v, measured, sel);
    for (;;) {
        int key = pressed();
        int down = board_key_down();
        int go = -1;
        if (down && !down_was)
            t0 = plat_ms();
        if (!down && down_was) {
            /* The board button still does it alone: short pages on, long
               takes the selected row. */
            go = plat_ms() - t0 >= 600u ? sel : -1;
            if (go < 0) {
                sel = (sel + 1) % OPT_N;
                board_beep(2600u, 20u);
                opt_draw(v, measured, sel);
            }
        }
        down_was = down;
        if (key == BTN_POWER)
            return;
        if (key == BTN_HOLD || key == BTN_SAVE) {
            sel = (sel + 1) % OPT_N;
            opt_draw(v, measured, sel);
        } else if (key == BTN_VA || key == BTN_MODE) {
            sel = (sel + OPT_N - 1) % OPT_N;
            opt_draw(v, measured, sel);
        } else if (key == BTN_LIGHT) {
            go = sel;
        }
        if (go == 0) {
            ui_text_c(80, LCD_INK, 5, T(T_MEASURING));
            board_opt_read(board_set.opt_dac1, v);
            measured = 1;
            board_beep(2600u, 40u);
            opt_draw(v, measured, sel);
        } else if (go == 1) {
            if (opt_calibrate(v)) {
                measured = 1;
                board_beep(3000u, 120u);
                sel = 0;              /* danach will man messen */
                opt_draw(v, measured, sel);
            } else {
                board_beep(1600u, 200u);
                opt_draw(v, measured, sel);
                ui_text_c(80, 0xF800u, 5, T(T_FAILED));
                plat_delay_ms(1500);
                opt_draw(v, measured, sel);
            }
        } else if (go == 2) {
            return;
        }
        if (key < 0 && go < 0)
            plat_idle();
    }
}

/* ---- Settings ----
   How long the device stays awake with no input, how bright it is, whether it
   beeps, and which language. All of it lives on the board page and survives a
   restart. */
static const uint8_t standby_opt[6] = {0, 1, 2, 5, 10, 30};
/* Brightness in steps. Below 10 percent there is hardly anything left to read
   on this glass, so that is where it starts. */
static const uint8_t bl_opt[5] = {10, 25, 50, 75, 100};

static int bl_idx(void)
{
    int i;
    for (i = 0; i < 4; i++)
        if (board_set.bl_pct <= bl_opt[i])
            break;
    return i;
}

/* Label on the left, value on the right inside the same card: with a
   proportional font a column can no longer be built out of spaces, and lined
   up it looks better anyway. */
#define SET_N   5
#define SET_Y0  36
#define SET_DY  21
#define SET_H   18

static void set_row(int i, int sel, const char *label, const char *val)
{
    int y = SET_Y0 + i * SET_DY;
    uint16_t bg = i == sel ? LCD_INK : LCD_BG;
    uint16_t fg = i == sel ? 0xFFFFu : LCD_INK;
    board_card(16, y, SCR_W - 32, SET_H, 8, bg, LCD_DIM);
    board_text(26, y + 4, fg, bg, 5, label);
    if (val)
        board_text(SCR_W - 26 - board_text_w(5, val), y + 4, fg, bg, 5, val);
}

static void set_draw(int sel)
{
    char line[16];
    board_vgrad(0, 26, SCR_W, SCR_UI_H - 26, 0xFFFFu, LCD_BG);
    board_vgrad(0, 0, SCR_W, 24, BAR_HI, BAR_LO);
    board_fill(0, 24, SCR_W, 2, 0xFFFFu);
    ui_bar_c(5, 0xFFFFu, 2, T(T_SETTINGS));
    if (board_set.standby_min)
        plat_fmt(line, (int)sizeof line, "%u %s", (unsigned)board_set.standby_min, T(T_MIN));
    else
        plat_fmt(line, (int)sizeof line, "%s", T(T_OFF));
    set_row(0, sel, T(T_SLEEP), line);
    plat_fmt(line, (int)sizeof line, "%u %%", (unsigned)bl_opt[bl_idx()]);
    set_row(1, sel, T(T_BRIGHT), line);
    set_row(2, sel, T(T_SOUND), T(board_set.snd_on ? T_ON : T_OFF));
    set_row(3, sel, T(T_LANG), T(T_LANGNAME));
    set_row(4, sel, T(T_SAVEBACK), 0);
    ui_text_c(140, LCD_DIM, 5, T(T_H_NEXTCHG));
    board_draw_bar();
}

static void set_bump(int sel, int d)
{
    if (sel == 0) {
        int i;
        for (i = 0; i < 6; i++)
            if (standby_opt[i] == board_set.standby_min)
                break;
        i = (i + 6 + d) % 6;
        board_set.standby_min = standby_opt[i];
    } else if (sel == 1) {
        board_set.bl_pct = bl_opt[(bl_idx() + 5 + d) % 5];
        board_backlight(board_set.bl_pct);   /* sofort sehen, was man waehlt */
    } else if (sel == 2) {
        board_set.snd_on = (uint8_t)!board_set.snd_on;
        board_snd_enable(board_set.snd_on);
    } else if (sel == 3) {
        board_set.lang = (uint8_t)!board_set.lang;
    }
}

static void settings_screen(void)
{
    int sel = 0, down_was = 0;
    uint32_t t0 = 0;
    set_draw(sel);
    for (;;) {
        int key = pressed();
        int down = board_key_down();
        if (down && !down_was)
            t0 = plat_ms();
        if (!down && down_was) {
            if (plat_ms() - t0 >= 600u) {
                if (sel == SET_N - 1) {
                    board_set_save(&board_set, sizeof board_set, BOARD_SET_VERSION);
                    board_beep(3000u, 100u);
                    return;
                }
                set_bump(sel, 1);
            } else {
                sel = (sel + 1) % SET_N;
                board_beep(2600u, 20u);
            }
            set_draw(sel);
        }
        down_was = down;
        if (key == BTN_POWER) {
            board_set_save(&board_set, sizeof board_set, BOARD_SET_VERSION);
            return;
        }
        if (key == BTN_HOLD)
            sel = (sel + 1) % SET_N;
        else if (key == BTN_VA)
            sel = (sel + SET_N - 1) % SET_N;
        else if (key == BTN_SAVE)
            set_bump(sel, 1);
        else if (key == BTN_MODE)
            set_bump(sel, -1);
        else if (key == BTN_LIGHT) {
            if (sel == SET_N - 1) {
                board_set_save(&board_set, sizeof board_set, BOARD_SET_VERSION);
                board_beep(3000u, 100u);
                return;
            }
            set_bump(sel, 1);
        }
        if (key < 0)
            plat_idle();
        else
            set_draw(sel);
    }
}

/* ---- Service screen, reached with MENU or by holding the button ---- */
#define SRV_N 5

static void service_draw(int sel)
{
    static const uint8_t it[SRV_N] = {T_TOUCHCAL, T_SETCLOCK, T_SENSOR,
                                      T_SETTINGS, T_BACK};
    int i;
    board_vgrad(0, 26, SCR_W, SCR_UI_H - 26, 0xFFFFu, LCD_BG);
    board_vgrad(0, 0, SCR_W, 24, BAR_HI, BAR_LO);
    board_fill(0, 24, SCR_W, 2, 0xFFFFu);
    ui_bar_c(5, 0xFFFFu, 2, T(T_SERVICE));
    for (i = 0; i < SRV_N; i++) {
        int y = 36 + i * 21;
        board_card(16, y, SCR_W - 32, 18, 8, i == sel ? LCD_INK : LCD_BG, LCD_DIM);
        board_text_c(y + 4, i == sel ? 0xFFFFu : LCD_INK,
                     i == sel ? LCD_INK : LCD_BG, 5, T(it[i]));
    }
    ui_text_c(138, LCD_DIM, 5, T(T_H_NEXTSEL));
    board_draw_bar();
}

static void service_screen(void)
{
    int sel = 0, down_was = 0;
    uint32_t t0 = 0;
    service_draw(sel);
    for (;;) {
        int key = pressed();
        int down = board_key_down();
        if (down && !down_was)
            t0 = plat_ms();
        if (!down && down_was) {
            if (plat_ms() - t0 >= 600u) {
                if (sel == 0)
                    touch_cal();
                else if (sel == 1)
                    clock_screen();
                else if (sel == 2)
                    opt_screen();
                else if (sel == 3)
                    settings_screen();
                else
                    return;
                service_draw(sel);
            } else {
                sel = (sel + 1) % SRV_N;
                board_beep(2600u, 20u);
                service_draw(sel);
            }
        }
        down_was = down;
        if (key == BTN_POWER)
            return;
        if (key == BTN_HOLD || key == BTN_SAVE) {
            sel = (sel + 1) % SRV_N;
            service_draw(sel);
        } else if (key == BTN_VA || key == BTN_MODE) {
            sel = (sel + SRV_N - 1) % SRV_N;
            service_draw(sel);
        } else if (key == BTN_LIGHT) {
            if (sel == 0)
                touch_cal();
            else if (sel == 1)
                clock_screen();
            else if (sel == 2)
                opt_screen();
            else if (sel == 3)
                settings_screen();
            else
                return;
            service_draw(sel);
        }
        if (key < 0)
            plat_idle();
    }
}

/* What the selected entry does. 1 means: start Doom, and the caller returns
   out of the menu. */
static int activate(int sel)
{
    if (sel == 2)
        plat_power_off();
    if (sel == 1) {
        test_screen();
        return 0;
    }
    /* Level 2 means 80 drawn columns across 240 pixels, level 3 only 40.
       Measured: 20.1 against 29.7 FPS. Twice the horizontal resolution costs a
       third of the frame rate and is worth every point of it now that the
       decompressor is out of the way. Put the number back to 3 and it is the
       fast picture again. */
    detailLevel = 2;
    autostart = MEASURE_DEMO ? 0u : 1u;
    startskill = SK_MEDIUM;
    startepisode = 1;
    startmap = 1;
    board_beep(3000u, 80u);
    return 1;
}

void bank_splash(void)
{
    uint32_t t0 = plat_ms();
    char line[40];
    int sel = 0;
    uint32_t key_t0 = 0, glass_t = plat_ms(), clock_t = plat_ms();
    int key_was = 0, key_long = 0, glass_p = 0;

    rtt_printf("head %u blob %u jedec %06x\n", (unsigned)board_opt_pa6(), board_blob_ok(),
               (unsigned)board_jedec());
    if (!board_blob_ok()) {
        banner("NO GAME DATA");
        board_text_c(64, 0xFFFFu, C_BACK, 1, "SWD mailbox 2000B000");
        for (;;) {
            uint32_t x = 0, y = 0;
            if (board_mbox_poll()) {
                rtt_puts("blob in, reset\n");
                SCB_AIRCR = 0x05FA0004u;
                for (;;)
                    ;
            }
            if (ui_power_held(800u))
                plat_power_off();
            if (plat_buttons() & BTN_BIT(BTN_LIGHT))
                board_beep(3000u, 60u);
            if (plat_ms() - t0 >= 500u) {
                t0 = plat_ms();
                board_touch_raw(&x, &y);
                plat_fmt(line, (int)sizeof line, "touch %4u %4u", (unsigned)x, (unsigned)y);
                board_text_c(96, 0x07E0u, C_BACK, 1, line);
            }
            plat_idle();
        }
    }
    bench_once();
    board_boot_step(100);
    /* The start screen is meant to be seen, not to flash past. The start-up
       itself needs about a fifth of this; the rest is on purpose. */
    while (plat_ms() < 400u)
        plat_idle();
    menu_draw(sel);
    board_beep(3000u, 120u);
    for (;;) {
        int key = pressed();
        /* The board's button, meant here as the only control: short pages on,
           holding starts. In the game it is FIRE, which is why touch_sample
           folds it into the touch zones only there -- here the menu can time
           how long it was down itself. */
        {
            int down = board_key_down();
            uint32_t held = down ? plat_ms() - key_t0 : 0;
            if (down && !key_was) {
                key_t0 = plat_ms();
                key_long = 0;
            } else if (down && key_long < 2 && held >= 2500u) {
                key_long = 2;      /* the display says what releasing will do */
                board_beep(2000u, 40u);
                menu_row(sel, sel, T(T_REL_SRV), BAR_HI);
            } else if (down && !key_long && held >= 600u) {
                key_long = 1;
                board_beep(3000u, 40u);
                menu_row(sel, sel, T(T_REL_SEL), LCD_INK);
            } else if (!down && key_was) {
                if (key_long == 2) {
                    service_screen();
                } else if (key_long == 1) {
                    if (activate(sel))
                        return;
                } else {
                    sel = (sel + 1) % NITEM;
                    board_beep(2600u, 20u);
                }
                menu_draw(sel);
            }
            key_was = down;
        }
        if (plat_ms() - clock_t >= 5000u) {
            clock_t = plat_ms();
            menu_clock();
        }
        if (sel == 1 && plat_ms() - glass_t >= 700u) {
            glass_t = plat_ms();
            glass_p ^= 1;
            draw_symbol(sel, glass_p);
        }
        /* The SWD loader used to be reachable only when there was no blob at
           all, so replacing a working blob meant flashing a firmware that
           rejected it first. The menu listens too now. */
        if (board_mbox_poll()) {
            rtt_puts("blob in, reset\n");
            SCB_AIRCR = 0x05FA0004u;
            for (;;)
                ;
        }
        if (key < 0) {
            plat_idle();
            continue;
        }
        /* MENU was the only button on the start screen with no effect: the
           service screen hung on holding the board button, which nobody
           guesses. */
        if (key == BTN_POWER) {
            service_screen();
            menu_draw(sel);
        } else if (key == BTN_HOLD || key == BTN_SAVE) {
            /* Down and right move down the list. This used to be the wrong
               way round: the up arrow moved the selection down. It only shows
               now that the list is visible -- while only the selected entry
               was on screen, up and down could not be told apart. */
            sel = (sel + 1) % NITEM;
            menu_draw(sel);
        } else if (key == BTN_VA || key == BTN_MODE) {
            sel = (sel + NITEM - 1) % NITEM;
            menu_draw(sel);
        } else if (key == BTN_LIGHT) {
            if (activate(sel))
                return;
            menu_draw(sel);
        }
    }
}
