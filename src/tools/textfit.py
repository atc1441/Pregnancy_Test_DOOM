"""Do the interface strings still fit on the glass?

Since the font became proportional, the number of characters says nothing
about the width. This reads the advances out of the generated
src/board/font_ui.c and measures every row of the language table in shell.c.

  python -I src/tools/textfit.py [limit]

The limit is the narrowest area a row could stand in: 188 px is a row of the
start screen, 208 a card, 240 the full width. Default 236, so full width with
a little air. Anything wider is reported.
"""
import io, os, re, sys

PROJ = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))


def face(name):
    s = io.open(os.path.join(PROJ, "src", "board", "font_ui.c"), encoding="utf-8").read()
    blk = s.split("static const ui_glyph_t %s_g" % name)[1].split("};")[0]
    adv = {}
    for m in re.finditer(r"\{\s*\d+,\s*\d+,\s*-?\d+,\s*-?\d+,\s*(\d+),\s*\d+\},\s*/\* (.+?) \*/",
                         blk):
        ch = m.group(2).strip()
        ch = "'" if ch == "apos" else ch.strip("'")
        adv[ch] = int(m.group(1))
    return adv


def main():
    lim = int(sys.argv[1]) if len(sys.argv) > 1 else 236
    small, big = face("font_ui_small"), face("font_ui_big")
    s = io.open(os.path.join(PROJ, "src", "board", "shell.c"), encoding="utf-8").read()
    tab = s.split("static const char *const txt[][2] = {")[1].split("\n};")[0]
    rows = re.findall(r'\{"((?:[^"\\]|\\.)*)",\s*"((?:[^"\\]|\\.)*)"\}', tab)
    bad = 0
    print("%-32s %5s %5s" % ("text", "small", "big"))
    for de, en in rows:
        for t in (de, en):
            ws = sum(small.get(c, 9) for c in t)
            wb = sum(big.get(c, 14) for c in t)
            flag = ""
            if ws > lim:
                flag, bad = "  ZU BREIT", bad + 1
            if ws > lim - 60 or flag:
                print("%-32s %5d %5d%s" % (t, ws, wb, flag))
    print("%d rows checked, %d too wide (limit %d px)" % (len(rows) * 2, bad, lim))
    sys.exit(1 if bad else 0)


main()
