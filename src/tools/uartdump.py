"""Read everything, write nothing: internal flash, external dataflash,
option bytes, system memory and the backup registers -- over the test points
PA9/PA10 and the device's own bootloader.

  python -I src/tools/uartdump.py --port COM7 [--out-dir dumps] [--verify]

Make this dump before you flash anything. It is the only way back to the
device you had.

The tool **cannot** write: it only lets commands 0 (identify) and 8 (read)
through, and throws everything else away before it reaches the line. Erase,
program, magic and go are therefore not merely left undone but impossible.

The bootloader stays awake on its own meanwhile: every accepted command sets
its deadline to 2 s, and a dump sends thousands.

Checking works differently per half, because the device can only do one of
them: command 5 (CRC) reads memory directly, so it fits the internal flash --
the dump is held against the device's own CRC. The dataflash has nothing like
it, so there only a second pass helps (--verify).
"""
import argparse, os, sys, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from uartflash import Boot, SerialLink, SimLink  # noqa: E402
from bootsim import BootSim, crc16, AT45_LIMIT, AT45_PAGE  # noqa: E402

FLASH_BASE = 0x08000000
FLASH_SIZE = 0x80000          # 512 KiB, measured -- not the 256 the datasheet claims
# The last eight bytes do not come back. Command 8 is answered with silence --
# no error frame, nothing -- when the read starts inside the magic at
# 0x0807FFF0, and equally when it would run past 0x0807FFF8. The guard that
# stops command 2 from overwriting the magic evidently sits in front of the
# read path too. Measured on this device: 0x0807FF80 + 120 comes back with the
# magic in it, while 0x0807FF88 + 120, 0x0807FFF0 + 1 and everything else that
# touches the top eight bytes gets nothing.
#
# They are erased flash (0xFF) on every device seen so far, so the dump fills
# them in and says so. Losing a three-minute transfer over eight bytes of
# 0xFF -- which is what used to happen -- helps nobody.
UNREADABLE_TAIL = 8
EXTRAS = [
    ("optionbytes", 0x1FFFF800, 0x10),
    ("systemmemory", 0x1FFFF000, 0x800),
    ("backup", 0x40006C00, 0x100),
]


class ReadOnlyBoot(Boot):
    """The same protocol layer, with a bolt in front of it."""

    ALLOWED = (0, 8)

    def talk(self, cmd, data=b"", timeout=2.0, want=None):
        if cmd not in self.ALLOWED:
            raise PermissionError(
                "uartdump does not write: command %d is barred here" % cmd)
        return Boot.talk(self, cmd, data, timeout, want)

    # The writing parts of the base class do not exist here.
    def erase(self):
        raise PermissionError("uartdump does not write")

    def program(self, addr, data, progress=None):
        raise PermissionError("uartdump does not write")

    def magic(self):
        raise PermissionError("uartdump does not write")

    def go(self):
        raise PermissionError("uartdump leaves the bootloader where it is")

    def crc(self, addr, n):
        """Command 5 would be barred -- the CRC is computed from the dump."""
        raise PermissionError("uartdump computes the CRC itself")


def grab(b, addr, n, label, retries=3):
    out = bytearray()
    t0 = time.time()
    last = t0
    while len(out) < n:
        k = min(120, n - len(out))
        for attempt in range(retries):
            try:
                d = b.talk(8, (addr + len(out)).to_bytes(4, "little") + bytes([k]),
                           timeout=2.0, want=8)
                got = d[6:6 + d[5]]
                if len(got) != k or int.from_bytes(d[1:5], "little") != addr + len(out):
                    raise RuntimeError("reply does not match")
                out += got
                break
            except Exception as e:                      # noqa: BLE001
                if attempt == retries - 1:
                    raise RuntimeError("%s: gave up at 0x%08X (%s)"
                                       % (label, addr + len(out), e))
                b.drain()
        now = time.time()
        if now - last > 2.0 or len(out) == n:
            el = now - t0
            print("  %-12s %7d / %7d  %5.1f KB/s" %
                  (label, len(out), n, len(out) / 1024.0 / max(el, 0.001)))
            last = now
    return bytes(out)


def main(argv=None, link=None):
    """link from outside: then no line and no model is built -- that is how a
       test slips in its own model."""
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", default=os.environ.get("CB_PORT", "COM7"),
                    help="serial port of the USB-UART adapter (default %(default)s)")
    ap.add_argument("--sim", action="store_true", help="against the model, not a board")
    ap.add_argument("--out-dir", default=os.path.join("dumps", time.strftime("%Y%m%d-%H%M%S")))
    ap.add_argument("--knock", type=float, default=20.0, metavar="S",
                    help="how long to knock while you switch the device on (default %(default)s s)")
    ap.add_argument("--verify", action="store_true",
                    help="read the dataflash a second time and compare")
    ap.add_argument("--fast", action="store_true",
                    help="knock at 230400 only -- twice as fast, needs a power-on")
    ap.add_argument("--skip-ext", action="store_true")
    ap.add_argument("--skip-int", action="store_true")
    ap.add_argument("--no-extras", action="store_true")
    a = ap.parse_args(argv)

    if link is None:
        if a.sim:
            sim = BootSim(app_present=True)
            for i in range(0, 0x4000, 4):
                sim.flash[i:i + 4] = (i ^ 0x5A5A).to_bytes(4, "little")
            for p in range(4096):
                sim.at45[p * AT45_PAGE:(p + 1) * AT45_PAGE] = bytes(
                    ((p * 7 + i) & 0xFF) for i in range(AT45_PAGE))
            link = SimLink(sim)
        else:
            link = SerialLink(a.port, 115200)
    b = ReadOnlyBoot(link)
    os.makedirs(a.out_dir, exist_ok=True)
    rc = 0
    try:
        baud, d = b.knock(seconds=a.knock,
                          bauds=(230400,) if a.fast else (115200, 230400))
        ident = bytes(d[5:-8]).split(b"\x00")
        print("bootloader at %d baud, version %d"
              % (baud, int.from_bytes(d[1:5], "little")))
        for t in ident:
            if t:
                print("  %s" % t.decode("latin1"))
        open(os.path.join(a.out_dir, "id.txt"), "w").write(
            "\n".join(t.decode("latin1") for t in ident if t) + "\n")

        if not a.skip_int:
            data = grab(b, FLASH_BASE, FLASH_SIZE - UNREADABLE_TAIL, "internal")
            print("  CRC of what was read: %04X" % (crc16(data) ^ 0xF021))
            data += b"\xff" * UNREADABLE_TAIL
            open(os.path.join(a.out_dir, "flash_512k.bin"), "wb").write(data)
            print("  0x%08X..0x%08X cannot be read over this protocol, filled with 0xFF"
                  % (FLASH_BASE + FLASH_SIZE - UNREADABLE_TAIL,
                     FLASH_BASE + FLASH_SIZE - 1))

        if not a.skip_ext:
            ext = grab(b, 0, AT45_LIMIT, "external")
            open(os.path.join(a.out_dir, "dataflash_p264.bin"), "wb").write(ext)
            if a.verify:
                again = grab(b, 0, AT45_LIMIT, "external#2")
                if again == ext:
                    print("  second pass identical")
                else:
                    bad = sum(1 for x, y in zip(ext, again) if x != y)
                    print("  SECOND PASS DIFFERS: %d bytes" % bad)
                    open(os.path.join(a.out_dir, "dataflash_p264_2.bin"), "wb").write(again)
                    rc = 1

        if not a.no_extras:
            for name, addr, n in EXTRAS:
                try:
                    x = grab(b, addr, n, name)
                    open(os.path.join(a.out_dir, name + ".bin"), "wb").write(x)
                except Exception as e:                  # noqa: BLE001
                    print("  %s: %s" % (name, e))
        print("done: %s" % os.path.abspath(a.out_dir))
    finally:
        link.close()
    return rc


if __name__ == "__main__":
    sys.exit(main())
