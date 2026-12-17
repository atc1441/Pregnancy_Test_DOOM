"""Checks for uartctl.py that need no device.

The settings layout lives twice: as board_set_t in src/board/board.h and as
SETTINGS here. Two copies of one truth drift, and the drift is silent -- the
tool would print plausible numbers from the wrong offsets. So the header is
parsed and the two are compared field by field.

    python -I src/tools/uartctl_test.py
"""

import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import uartctl as uc  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(HERE))
HEADER = os.path.join(ROOT, "src", "board", "board.h")

C_SIZE = {"uint8_t": 1, "int8_t": 1, "uint16_t": 2, "int16_t": 2,
          "uint32_t": 4, "int32_t": 4}
PY_FMT = {"uint8_t": "B", "int8_t": "b", "uint16_t": "H", "int16_t": "h",
          "uint32_t": "I", "int32_t": "i"}

fails = 0


def check(ok, what):
    global fails
    if not ok:
        fails += 1
        print("FAIL: %s" % what)


def parse_header():
    """Pull board_set_t out of board.h as (name, c_type) in order."""
    text = open(HEADER, encoding="utf-8", errors="replace").read()
    m = re.search(r"typedef struct \{(.*?)\} board_set_t;", text, re.S)
    if not m:
        raise SystemExit("board_set_t not found in %s" % HEADER)
    out = []
    for line in m.group(1).splitlines():
        line = re.sub(r"/\*.*?\*/", "", line)
        line = line.split("//")[0].strip()
        if not line or not line.endswith(";"):
            continue
        mm = re.match(r"(\w+)\s+(.*);$", line)
        if not mm or mm.group(1) not in C_SIZE:
            continue
        ctype = mm.group(1)
        for part in mm.group(2).split(","):
            part = part.strip()
            arr = re.match(r"(\w+)\[(\d+)\]$", part)
            if arr:
                for i in range(int(arr.group(2))):
                    out.append(("%s%d" % (arr.group(1), i), ctype))
            else:
                out.append((part, ctype))
    return out


fields = parse_header()
check(len(fields) == len(uc.SETTINGS),
      "the header has %d fields, uartctl has %d"
      % (len(fields), len(uc.SETTINGS)))

for (hn, ht), (pn, pf) in zip(fields, uc.SETTINGS):
    check(hn == pn, "field order: header says %r, uartctl says %r" % (hn, pn))
    check(PY_FMT[ht] == pf,
          "%s is %s in the header (%r) but %r in uartctl" % (hn, ht, PY_FMT[ht], pf))

# No padding is assumed anywhere: every field has to sit where the compiler
# puts it, which for this struct means natural alignment with no holes.
off = 0
for name, ctype in fields:
    size = C_SIZE[ctype]
    check(off % size == 0,
          "%s would be padded: offset %d is not a multiple of %d"
          % (name, off, size))
    check(uc.offset_of(name)[0] == off,
          "%s: header puts it at %d, uartctl at %d"
          % (name, off, uc.offset_of(name)[0]))
    off += size
check(struct.calcsize(uc.SET_FMT) == off,
      "total size: header %d, uartctl %d" % (off, struct.calcsize(uc.SET_FMT)))

# The frame the tool builds has to match what src/board/uartctl.c parses.
c = uc.Ctl(None)
f = c.frame(uc.READ, b"\x00\x30\x00\x08\x10")
check(f[0] == 0x68 and f[3] == 0x68 and f[-1] == 0x16, "frame markers")
check(f[1] == f[2] == 5, "frame length bytes")
check(f[4] == 0x00 and f[5] == 0x00, "frame direction, to the device")
check(f[-2] == (sum(f[4:-2]) & 0xFF), "frame checksum")

# A reply has to be found even with the firmware's log text around it.
class FakeLink:
    def __init__(self, data):
        self.data = data

    def flush_input(self):
        pass

    def write(self, b):
        pass

    def read(self, timeout):
        return self.data

body = bytes([0x80, 0x00, uc.HELLO]) + b"CBD\x01\x10\x20\x30\x40\x01\x00"
good = bytes([0x68, len(body) - 3, len(body) - 3, 0x68]) + body \
    + bytes([sum(body) & 0xFF, 0x16])
rep = uc.Ctl(FakeLink(b"blob 1 head 1745\n" + good + b"\nrsa2fh ")).talk(uc.HELLO)
check(rep is not None and rep[:3] == b"CBD",
      "the reply has to be found inside the firmware's log chatter")

rep = uc.Ctl(FakeLink(b"nothing useful here at all")).talk(uc.HELLO)
check(rep is None, "noise alone must not look like a reply")

print("%d checks failed" % fails)
sys.exit(1 if fails else 0)
