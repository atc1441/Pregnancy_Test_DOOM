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
#define NITEM    4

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
    T_STICKTEST, T_N_POS, T_N_RUN, T_N_OFF, T_REL_SEL,
    T_TOUCHCAL, T_SETCLOCK, T_SENSOR, T_SETTINGS, 
    T_SLEEP, T_BRIGHT, T_SOUND, T_LANG, T_LANGNAME, T_SAVEBACK, T_MIN,
    T_MEASURE_B, T_CALIB_B, T_NOTCAL, T_CALIBRATED, T_HEADEMPTY, T_FAILED,
    T_SEEKING, T_MEASURING,
    T_CALIBRATE, T_TAPCROSSES, T_TOOCLOSE, T_UNUSABLE, T_CHECK, T_TAPCENTRE,
    T_MISSED, T_NOTHINGSAVED,
    T_PREGNANCY, T_INSERT, T_NOSTICK, T_NOTPREG, T_INVALID,
    T_NOCAL2, T_REMOVESTICK, T_N_SET, T_H_TAPFIELD,    T_N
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
    {"LOSLASSEN: WAEHLEN",              "RELEASE: SELECT"},
    {"TOUCH KALIBRIEREN",               "TOUCH CALIBRATION"},
    {"UHR STELLEN",                     "SET CLOCK"},
    {"LESEKOPF",                        "SENSOR"},
    {"EINSTELLUNGEN",                   "SETTINGS"},
    {"RUHEZEIT",                        "SLEEP"},
    {"HELLIGKEIT",                      "BRIGHTNESS"},
    {"TON",                             "SOUND"},
    {"SPRACHE",                         "LANGUAGE"},
    {"DEUTSCH",                         "ENGLISH"},
    {"SICHERN",                         "SAVE"},
    {"MIN",                             "MIN"},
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
    {"KEIN STICK",                      "NO STICK"},
    {"NICHT SCHWANGER",                 "NOT PREGNANT"},
    {"TEST UNGUELTIG",                  "TEST INVALID"},
    {"Kalibrierung fehlt",              "Not calibrated"},
    {"STICK ENTNEHMEN",                 "REMOVE STICK"},
    {"EINSTELLUNGEN AENDERN",            "CHANGE SETTINGS"},
    {"Feld antippen, dann - oder +",      "Tap a field, then - or +"},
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

/* Three tracks with a knob on each: the settings entry. A cog out of axis
   aligned fills comes out as a lumpy circle at this size, and sliders say the
   same thing in straight lines. */
static void sym_slider(int cx, int cy, uint16_t c, uint16_t bg)
{
    static const int knob[3] = {-6, 7, -2};
    int i;
    for (i = 0; i < 3; i++) {
        int y = cy - 13 + i * 13;
        board_fill(cx - 18, y - 1, 37, 3, c);
        board_card(cx + knob[i] - 4, y - 6, 9, 13, 3, c, c);
        board_card(cx + knob[i] - 2, y - 4, 5, 9, 2, bg, bg);
    }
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
    else if (sel == 2)
        sym_slider(SYM_CX, SYM_CY, LCD_INK, LCD_BG);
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

/* ---- Buttons that are their own hit boxes ----
   The game's pad has four arms and a trigger, and a menu that borrows them
   gets arrows to walk a list with. The device this board came from has none
   of that: it has the entries themselves, big enough for a thumb, and you
   press the one you mean. So these buttons are drawn and hit tested from the
   same rectangle here, and the pad is not drawn on these screens at all. */
#define MB_X     16
#define MB_W     (SCR_W - 2 * MB_X)
#define MB_R     10
#define MB_Y0   160
#define MB_DY    40
#define MB_H     36

static int btn_hit(int x, int y, int bx, int by, int bw, int bh)
{
    return x >= bx && x < bx + bw && y >= by && y < by + bh;
}

/* White with a grey edge, or filled with the brand's blue when it is the one
   the physical button has walked to. A shadow under it, because a flat patch
   on a flat panel does not read as something to press. */
static void btn_draw(int x, int y, int w, int h, const char *s, int on)
{
    uint16_t fill = on ? BAR_HI : 0xFFFFu;
    uint16_t edge = on ? BAR_LO : LCD_DIM;
    uint16_t ink = on ? 0xFFFFu : LCD_INK;
    int sc = board_text_w(2, s) <= w - 16 ? 2 : 5;
    board_card(x + 2, y + 3, w, h, MB_R, 0xB596u, 0xB596u);
    board_card(x, y, w, h, MB_R, fill, edge);
    board_text(x + (w - board_text_w(sc, s)) / 2, y + h / 2 - txt_mid(sc),
               ink, fill, sc, s);
}

static const uint8_t note_id[NITEM] = {T_N_POS, T_N_RUN, T_N_SET, T_N_OFF};

/* "DOOM" is in no table: a proper name is not translated. What used to stand
   for it was T_N in an id table -- an index exactly one past the end of that
   table, which was never read only because the caller caught it first. That
   is not safety, that is luck. */
static const char *menu_item(int i)
{
    return i == 1 ? T(T_STICKTEST) : i == 2 ? T(T_SETTINGS)
         : i == 3 ? T(T_OFF) : "DOOM";
}

/* What releasing the physical button will do, written into the button it
   would act on. There used to be a second, smaller copy of the whole list in
   the panel for this; with the entries themselves on the glass that was the
   same three names twice. */
static void menu_msg(int sel, const char *msg)
{
    btn_draw(MB_X, MB_Y0 + sel * MB_DY, MB_W, MB_H, msg, 1);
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
static void menu_btns(int sel);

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
    /* The ground the buttons will stand on. They come with the menu; during
       start-up there is nothing to press. */
    board_vgrad(0, SCR_BAR_Y, SCR_W, SCR_H - SCR_BAR_Y, 0xFFFFu, LCD_BG);
    board_fill(0, SCR_BAR_Y, SCR_W, 2, LCD_DIM);
    board_doom_keys = 0;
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
    draw_lines(sel < 2, sel == 0);
    draw_symbol(sel, 0);
    /* The result stands under the stick, white on the ground. */
    board_text_c(102, 0xFFFFu, board_grad_at(106, 26, SCR_UI_H - 26, PNL_HI, PNL_LO),
                 5, T(note_id[sel]));
    menu_btns(sel);
}

/* The lower half of the glass, which used to carry the pad. */
static void menu_btns(int sel)
{
    int i;
    board_vgrad(0, SCR_BAR_Y, SCR_W, SCR_H - SCR_BAR_Y, 0xFFFFu, LCD_BG);
    board_fill(0, SCR_BAR_Y, SCR_W, 2, LCD_DIM);
    for (i = 0; i < NITEM; i++)
        btn_draw(MB_X, MB_Y0 + i * MB_DY, MB_W, MB_H, menu_item(i), i == sel);
}

/* Which entry a tap landed on, or -1. */
static int menu_hit(int x, int y)
{
    int i;
    for (i = 0; i < NITEM; i++)
        if (btn_hit(x, y, MB_X, MB_Y0 + i * MB_DY, MB_W, MB_H))
            return i;
    return -1;
}

/* Is a line over the glass, as the stock firmware asks it.

   Its analysis sits at 0x08020044 and forms two numbers, one per line
   position:

     zone 1 against its neighbours 0 and 2,
     zone 3 against its neighbours 2 and 4.

   board_opt_ratios already computes exactly that pair -- the stock expression
   has numerator and denominator the other way round, which matches our
   reading running the other way: a zone that absorbs more reads lower here
   and higher there. Both say the same thing, that a zone fell away from its
   neighbours.

   The two-zone check at 0x080204F0, which this code followed for a while, is
   a different and lesser thing: it compares zone 4 with zone 3 and never
   looks at zone 1 at all. A control line over zone 1 is invisible to it. That
   is why a strip with a plainly blue line read as clear.

   The threshold is measured, not inherited. The stock window of 1150 to 1650
   belongs to its own quantity and does not carry over -- our quiet channel
   sits in it. On the one negative strip there was to measure, over six
   passes: the channel with the line gave 3007 to 3219, the quiet one 1270 to
   1611. 2300 sits in that gap with about 700 either side. A positive strip
   has never been through here, so the other side of this rule is untested. */
#define LINE_MIN 2300

static int line_values(const int16_t v[7], int *r012, int *r234)
{
    *r012 = 0;
    *r234 = 0;
    if (!board_set.opt_ok)
        return 0;
    /* Each figure divides one zone by the sum of its neighbours, so neither
       may be near zero or the quotient says nothing. */
    if (v[1] < 20 || v[3] < 20 || v[0] + v[2] < 40 || v[2] + v[4] < 40)
        return 0;
    if (board_set.opt_base[1] < 20 || board_set.opt_base[3] < 20)
        return 0;
    board_opt_ratios(board_set.opt_base, v, r012, r234);
    return 1;
}

static int line_at(int r)
{
    return r >= LINE_MIN;
}

/* ---- The test screen ----

   This one wears the device's own clothes, not the game's: the blue bar, a
   panel that fades from white into the display's pale green, dark ink. The
   black ground and the neon cards of the menu belong to Doom and looked, on
   the screen that is meant to read like an instrument, like a scoreboard.

   The measurement takes about two and a half seconds, so the screen says what
   it is doing and fills a bar while it does it. It also measures the moment it
   opens: coming to a test screen and having to press for a reading is a step
   nobody wants. */
#define TST_BAR_H   24
#define TST_HINT_Y  32
#define TST_BOX_Y   44
#define TST_BOX_H   40
#define TST_STAT_Y  90
#define TST_PROG_Y 106
#define TST_PROG_X  40
#define TST_PROG_W 160
#define TST_PROG_H   8

#define TST_MEAS_Y 170
#define TST_MEAS_H  58
#define TST_BACK_Y 244
#define TST_BACK_H  46

#define TST_INK_WARN 0xA000u      /* muted red, not the menu's orange */
#define TST_INK_POS  0x0231u      /* the brand's deep blue: two blue lines */

static int opt_calibrate(int16_t v[7]);

static void test_frame(void)
{
    board_vgrad(0, TST_BAR_H + 2, SCR_W, SCR_UI_H - TST_BAR_H - 2, 0xFFFFu, LCD_BG);
    board_vgrad(0, 0, SCR_W, TST_BAR_H, BAR_HI, BAR_LO);
    board_fill(0, TST_BAR_H, SCR_W, 2, 0xFFFFu);
    ui_bar_c(5, 0xFFFFu, 2, T(T_PREGNANCY));
    board_doom_keys = 0;
    board_vgrad(0, SCR_BAR_Y, SCR_W, SCR_H - SCR_BAR_Y, 0xFFFFu, LCD_BG);
    board_fill(0, SCR_BAR_Y, SCR_W, 2, LCD_DIM);
    btn_draw(MB_X, TST_MEAS_Y, MB_W, TST_MEAS_H, T(T_MEASURE_B), 0);
    btn_draw(MB_X, TST_BACK_Y, MB_W, TST_BACK_H, T(T_BACK), 0);
}

static void test_hint(void)
{
    board_fill(0, TST_HINT_Y, SCR_W, 10, panel_bg(TST_HINT_Y + 4));
    ui_text_c(TST_HINT_Y, LCD_DIM, 1, T(T_INSERT));
}

static void test_box(const char *s, uint16_t ink)
{
    int sc, mid = TST_BOX_Y + TST_BOX_H / 2;
    board_card(CARD_X, TST_BOX_Y, CARD_W, TST_BOX_H, CARD_R, 0xFFFFu, LCD_DIM);
    /* The big face where it fits between the rounded corners, the normal one
       where it does not -- NICHT SCHWANGER is 213 px of the big face. */
    sc = board_text_w(2, s) <= CARD_W - 2 * CARD_R ? 2 : 5;
    board_text((SCR_W - board_text_w(sc, s)) / 2, mid - txt_mid(sc),
               ink, 0xFFFFu, sc, s);
}

static void test_status(const char *s, uint16_t ink)
{
    board_fill(0, TST_STAT_Y, SCR_W, 12, panel_bg(TST_STAT_Y + 5));
    if (s)
        ui_text_c(TST_STAT_Y, ink, 5, s);
}

static void test_prog(unsigned done, unsigned total)
{
    int inner = TST_PROG_W - 2;
    int w = total ? inner * (int)done / (int)total : 0;
    board_fill(TST_PROG_X, TST_PROG_Y, TST_PROG_W, TST_PROG_H, LCD_DIM);
    board_fill(TST_PROG_X + 1, TST_PROG_Y + 1, inner, TST_PROG_H - 2, 0xFFFFu);
    if (w > 0)
        board_fill(TST_PROG_X + 1, TST_PROG_Y + 1, w, TST_PROG_H - 2, BAR_HI);
}

static void test_prog_clear(void)
{
    board_fill(TST_PROG_X, TST_PROG_Y, TST_PROG_W, TST_PROG_H,
               panel_bg(TST_PROG_Y + TST_PROG_H / 2));
}

static void test_numbers(const int16_t v[7], int r012, int r234, int any)
{
    char line[48];
    int y;
    for (y = 120; y <= 140; y += 10)
        board_fill(0, y, SCR_W, 9, panel_bg(y + 4));
    if (!any)
        return;
    plat_fmt(line, (int)sizeof line, "%4d %4d %4d %4d %4d",
             v[0], v[1], v[2], v[3], v[4]);
    ui_text_c(120, LCD_DIM, 1, line);
    /* Scale 1 is a fixed 8 px cell, the only face whose columns line up, so
       these rows are counted in characters: 30 of them fill the glass. */
    plat_fmt(line, (int)sizeof line, "Z1 %4d/%4d  Z3 %4d/%4d",
             v[1], board_set.opt_base[1], v[3], board_set.opt_base[3]);
    ui_text_c(130, LCD_DIM, 1, line);
    if (r012 || r234)
        plat_fmt(line, (int)sizeof line, "ctl%6d  tst%6d  >%d",
                 r012, r234, LINE_MIN);
    else
        plat_fmt(line, (int)sizeof line, "%s", T(T_NOCAL2));
    ui_text_c(140, LCD_DIM, 1, line);
}

/* One reading, start to finish, with the screen kept informed. */
static void test_measure(void)
{
    board_opt_t o;
    int16_t v[7];
    int r012 = 0, r234 = 0, i;
    const char *res;
    uint16_t ink;

    for (i = 0; i < 7; i++)
        v[i] = 0;
    test_status(T(T_MEASURING), LCD_INK);
    test_prog(0, BOARD_OPT_PASSES);
    board_opt_scan(&o);

    /* Without a calibration nothing can be judged, and sending the user off
       to another screen for it is a detour. Do it here -- but only with the
       head empty, because the zero is what an empty head reads. A strip in
       the way would become the zero and every later reading would be wrong
       and look right. */
    if (!board_set.opt_ok) {
        if (o.present) {
            test_prog_clear();
            test_status(0, LCD_INK);
            test_box(T(T_REMOVESTICK), TST_INK_WARN);
            test_numbers(v, 0, 0, 0);
            board_beep(2200u, 90u);
            return;
        }
        test_status(T(T_SEEKING), LCD_INK);
        if (!opt_calibrate(v)) {
            test_prog_clear();
            test_status(0, LCD_INK);
            test_box(T(T_FAILED), TST_INK_WARN);
            test_numbers(v, 0, 0, 0);
            board_beep(2200u, 90u);
            return;
        }
        test_status(T(T_MEASURING), LCD_INK);
        board_opt_scan(&o);
    }

    if (!o.present) {
        test_prog_clear();
        test_status(0, LCD_INK);
        test_box(T(T_NOSTICK), TST_INK_WARN);
        test_numbers(v, 0, 0, 0);
        board_beep(2200u, 90u);
        return;
    }

    /* The verdict comes off board_opt_read, not off the scan above. The scan
       sees the phase difference, a fifth of what switching the pair on and off
       gives, and it takes one sample where the other takes six passes of
       sixty-four. The scan is here for presence. */
    board_opt_read(board_set.opt_dac1, v, test_prog);
    test_prog_clear();
    test_status(0, LCD_INK);
    if (!line_values(v, &r012, &r234)) {
        res = T(T_NOCAL2);
        ink = TST_INK_WARN;
    } else if (!line_at(r012)) {
        /* No control line, so the strip says nothing at all -- that is what a
           stick reads like before it has run, or one that did not run. A
           result here would be made up. */
        res = T(T_INVALID);
        ink = TST_INK_WARN;
    } else if (line_at(r234)) {
        res = T(T_N_POS);
        ink = TST_INK_POS;
    } else {
        res = T(T_NOTPREG);
        ink = LCD_INK;
    }
    test_box(res, ink);
    test_numbers(v, r012, r234, 1);
    board_beep(3000u, 40u);
    board_beep(3600u, 60u);
}

/* The screen watches the head once a second and reads the strip by itself the
   moment one goes in. Pressing MESSEN is for reading the same strip again, not
   for getting the first reading at all -- that one comes on its own. Pulling
   the strip out clears the verdict, because a result left standing over an
   empty head is the one thing this screen must never show. */
#define TST_POLL_MS 1000u

static void test_screen(void)
{
    int touch_was = 0, key_was = 0, was_in;
    uint32_t poll_t;

    test_frame();
    test_hint();
    board_card(CARD_X, TST_BOX_Y, CARD_W, TST_BOX_H, CARD_R, 0xFFFFu, LCD_DIM);
    board_opt_sweep();
    test_measure();
    was_in = board_stick_present();
    poll_t = plat_ms();
    for (;;) {
        int tx = 0, ty = 0, now_touch, down;
        board_idle_check();
        while (plat_event() >= 0)       /* the game's zones, not ours */
            ;
        if (plat_ms() - poll_t >= TST_POLL_MS) {
            int in = board_stick_present();
            poll_t = plat_ms();
            if (in && !was_in) {
                board_beep(2600u, 30u);
                test_measure();
            } else if (!in && was_in) {
                board_beep(2200u, 60u);
                test_status(0, LCD_INK);
                test_prog_clear();
                test_box(T(T_NOSTICK), TST_INK_WARN);
                test_numbers(0, 0, 0, 0);   /* no array: it only clears */
            }
            was_in = in;
            poll_t = plat_ms();        /* a measurement ate a second or two */
        }
        down = board_key_down();
        if (down && !key_was) {
            btn_draw(MB_X, TST_MEAS_Y, MB_W, TST_MEAS_H, T(T_MEASURE_B), 1);
            board_beep(3000u, 20u);
            plat_delay_ms(70u);
            btn_draw(MB_X, TST_MEAS_Y, MB_W, TST_MEAS_H, T(T_MEASURE_B), 0);
            test_measure();
        }
        key_was = down;
        now_touch = board_touch_xy(&tx, &ty);
        if (now_touch && !touch_was) {
            int meas = btn_hit(tx, ty, MB_X, TST_MEAS_Y, MB_W, TST_MEAS_H);
            int back = btn_hit(tx, ty, MB_X, TST_BACK_Y, MB_W, TST_BACK_H);
            if (meas || back) {
                int y = meas ? TST_MEAS_Y : TST_BACK_Y;
                int h = meas ? TST_MEAS_H : TST_BACK_H;
                const char *s = meas ? T(T_MEASURE_B) : T(T_BACK);
                btn_draw(MB_X, y, MB_W, h, s, 1);
                board_beep(3000u, 20u);
                plat_delay_ms(70u);
                if (back)
                    return;
                btn_draw(MB_X, y, MB_W, h, s, 0);
                test_measure();
            }
        }
        touch_was = now_touch;
        plat_idle();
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

/* The calibration screen is white, not black. It cannot use the device's
   usual panel for its targets -- a gradient behind a cross that gets erased
   again would have to be restored pixel for pixel -- so it is a plain white
   sheet with the blue bar on top, which is still the device's face and not
   the game's. */
#define CAL_BG 0xFFFFu

static void cross(int x, int y, uint16_t c)
{
    board_fill(x - 14, y - 1, 29, 3, c);
    board_fill(x - 1, y - 14, 3, 29, c);
    board_card(x - 7, y - 7, 15, 15, 7, CAL_BG, c);
}

static void cal_frame(const char *title, const char *sub)
{
    board_fill(0, 0, SCR_W, SCR_H, CAL_BG);
    board_vgrad(0, 0, SCR_W, 24, BAR_HI, BAR_LO);
    board_fill(0, 24, SCR_W, 2, LCD_DIM);
    ui_bar_c(5, 0xFFFFu, 2, title);
    board_text_c(34, LCD_DIM, CAL_BG, 5, sub);
}

static int cal_point(int x, int y, uint32_t *rx, uint32_t *ry)
{
    cross(x, y, BAR_HI);
    if (!board_touch_point(rx, ry, 20000u)) {
        cross(x, y, CAL_BG);
        return 0;
    }
    cross(x, y, CAL_BG);
    cross(x, y, LCD_DIM);
    board_beep(2600u, 40u);
    return 1;
}

static void touch_cal(void)
{
    uint32_t ax, ay, bx, by, cx, cy;
    int x0, x1, y0, y1, sx, sy;
    char line[40];
    board_doom_keys = 0;
    cal_frame(T(T_CALIBRATE), T(T_TAPCROSSES));
    if (!cal_point(CAL_A, CAL_C, &ax, &ay) || !cal_point(CAL_B, CAL_D, &bx, &by))
        return;
    if (bx <= ax + 200u || by <= ay + 200u) {
        board_text_c(SCR_H / 2, TST_INK_WARN, CAL_BG, 2, T(T_TOOCLOSE));
        plat_delay_ms(1500);
        return;
    }
    /* Extrapolate from the two points to the edges of the screen. */
    x0 = (int)ax - CAL_A * ((int)bx - (int)ax) / (CAL_B - CAL_A);
    x1 = x0 + (SCR_W - 1) * ((int)bx - (int)ax) / (CAL_B - CAL_A);
    y0 = (int)ay - CAL_C * ((int)by - (int)ay) / (CAL_D - CAL_C);
    y1 = y0 + (SCR_H - 1) * ((int)by - (int)ay) / (CAL_D - CAL_C);
    if (x1 <= x0 + 300 || y1 <= y0 + 300) {
        board_text_c(SCR_H / 2, TST_INK_WARN, CAL_BG, 2, T(T_UNUSABLE));
        plat_delay_ms(1500);
        return;
    }
    board_set.tx0 = (uint16_t)(x0 < 0 ? 0 : x0);
    board_set.tx1 = (uint16_t)(x1 > 4095 ? 4095 : x1);
    board_set.ty0 = (uint16_t)(y0 < 0 ? 0 : y0);
    board_set.ty1 = (uint16_t)(y1 > 4095 ? 4095 : y1);

    /* The proof: the third point is mapped with the new values. */
    cal_frame(T(T_CHECK), T(T_TAPCENTRE));
    if (!cal_point(SCR_W / 2, SCR_H / 2, &cx, &cy))
        return;
    sx = ((int)cx - (int)board_set.tx0) * (SCR_W - 1)
         / ((int)board_set.tx1 - (int)board_set.tx0);
    sy = ((int)cy - (int)board_set.ty0) * (SCR_H - 1)
         / ((int)board_set.ty1 - (int)board_set.ty0);
    plat_fmt(line, (int)sizeof line, "TREFFER %d %d", sx, sy);
    board_text_c(SCR_H / 2 + 40, LCD_DIM, CAL_BG, 1, line);
    if (sx < SCR_W / 2 - 28 || sx > SCR_W / 2 + 28
        || sy < SCR_H / 2 - 36 || sy > SCR_H / 2 + 36) {
        board_text_c(SCR_H / 2 + 60, TST_INK_WARN, CAL_BG, 2, T(T_MISSED));
        board_text_c(SCR_H / 2 + 80, LCD_DIM, CAL_BG, 5, T(T_NOTHINGSAVED));
        board_beep(1200u, 200u);
        plat_delay_ms(2000);
        return;
    }
    board_set.touch_ok = 1;
    board_touch_apply();
    if (board_set_save(&board_set, sizeof board_set, BOARD_SET_VERSION) == 0) {
        board_text_c(SCR_H / 2 + 60, BAR_LO, CAL_BG, 2, T(T_SAVED));
        board_beep(3000u, 120u);
    } else {
        board_text_c(SCR_H / 2 + 60, TST_INK_WARN, CAL_BG, 2, T(T_FLASHERR));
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

/* The readout sits on a flat white card, so clearing it is one fill and the
   digits need no gradient behind them. */
#define CLK_CARD_Y  40
#define CLK_CARD_H  86
#define CLK_D_Y     50
#define CLK_T_Y     86
#define CLK_BT_Y   148
#define CLK_BT_H    58
#define CLK_SV_Y   222
#define CLK_SV_H    58

static void clock_text(const dmc_time_t *t, char *a, int na, char *b, int nb)
{
    plat_fmt(a, na, "%04u-%02u-%02u",
             (unsigned)t->year, (unsigned)t->mon, (unsigned)t->day);
    plat_fmt(b, nb, "%02u:%02u", (unsigned)t->hour, (unsigned)t->min);
}

/* Where field f stands on the glass. Measured from the text, not calculated
   from a cell width: since the font became proportional, "2026" and "12" are
   no longer four and two equally wide cells. */
static void clock_box(const dmc_time_t *t, int f, int *bx, int *bw, int *by, int *bh)
{
    char a[16], b[8];
    const char *row;
    int sc;
    clock_text(t, a, (int)sizeof a, b, (int)sizeof b);
    row = fld_ln[f] == 0 ? a : b;
    sc = fld_ln[f] == 0 ? 2 : 3;
    *bx = (SCR_W - board_text_w(sc, row)) / 2 + span_w(row, 0, fld_x[f], sc);
    *bw = span_w(row, fld_x[f], fld_w[f], sc);
    *by = fld_ln[f] == 0 ? CLK_D_Y : CLK_T_Y;
    *bh = fld_ln[f] == 0 ? 24 : 34;
}

static void clock_draw(const dmc_time_t *t, int f)
{
    char a[16], b[8];
    int bx, bw, by, bh;
    clock_text(t, a, (int)sizeof a, b, (int)sizeof b);
    board_card(MB_X, CLK_CARD_Y, MB_W, CLK_CARD_H, MB_R, 0xFFFFu, LCD_DIM);
    board_text_c(CLK_D_Y, LCD_INK, 0xFFFFu, 2, a);
    board_text_c(CLK_T_Y, LCD_INK, 0xFFFFu, 3, b);
    /* A bar under the field the two buttons are changing. */
    clock_box(t, f, &bx, &bw, &by, &bh);
    board_fill(bx, by + bh, bw, 3, BAR_HI);
}

/* Which field a tap landed on, or -1. The boxes are grown a little: the
   digits themselves are narrower than a fingertip. */
static int clock_hit(const dmc_time_t *t, int px, int py)
{
    int f, bx, bw, by, bh;
    for (f = 0; f < 5; f++) {
        clock_box(t, f, &bx, &bw, &by, &bh);
        if (btn_hit(px, py, bx - 5, by - 4, bw + 10, bh + 10))
            return f;
    }
    return -1;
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
    int f = 0, down_was = 0, touch_was = 0;
    uint32_t t0 = 0;
    board_doom_keys = 0;
    board_vgrad(0, 26, SCR_W, SCR_H - 26, 0xFFFFu, LCD_BG);
    board_vgrad(0, 0, SCR_W, 24, BAR_HI, BAR_LO);
    board_fill(0, 24, SCR_W, 2, 0xFFFFu);
    ui_bar_c(5, 0xFFFFu, 2, T(T_SETCLOCK));
    ui_text_c(130, LCD_DIM, 1, T(T_H_TAPFIELD));
    /* With the clock unset, start at 2026-01-01 00:00 rather than at some
       counter value left behind by the stock firmware. */
    board_rtc_civil(board_rtc_valid() ? board_rtc_get() : 820540800u, &t);
    t.sec = 0;
    clock_draw(&t, f);
    btn_draw(MB_X, CLK_BT_Y, 96, CLK_BT_H, "-", 0);
    btn_draw(MB_X + 112, CLK_BT_Y, 96, CLK_BT_H, "+", 0);
    btn_draw(MB_X, CLK_SV_Y, MB_W, CLK_SV_H, T(T_SAVEBACK), 0);
    for (;;) {
        int tx = 0, ty = 0, now_touch, down;
        board_idle_check();
        while (plat_event() >= 0)       /* the game's zones, not ours */
            ;
        down = board_key_down();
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
        now_touch = board_touch_xy(&tx, &ty);
        if (now_touch && !touch_was) {
            int hit = clock_hit(&t, tx, ty);
            int minus = btn_hit(tx, ty, MB_X, CLK_BT_Y, 96, CLK_BT_H);
            int plus = btn_hit(tx, ty, MB_X + 112, CLK_BT_Y, 96, CLK_BT_H);
            int save = btn_hit(tx, ty, MB_X, CLK_SV_Y, MB_W, CLK_SV_H);
            if (hit >= 0) {
                f = hit;
                board_beep(2600u, 20u);
                clock_draw(&t, f);
            } else if (minus || plus) {
                int bx = minus ? MB_X : MB_X + 112;
                btn_draw(bx, CLK_BT_Y, 96, CLK_BT_H, minus ? "-" : "+", 1);
                board_beep(3000u, 20u);
                clock_bump(&t, f, minus ? -1 : 1);
                clock_draw(&t, f);
                plat_delay_ms(70u);
                btn_draw(bx, CLK_BT_Y, 96, CLK_BT_H, minus ? "-" : "+", 0);
            } else if (save) {
                btn_draw(MB_X, CLK_SV_Y, MB_W, CLK_SV_H, T(T_SAVEBACK), 1);
                board_beep(3000u, 120u);
                plat_delay_ms(70u);
                board_rtc_set(board_rtc_secs(&t));
                return;
            }
        }
        touch_was = now_touch;
        plat_idle();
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
#define OPT_Y0 140
#define OPT_DY  58
#define OPT_H   50

static void opt_draw(const int16_t v[7], int measured, int sel)
{
    static const uint8_t it[OPT_N] = {T_MEASURE_B, T_CALIB_B, T_BACK};
    char line[40];
    int r012 = 0, r234 = 0, i;
    board_vgrad(0, 26, SCR_W, SCR_H - 26, 0xFFFFu, LCD_BG);
    board_vgrad(0, 0, SCR_W, 24, BAR_HI, BAR_LO);
    board_fill(0, 24, SCR_W, 2, 0xFFFFu);
    ui_bar_c(5, 0xFFFFu, 2, T(T_SENSOR));
    if (board_set.opt_ok) {
        plat_fmt(line, (int)sizeof line, "%s   DAC1 %u", T(T_CALIBRATED),
                 (unsigned)board_set.opt_dac1);
        ui_text_c(30, LCD_INK, 5, line);
    } else {
        ui_text_c(30, TST_INK_WARN, 5, T(T_NOTCAL));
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
        ui_text_c(80, TST_INK_WARN, 5, T(T_HEADEMPTY));
    } else if (measured && board_set.opt_ok) {
        board_opt_ratios(board_set.opt_base, v, &r012, &r234);
        plat_fmt(line, (int)sizeof line, "V012 %5d   V234 %5d", r012, r234);
        ui_text_c(80, LCD_INK, 1, line);
    }
    for (i = 0; i < OPT_N; i++)
        btn_draw(MB_X, OPT_Y0 + i * OPT_DY, MB_W, OPT_H, T(it[i]), i == sel);
}

/* Which button a tap landed on, or -1. */
static int opt_hit(int x, int y)
{
    int i;
    for (i = 0; i < OPT_N; i++)
        if (btn_hit(x, y, MB_X, OPT_Y0 + i * OPT_DY, MB_W, OPT_H))
            return i;
    return -1;
}

/* Calibration, with a sanity check. If the search ends at the edge of its
   window or the reference returns nonsense, nothing is stored: a wrong zero is
   worse than none, because every measurement afterwards looks plausible and is
   wrong anyway. */
static int opt_calibrate(int16_t v[7])
{
    uint16_t pa6 = 0, vref = 0, dac;
    unsigned i;
    /* Draws nothing of its own. Two screens call this now and they do not
       share a layout -- the line this used to paint at y 80 landed inside the
       test screen's result box. The caller says what is happening. */
    dac = board_opt_find_dac1(&pa6, &vref);
    if (dac < 1020u || dac > 3400u || vref < 1200u || vref > 3000u)
        return 0;
    board_set.opt_dac1 = dac;
    board_set.opt_vref = vref;
    board_opt_read(dac, v, 0);
    for (i = 0; i < 7u; i++)
        board_set.opt_base[i] = v[i];
    board_set.opt_ok = 1;
    return board_set_save(&board_set, sizeof board_set, BOARD_SET_VERSION) == 0;
}

static void opt_screen(void)
{
    int16_t v[7] = {0, 0, 0, 0, 0, 0, 0};
    int measured = 0, sel = 0, down_was = 0, touch_was = 0;
    uint32_t t0 = 0;
    board_doom_keys = 0;
    opt_draw(v, measured, sel);
    for (;;) {
        int tx = 0, ty = 0, now_touch, down, go = -1;
        board_idle_check();
        while (plat_event() >= 0)       /* the game's zones, not ours */
            ;
        down = board_key_down();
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
        now_touch = board_touch_xy(&tx, &ty);
        if (now_touch && !touch_was) {
            int hit = opt_hit(tx, ty);
            if (hit >= 0) {
                sel = hit;
                btn_draw(MB_X, OPT_Y0 + hit * OPT_DY, MB_W, OPT_H,
                         hit == 0 ? T(T_MEASURE_B) : hit == 1 ? T(T_CALIB_B)
                                                              : T(T_BACK), 1);
                board_beep(3000u, 20u);
                plat_delay_ms(70u);
                go = hit;
            }
        }
        touch_was = now_touch;
        if (go == 0) {
            ui_text_c(80, LCD_INK, 5, T(T_MEASURING));
            board_opt_read(board_set.opt_dac1, v, 0);
            measured = 1;
            board_beep(2600u, 40u);
            opt_draw(v, measured, sel);
        } else if (go == 1) {
            ui_text_c(80, LCD_INK, 5, T(T_SEEKING));
            if (opt_calibrate(v)) {
                measured = 1;
                board_beep(3000u, 120u);
                sel = 0;              /* measuring is what comes next */
                opt_draw(v, measured, sel);
            } else {
                board_beep(1600u, 200u);
                opt_draw(v, measured, sel);
                ui_text_c(80, TST_INK_WARN, 5, T(T_FAILED));
                plat_delay_ms(1500);
                opt_draw(v, measured, sel);
            }
        } else if (go == 2) {
            return;
        }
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

/* Label on the left, the value on the right inside the same card. Each row is
   its own hit box and a tap on it moves the value on, so there is nothing to
   walk a cursor with and no arrows to walk it. The rows run the whole height
   of the glass now that the pad is gone: at 40 px they are a thumb tall,
   where the old 18 px list needed a cursor because nobody could hit a row.

   Index 4 is the SAVE row and lives at the bottom as a proper button. The
   physical button still reaches it, so both ways in agree. */
#define SET_N    8      /* four values, three screens, then save */
#define SET_VAL  4      /* rows 0..3 are the ones with a value */
#define SET_Y0   32
#define SET_DY   36
#define SET_H    32

/* The last row is the one that saves, so it is drawn as the button it is.
   The three above it lead to their own screens and say so with a chevron. */
static void set_row(int i, int sel, const char *label, const char *val)
{
    int y = SET_Y0 + i * SET_DY;
    int on = (i == sel);
    uint16_t bg, edge, ink;
    if (i == SET_N - 1) {
        btn_draw(MB_X, y, MB_W, SET_H, label, 1);
        return;
    }
    bg = on ? 0xEF7Du : 0xFFFFu;
    edge = on ? BAR_HI : LCD_DIM;
    ink = LCD_INK;
    board_card(MB_X + 2, y + 3, MB_W, SET_H, MB_R, 0xB596u, 0xB596u);
    board_card(MB_X, y, MB_W, SET_H, MB_R, bg, edge);
    board_text(MB_X + 12, y + SET_H / 2 - txt_mid(5), ink, bg, 5, label);
    if (val)
        board_text(MB_X + MB_W - 12 - board_text_w(2, val),
                   y + SET_H / 2 - txt_mid(2), BAR_HI, bg, 2, val);
}

static void set_draw(int sel)
{
    char line[16];
    board_vgrad(0, 26, SCR_W, SCR_H - 26, 0xFFFFu, LCD_BG);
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
    set_row(4, sel, T(T_SETCLOCK), ">");
    set_row(5, sel, T(T_TOUCHCAL), ">");
    set_row(6, sel, T(T_SENSOR), ">");
    set_row(7, sel, T(T_SAVEBACK), 0);
}

/* Which row a tap landed on, or -1. */
static int set_hit(int x, int y)
{
    int i;
    for (i = 0; i < SET_N; i++)
        if (btn_hit(x, y, MB_X, SET_Y0 + i * SET_DY, MB_W, SET_H))
            return i;
    return -1;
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

/* What a row does. Returns 1 when the screen is finished. */
static int set_act(int i)
{
    if (i < SET_VAL) {
        set_bump(i, 1);
        return 0;
    }
    if (i == 4)
        clock_screen();
    else if (i == 5)
        touch_cal();
    else if (i == 6)
        opt_screen();
    else {
        board_set_save(&board_set, sizeof board_set, BOARD_SET_VERSION);
        board_beep(3000u, 100u);
        return 1;
    }
    return 0;
}

static void settings_screen(void)
{
    int sel = 0, down_was = 0, touch_was = 0;
    uint32_t t0 = 0;
    set_draw(sel);
    for (;;) {
        int tx = 0, ty = 0, now_touch, down;
        board_idle_check();
        while (plat_event() >= 0)       /* the game's zones, not ours */
            ;
        /* The physical button keeps what it had: short walks the rows, held
           changes the value, held on the last row saves. */
        down = board_key_down();
        if (down && !down_was)
            t0 = plat_ms();
        if (!down && down_was) {
            if (plat_ms() - t0 >= 600u) {
                if (set_act(sel))
                    return;
            } else {
                sel = (sel + 1) % SET_N;
                board_beep(2600u, 20u);
            }
            set_draw(sel);
        }
        down_was = down;
        /* A tap on a row moves that row's value on, or opens the screen it
           leads to. Forward only, as the physical button always was: these are
           short rings and going round is quicker than reaching for a second
           direction. */
        now_touch = board_touch_xy(&tx, &ty);
        if (now_touch && !touch_was) {
            int hit = set_hit(tx, ty);
            if (hit >= 0) {
                sel = hit;
                board_beep(3000u, 20u);
                plat_delay_ms(70u);
                if (set_act(hit))
                    return;
                set_draw(sel);
                touch_was = 1;     /* a sub-screen ate the release */
                continue;
            }
        }
        touch_was = now_touch;
        plat_idle();
    }
}

/* ---- Service screen, reached with MENU or by holding the button ---- */
static int activate(int sel)
{
    if (sel == 3)
        plat_power_off();
    if (sel == 2) {
        settings_screen();
        return 0;
    }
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
    int key_was = 0, key_long = 0, glass_p = 0, touch_was = 0;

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
        int tx = 0, ty = 0, now_touch;
        board_idle_check();        /* idle time up? then power off */
        /* The key zones still fire behind this screen, because touch_sample
           knows only the game's rectangles. Nothing here listens to them, so
           they are thrown away rather than left to go stale in the ring. */
        while (plat_event() >= 0)
            ;
        /* The board's button is the only control for anyone not using the
           glass: short pages the highlight on, held it takes the entry, held
           longer it opens service. */
        {
            int down = board_key_down();
            uint32_t held = down ? plat_ms() - key_t0 : 0;
            if (down && !key_was) {
                key_t0 = plat_ms();
                key_long = 0;
            } else if (down && !key_long && held >= 600u) {
                key_long = 1;
                board_beep(3000u, 40u);
                menu_msg(sel, T(T_REL_SEL));
            } else if (!down && key_was) {
                if (key_long == 1) {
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
        /* A tap on an entry takes it. On press, not on release: the buttons
           are a thumb wide and waiting for the lift only makes it feel slow.
           The button lights up first so the tap is seen as well as heard. */
        now_touch = board_touch_xy(&tx, &ty);
        if (now_touch && !touch_was) {
            int hit = menu_hit(tx, ty);
            if (hit >= 0) {
                sel = hit;
                btn_draw(MB_X, MB_Y0 + hit * MB_DY, MB_W, MB_H,
                         menu_item(hit), 1);
                board_beep(3000u, 20u);
                plat_delay_ms(70u);
                if (activate(sel))
                    return;
                menu_draw(sel);
            }
        }
        touch_was = now_touch;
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
        plat_idle();
    }
}
