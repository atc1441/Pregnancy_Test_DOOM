/* ui_* for the engine screens. The glass is the full 320x240 landscape view. */
#include <stdarg.h>

#include "board.h"
#include "hw.h"
#include "lcd.h"
#include "platform.h"
#include "ui.h"

#define ROW_H 10
#define TEXT_X 4

void ui_clear(void) { lcd_fill(0, 0, LCD_W - 1, LCD_H - 1, C_BLACK); }

void ui_text_row(int y, uint16_t fg, uint16_t bg, const char *s)
{
    if (y < 0)
        y = 0;
    if (y > LCD_H - ROW_H)
        y = LCD_H - ROW_H;
    lcd_fill(0, y, LCD_W - 1, y + ROW_H - 1, bg);
    lcd_text(TEXT_X, y + 1, s ? s : "", fg, bg, 1);
}

void ui_header(const char *title, int page, int npages)
{
    char s[48];
    plat_fmt(s, (int)sizeof s, "%d/%d %s", page + 1, npages, title ? title : "");
    ui_text_row(0, C_BLACK, C_YELLOW, s);
}

void ui_footer(const char *s) { ui_text_row(LCD_H - ROW_H, C_BLACK, C_GREY, s); }

void ui_row(int r, uint16_t fg, const char *f, ...)
{
    char s[48];
    va_list ap;
    va_start(ap, f);
    plat_vfmt(s, (int)sizeof s, f, ap);
    va_end(ap);
    if (r >= 0 && r < UI_ROWS)
        ui_text_row(UI_ROW_Y(r), fg, C_BLACK, s);
}

int ui_power_held(uint32_t ms)
{
    static uint32_t since;
    static int armed, released;
    uint32_t b = plat_buttons();
    if (!(b & BTN_BIT(BTN_POWER)))
        released = 1;
    if (b != BTN_BIT(BTN_POWER) || !released) {
        armed = 0;
        return 0;
    }
    if (!armed) {
        armed = 1;
        since = plat_ms();
    }
    return plat_ms() - since >= ms;
}

void ui_fix2(char *out, int cap, uint32_t v100)
{
    plat_fmt(out, cap, "%u.%02u", (unsigned)(v100 / 100u), (unsigned)(v100 % 100u));
}

uint32_t ui_cyc_to_us100(uint32_t cycles)
{
    uint32_t mhz = board_hz() / 1000000u;
    if (!mhz)
        mhz = 1u;
    return cycles / mhz * 100u + (cycles % mhz) * 100u / mhz;
}
