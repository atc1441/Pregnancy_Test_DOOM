"""Talk to the running firmware over the three test points.

The flasher in uartflash.py talks to the bootloader, which is gone once the
game starts. This talks to the game itself: read and write memory, read and
change the settings, and hand control back to the bootloader when a flash is
wanted after all. On a bench without a J-Link it is the only way to see what
the firmware is doing.

    python uartctl.py --port COM3 hello
    python uartctl.py --port COM3 read 0x20000000 64
    python uartctl.py --port COM3 write 0x20000000 deadbeef
    python uartctl.py --port COM3 settings
    python uartctl.py --port COM3 set bl_pct 80
    python uartctl.py --port COM3 save
    python uartctl.py --port COM3 boot

The wiring and the frame format are the bootloader's, described in
docs/uart-bootloader.md; the commands here are the firmware's own, numbered
from 0x40 so that nothing can be mistaken for a bootloader command. See
docs/uart-control.md.
"""

import argparse
import datetime
import os
import struct
import sys

# -I keeps the script's own directory off sys.path, and the project runs its
# tools that way. Without this the import below fails for the documented
# command line, not for an unusual one.
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from uartflash import SerialLink  # noqa: E402

HELLO, READ, WRITE, SET_GET, SET_PUT, SET_SAVE, BOOT, TIME = range(0x40, 0x48)

# The firmware counts seconds from 2000-01-01 00:00, local time.
EPOCH = datetime.datetime(2000, 1, 1)

# board_set_t from src/board/board.h, in order. Keep the two in step.
SETTINGS = (
    ("tx0", "H"), ("tx1", "H"), ("ty0", "H"), ("ty1", "H"),
    ("touch_ok", "B"), ("opt_ok", "B"), ("standby_min", "B"), ("snd_on", "B"),
    ("opt_dac1", "H"), ("opt_vref", "H"),
) + tuple(("opt_base%d" % i, "h") for i in range(7)) + (
    ("lang", "B"), ("bl_pct", "B"),
)
SET_FMT = "<" + "".join(f for _, f in SETTINGS)


def offset_of(name):
    off = 0
    for n, f in SETTINGS:
        if n == name:
            return off, f
        off += struct.calcsize(f)
    raise SystemExit("no setting called %r -- have: %s"
                     % (name, ", ".join(n for n, _ in SETTINGS)))


class Ctl:
    def __init__(self, link):
        self.link = link

    def frame(self, cmd, data=b""):
        body = bytes([0x00, 0x00, cmd]) + data
        cs = sum(body) & 0xFF
        return bytes([0x68, len(data), len(data), 0x68]) + body + bytes([cs, 0x16])

    def talk(self, cmd, data=b"", timeout=1.0):
        """Send one command and return its payload, or None if nothing came."""
        self.link.flush_input()
        self.link.write(self.frame(cmd, data))
        raw = self.link.read(timeout)
        # The firmware mirrors its own log on this line, so the answer has to
        # be picked out of whatever else is in flight rather than assumed to
        # start at byte zero.
        for i in range(len(raw) - 8):
            if raw[i] != 0x68 or raw[i + 3] != 0x68:
                continue
            n = raw[i + 1]
            if raw[i + 2] != n or i + 9 + n > len(raw):
                continue
            if raw[i + 4] != 0x80 or raw[i + 6] != cmd:
                continue
            body = raw[i + 4:i + 7 + n]
            if raw[i + 7 + n] != (sum(body) & 0xFF) or raw[i + 8 + n] != 0x16:
                continue
            return bytes(raw[i + 7:i + 7 + n])
        return None


def need(rep, what):
    if rep is None:
        raise SystemExit("no answer to %s -- is the game running, and is this "
                         "the right port?" % what)
    return rep


def cmd_hello(c, a):
    rep = need(c.talk(HELLO), "hello")
    sig, ms, blob, stick = rep[:3].decode("latin1"), \
        int.from_bytes(rep[4:8], "little"), rep[8], rep[9]
    print("signature  : %s v%d" % (sig, rep[3]))
    print("uptime     : %d ms" % ms)
    print("game data  : %s" % ("loaded" if blob else "missing"))
    print("test stick : %s" % ("in the head" if stick else "out"))
    return 0


def cmd_read(c, a):
    addr, left, out = a.addr, a.length, bytearray()
    while left:
        n = min(120, left)
        rep = need(c.talk(READ, struct.pack("<IB", addr + len(out), n)), "read")
        if len(rep) < 4:
            raise SystemExit("0x%08X is not readable" % (addr + len(out)))
        out += rep[4:]
        if len(rep) - 4 < n:       # the device shortened it; take what came
            break
        left -= n
    for i in range(0, len(out), 16):
        row = out[i:i + 16]
        print("%08X  %-47s  %s" % (addr + i, " ".join("%02x" % b for b in row),
              "".join(chr(b) if 32 <= b < 127 else "." for b in row)))
    return 0


def cmd_write(c, a):
    data = bytes.fromhex(a.hex)
    done = 0
    while done < len(data):
        part = data[done:done + 64]
        rep = need(c.talk(WRITE, struct.pack("<I", a.addr + done) + part), "write")
        n = rep[4] if len(rep) >= 5 else 0
        if n == 0:
            raise SystemExit("0x%08X is not writable (RAM and peripherals only "
                             "-- flash belongs to the bootloader)" % (a.addr + done))
        done += n
    print("%d bytes written at 0x%08X" % (done, a.addr))
    return 0


def cmd_settings(c, a):
    rep = need(c.talk(SET_GET), "settings")
    size = struct.calcsize(SET_FMT)
    if len(rep) < size:
        print("the device sent %d bytes, this tool expects %d -- board_set_t "
              "and SETTINGS here are out of step" % (len(rep), size))
        return 1
    vals = struct.unpack(SET_FMT, rep[:size])
    for (name, _), v in zip(SETTINGS, vals):
        print("%-12s %d" % (name, v))
    return 0


def cmd_set(c, a):
    off, fmt = offset_of(a.name)
    rep = need(c.talk(SET_PUT, bytes([off]) + struct.pack("<" + fmt, a.value)),
               "set")
    if len(rep) < 2 or rep[1] == 0:
        raise SystemExit("the device refused that offset")
    print("%s = %d (not saved yet -- 'save' writes it to flash)"
          % (a.name, a.value))
    return 0


def cmd_save(c, a):
    rep = need(c.talk(SET_SAVE, timeout=3.0), "save")
    print("saved" if rep and rep[0] else "the device could not save")
    return 0 if rep and rep[0] else 1


def set_clock(c, when=None):
    """Put a time on the device's RTC and read back what stuck.

    Used by the flasher as well: a freshly flashed device comes up with a
    clock nobody has set, and the host doing the flashing knows the time.
    """
    when = when or datetime.datetime.now()
    secs = int((when - EPOCH).total_seconds())
    if secs < 0:
        raise SystemExit("the firmware counts from 2000; %s is before that" % when)
    rep = c.talk(TIME, struct.pack("<I", secs), timeout=2.0)
    if rep is None or len(rep) < 5:
        return None
    got = EPOCH + datetime.timedelta(seconds=int.from_bytes(rep[:4], "little"))
    return got, bool(rep[4])


def cmd_time(c, a):
    if a.show:
        rep = need(c.talk(TIME), "time")
        got = EPOCH + datetime.timedelta(seconds=int.from_bytes(rep[:4], "little"))
        print("%s  (%s)" % (got.strftime("%Y-%m-%d %H:%M:%S"),
                            "running" if rep[4] else "not set"))
        return 0
    r = set_clock(c)
    if r is None:
        raise SystemExit("no answer to time -- is the game running?")
    got, valid = r
    print("clock set to %s%s" % (got.strftime("%Y-%m-%d %H:%M:%S"),
                                 "" if valid else " (the device says it is not running)"))
    return 0


def cmd_boot(c, a):
    c.talk(BOOT, timeout=0.3)
    print("restarted. The bootloader's window is open for about 100 ms, so a "
          "flash has to knock now; left alone, the firmware is back in a "
          "couple of seconds and will answer again.")
    return 0


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--port", default="COM3")
    p.add_argument("--baud", type=int, default=115200)
    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser("hello")
    q = sub.add_parser("read"); q.add_argument("addr", type=lambda s: int(s, 0))
    q.add_argument("length", type=lambda s: int(s, 0))
    q = sub.add_parser("write"); q.add_argument("addr", type=lambda s: int(s, 0))
    q.add_argument("hex")
    sub.add_parser("settings")
    q = sub.add_parser("set"); q.add_argument("name")
    q.add_argument("value", type=lambda s: int(s, 0))
    sub.add_parser("save")
    q = sub.add_parser("time")
    q.add_argument("--show", action="store_true",
                   help="only read the clock, do not set it")
    sub.add_parser("boot")
    a = p.parse_args(argv)
    link = SerialLink(a.port, a.baud)
    try:
        return globals()["cmd_" + a.cmd](Ctl(link), a)
    finally:
        link.close()


if __name__ == "__main__":
    sys.exit(main())
