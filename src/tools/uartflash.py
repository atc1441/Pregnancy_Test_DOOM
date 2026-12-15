"""Flash the device through its own bootloader, over the test points PA9/PA10.

The protocol is described in docs/uart-bootloader.md; it was read out of the
stock firmware. This flasher can do both things the bootloader can do: the
internal flash (the application) and the external dataflash (the game data) --
it sees both in one address space.

  python -I src/tools/uartflash.py [--port COM7] [--sim] COMMAND ...

Commands:
  id                          talk to the bootloader and print who it is
  erase                       erase the application (takes the magic with it)
  read ADDR LEN [-o file]     read, from flash/RAM/registers or the dataflash
  write ADDR file             raw write, the address decides where it lands
  app file [--base ADDR]      erase, write, verify by CRC, set the magic
  blob file                   the Doom data into the dataflash, with readback
  ext file                    a page-form image (264 B) raw into the dataflash
  restore dir                 play back a dump made by uartdump.py
  go                          leave the bootloader, start the application

Addresses: **below 0x108000 the dataflash** (page = addr/264, rest = offset),
above it the MCU address itself. 0x108000 is 4096 times 264.

Getting in: after power-on the bootloader listens for 50 ms at 115200 and then
50 ms at 230400, and then jumps into the application -- unless the magic is
missing, in which case it stays. Every accepted command holds it open for
another 2 s. So this flasher sends command 0 in a continuous stream, on both
baud rates, and catches it inside that window: start the tool, then switch the
device on.
"""
import argparse, os, sys, time

PROJ = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bootsim import (BootSim, crc16, AT45_LIMIT, AT45_PAGE, MAGIC_ADDR,  # noqa: E402
                     APP_BASE, FLASH_BASE)

CHUNK = 248          # multiple of 4, plus 4 address bytes, below the 255 byte frame


def default_port():
    """A plain guess, overridable with --port or $CB_PORT."""
    if os.name == "nt":
        return "COM7"
    for cand in ("/dev/ttyUSB0", "/dev/ttyACM0"):
        if os.path.exists(cand):
            return cand
    return "/dev/ttyUSB0"


# ------------------------------------------------------------------------ link
class SerialLink:
    def __init__(self, port, baud):
        import serial
        self.ser = serial.Serial(port, baud, bytesize=serial.EIGHTBITS,
                                 parity=serial.PARITY_EVEN, stopbits=serial.STOPBITS_ONE,
                                 timeout=0.05)

    def set_baud(self, baud):
        self.ser.baudrate = baud

    def write(self, data):
        self.ser.write(data)

    def read(self, timeout):
        end = time.time() + timeout
        out = bytearray()
        while time.time() < end:
            b = self.ser.read(256)
            if b:
                out += b
                end = time.time() + 0.02       # let the tail run in
            elif out:
                break
        return bytes(out)

    def close(self):
        self.ser.close()


class SimLink:
    """The same against the model in bootsim.py -- for tests without a wire."""

    def __init__(self, sim):
        self.sim = sim
        self.buf = bytearray()

    def set_baud(self, baud):
        pass

    def write(self, data):
        self.buf += self.sim.feed(data)

    def read(self, timeout):
        out, self.buf = bytes(self.buf), bytearray()
        return out

    def close(self):
        pass


# -------------------------------------------------------------------- protocol
class Boot:
    def __init__(self, link, verbose=False):
        self.link = link
        self.verbose = verbose

    @staticmethod
    def frame(cmd, data=b""):
        cs = (cmd + sum(data)) & 0xFF
        return bytes([0x68, len(data), len(data), 0x68, 0x00, 0x00, cmd]) + \
            bytes(data) + bytes([cs, 0x16])

    @staticmethod
    def parse(raw):
        """Every reply in a heap of bytes: ('ack',) or ('frame', cmd, data)."""
        out, i = [], 0
        while i < len(raw):
            if raw[i] == 0x90:
                out.append(("ack", None, b""))
                i += 1
                continue
            if raw[i] != 0x68 or i + 9 > len(raw):
                i += 1
                continue
            ln = raw[i + 1]
            end = i + 9 + ln
            if end > len(raw) or raw[i + 2] != ln or raw[i + 3] != 0x68:
                i += 1
                continue
            cmd = raw[i + 6]
            data = raw[i + 7:i + 7 + ln]
            cs = (raw[i + 4] + raw[i + 5] + cmd + sum(data)) & 0xFF
            if raw[end - 2] == cs and raw[end - 1] == 0x16:
                out.append(("frame", cmd, bytes(data)))
                i = end
            else:
                i += 1
        return out

    def talk(self, cmd, data=b"", timeout=2.0, want=None):
        self.link.write(self.frame(cmd, data))
        raw = self.link.read(timeout)
        rep = self.parse(raw)
        if not rep:
            raise RuntimeError("no answer to command %d (%d bytes of noise)"
                               % (cmd, len(raw)))
        if want is not None:
            for kind, c, d in rep:
                if kind == "frame" and c == want:
                    return d
            raise RuntimeError("command %d: no frame %d, got %r instead"
                               % (cmd, want, [r[0] for r in rep]))
        return rep

    # -- getting in ------------------------------------------------------------
    def knock(self, seconds=8.0, bauds=(115200, 230400)):
        """Command 0 in a continuous stream, until it answers.

        The window is 50 ms wide. A frame is 9 bytes, so at 115200 with 11
        bits a character just under 0.9 ms -- only one of them has to fall
        inside. That is why this does not send one frame and wait (the line
        would be idle most of the time and the window could pass empty) but a
        block of 60 frames in one go: that keeps the line busy for 50 ms. The
        first accepted frame sets the device's own deadline to 2 s, and from
        there it is calm.

        Passing only 230400 aims at the second window (50..100 ms after
        power-on). Anything that arrives earlier at the wrong baud rate is
        thrown away by the device's state machine anyway. It needs a real
        power-on -- and afterwards everything runs twice as fast, because an
        accepted command freezes the baud rate."""
        ping = self.frame(0) * 60
        end = time.time() + seconds
        while time.time() < end:
            for baud in bauds:
                self.link.set_baud(baud)
                for _ in range(3):
                    self.link.write(ping)
                    raw = self.link.read(0.12)
                    for kind, c, d in self.parse(raw):
                        if kind == "frame" and c == 0:
                            self.drain()
                            return baud, d
        raise RuntimeError("the bootloader does not answer -- switch the device "
                           "off and on while this is running")

    def drain(self):
        """Clear what the knocking left in the line: each of the 60 frames
        gets an answer, and nobody wants those any more."""
        while self.link.read(0.15):
            pass

    # -- building blocks -------------------------------------------------------
    def erase(self):
        self.talk(1, timeout=20.0)

    def read_mem(self, addr, n):
        out = bytearray()
        while n:
            k = min(120, n)
            d = self.talk(8, addr.to_bytes(4, "little") + bytes([k]), want=8)
            if d[0] != 0 or int.from_bytes(d[1:5], "little") != addr:
                raise RuntimeError("read reply does not match 0x%X" % addr)
            got = d[6:6 + d[5]]
            if len(got) != k:
                raise RuntimeError("0x%X: expected %d bytes, got %d"
                                   % (addr, k, len(got)))
            out += got
            addr += k
            n -= k
        return bytes(out)

    def program(self, addr, data, progress=None, force=False):
        """Write. Below 0x08003000 only with force -- that is where the
        bootloader lives. Command 1 never erases it, so writing there would
        only clear more of its bits and leave it useless: the one way in over
        three wires would be shut. The device itself does not stop this, it
        only guards the magic."""
        if not force and FLASH_BASE <= addr < APP_BASE:
            raise RuntimeError("0x%08X is inside the bootloader (below 0x%08X) -- "
                               "that shuts the UART way. --force if it must be"
                               % (addr, APP_BASE))
        if len(data) % 4:
            data += b"\xff" * (4 - len(data) % 4)
        off = 0
        while off < len(data):
            part = data[off:off + CHUNK]
            rep = self.talk(2, (addr + off).to_bytes(4, "little") + part, timeout=5.0)
            for kind, c, d in rep:
                if kind == "frame" and c == 2:
                    raise RuntimeError("write error %d at 0x%08X"
                                       % (d[0], int.from_bytes(d[1:5], "little")))
            off += len(part)
            if progress and (off % (CHUNK * 40) == 0 or off >= len(data)):
                progress(off, len(data))

    def crc(self, addr, n):
        self.talk(5)                                   # reset the running state
        d = self.talk(5, addr.to_bytes(4, "little") + n.to_bytes(4, "little"),
                      timeout=20.0, want=5)
        return int.from_bytes(d[1:3], "little")

    def magic(self):
        rep = self.talk(3, timeout=5.0)
        for kind, c, d in rep:
            if kind == "frame" and c == 2:
                raise RuntimeError("the magic could not be written")

    def go(self):
        self.link.write(self.frame(7))
        self.link.read(0.3)


# ------------------------------------------------------------------ conversion
def blob_to_pages(blob):
    """The firmware puts 256 bytes in every 264-byte page. The bootloader
    addresses all 264. So pad page by page -- and completely: a page is only
    written once its 66th word arrives."""
    out = bytearray()
    for off in range(0, len(blob), 256):
        page = blob[off:off + 256]
        out += page + b"\xff" * (256 - len(page)) + b"\xff" * 8
    return bytes(out)


# --------------------------------------------------------------------- commands
def cmd_id(b, a):
    baud, d = b.knock(seconds=_secs(a), bauds=_bauds(a))
    print("bootloader at %d baud" % baud)
    print("  version %d" % int.from_bytes(d[1:5], "little"))
    for t in bytes(d[5:-8]).split(b"\x00"):
        if t:
            print("  %s" % t.decode("latin1"))
    print("  magic address 0x%08X" % int.from_bytes(d[-4:], "little"))
    return 0


def cmd_read(b, a):
    b.knock(seconds=_secs(a), bauds=_bauds(a))
    data = b.read_mem(int(a.addr, 0), int(a.len, 0))
    if a.out:
        open(a.out, "wb").write(data)
        print("%d bytes to %s" % (len(data), a.out))
    else:
        for i in range(0, len(data), 16):
            print("%08X  %s" % (int(a.addr, 0) + i, data[i:i + 16].hex(" ")))
    return 0


def cmd_write(b, a):
    b.knock(seconds=_secs(a), bauds=_bauds(a))
    data = open(a.file, "rb").read()
    b.program(int(a.addr, 0), data, progress=_bar, force=a.force)
    print("%d bytes written" % len(data))
    return 0


def cmd_erase(b, a):
    b.knock(seconds=_secs(a), bauds=_bauds(a))
    b.erase()
    print("application erased -- the magic went with it, so the bootloader now stays")
    return 0


def _bar(done, total):
    print("  %7d / %d" % (done, total))


def cmd_app(b, a):
    base = int(a.base, 0)
    data = open(a.file, "rb").read()
    if len(data) % 4:
        data += b"\xff" * (4 - len(data) % 4)
    sp = int.from_bytes(data[0:4], "little")
    pc = int.from_bytes(data[4:8], "little")
    print("%s: %d bytes to 0x%08X" % (os.path.basename(a.file), len(data), base))
    print("  vector: SP 0x%08X  reset 0x%08X" % (sp, pc))
    if not (base <= (pc & ~1) < base + len(data)):
        print("  CAREFUL: the reset vector does not point into this image.")
        print("  An image for this bootloader must be linked for 0x%08X." % base)
        if not a.force:
            return 1
    if base + len(data) > MAGIC_ADDR:
        print("  does not fit: the image would reach the magic at 0x%08X" % MAGIC_ADDR)
        return 1
    b.knock(seconds=_secs(a), bauds=_bauds(a))
    if a.backup:
        _backup(b, a.backup)
    print("erasing ...")
    b.erase()
    print("writing ...")
    b.program(base, data, progress=_bar)
    want = crc16(data) ^ 0xF021
    got = b.crc(base, len(data))
    print("CRC: device %04X, expected %04X -- %s"
          % (got, want, "same" if got == want else "DIFFERENT"))
    if got != want:
        return 1
    b.magic()
    print("magic set")
    if a.go:
        b.go()
        print("started")
    return 0


def cmd_blob(b, a):
    blob = open(a.file, "rb").read()
    pages = blob_to_pages(blob)
    print("%s: %d bytes = %d pages of 256, as %d bytes of 264"
          % (os.path.basename(a.file), len(blob), (len(blob) + 255) // 256, len(pages)))
    if len(pages) > AT45_LIMIT:
        print("  does not fit in the dataflash (%d bytes)" % AT45_LIMIT)
        return 1
    b.knock(seconds=_secs(a), bauds=_bauds(a))
    if a.backup:
        _backup(b, a.backup)
    print("writing ...")
    b.program(0, pages, progress=_bar)
    step = 1 if a.full_verify else max(1, len(pages) // AT45_PAGE // 64)
    bad = 0
    print("checking (%s) ..." % ("every page" if step == 1 else "every %dth page" % step))
    for p in range(0, len(pages) // AT45_PAGE, step):
        got = b.read_mem(p * AT45_PAGE, AT45_PAGE)
        if got != pages[p * AT45_PAGE:(p + 1) * AT45_PAGE]:
            print("  page %d differs" % p)
            bad += 1
    print("%d pages differ" % bad)
    return 1 if bad else 0


def cmd_ext(b, a):
    """Write an image in the device's page form (264 bytes a page), which is
    exactly what uartdump.py wrote out -- with no conversion."""
    data = open(a.file, "rb").read()
    if len(data) % AT45_PAGE:
        print("  %s is not a multiple of %d -- is that a dump in page form?"
              % (os.path.basename(a.file), AT45_PAGE))
        return 1
    if len(data) > AT45_LIMIT:
        print("  does not fit in the dataflash")
        return 1
    b.knock(seconds=_secs(a), bauds=_bauds(a))
    if a.backup:
        _backup(b, a.backup)
    print("%s: writing %d pages ..." % (os.path.basename(a.file), len(data) // AT45_PAGE))
    b.program(0, data, progress=_bar)
    return _check_at45(b, data, a)


def _check_at45(b, data, a):
    npages = len(data) // AT45_PAGE
    step = 1 if a.full_verify else max(1, npages // 64)
    bad = 0
    print("checking (%s) ..." % ("every page" if step == 1 else "every %dth page" % step))
    for p in range(0, npages, step):
        if b.read_mem(p * AT45_PAGE, AT45_PAGE) != data[p * AT45_PAGE:(p + 1) * AT45_PAGE]:
            print("  page %d differs" % p)
            bad += 1
    print("%d pages differ" % bad)
    return 1 if bad else 0


def cmd_restore(b, a):
    """The way back to a dump made by uartdump.py -- over the same three wires.

    Two things cannot be written and need not be: pages 0 to 5 (the bootloader,
    which command 1 never erases) and the magic, which command 2 refuses
    outright. Command 3 sets the magic at the end, if the dump had one."""
    d = a.dir
    fi = os.path.join(d, "flash_512k.bin")
    fe = os.path.join(d, "dataflash_p264.bin")
    have_i, have_e = os.path.isfile(fi), os.path.isfile(fe)
    if not (have_i or have_e):
        print("  neither flash_512k.bin nor dataflash_p264.bin in %s" % d)
        return 1
    b.knock(seconds=_secs(a), bauds=_bauds(a))
    if a.backup:
        _backup(b, a.backup)
    rc = 0
    if have_i and not a.skip_int:
        img = open(fi, "rb").read()
        off = APP_BASE - FLASH_BASE
        end = MAGIC_ADDR - FLASH_BASE
        body = img[off:end]
        while body and body[-1] == 0xFF:
            body = body[:-1]
        body += b"\xff" * ((-len(body)) % 4)
        magic = int.from_bytes(img[end:end + 4], "little") if len(img) >= end + 4 else 0
        print("internal: %d bytes from 0x%08X (bootloader stays, magic comes last)"
              % (len(body), APP_BASE))
        b.erase()
        b.program(APP_BASE, body, progress=_bar)
        want = crc16(body) ^ 0xF021
        got = b.crc(APP_BASE, len(body))
        print("  CRC: device %04X, expected %04X -- %s"
              % (got, want, "same" if got == want else "DIFFERENT"))
        if got != want:
            rc = 1
        elif magic == 0x87654321:
            b.magic()
            print("  magic set")
        else:
            print("  the dump held no magic -- none is set")
    if have_e and not a.skip_ext:
        ext = open(fe, "rb").read()
        print("external: writing %d pages ..." % (len(ext) // AT45_PAGE))
        b.program(0, ext, progress=_bar)
        rc |= _check_at45(b, ext, a)
    return rc


def _backup(b, outdir):
    """Fetch everything before writing. It costs a couple of minutes and has
    already saved an evening: a dump of the stock device is the only way back,
    and there is no second source for it."""
    import uartdump as ud
    os.makedirs(outdir, exist_ok=True)
    print("backing up to %s ..." % outdir)
    open(os.path.join(outdir, "flash_512k.bin"), "wb").write(
        ud.grab(b, ud.FLASH_BASE, ud.FLASH_SIZE, "internal"))
    open(os.path.join(outdir, "dataflash_p264.bin"), "wb").write(
        ud.grab(b, 0, AT45_LIMIT, "external"))
    print("backup done")


def _bauds(a):
    return (230400,) if getattr(a, "fast", False) else (115200, 230400)


def _secs(a):
    """How long to keep knocking. Callers that build their own namespace
    (the tests do) need not carry the option."""
    return float(getattr(a, "knock", None) or 20.0)


def cmd_go(b, a):
    b.knock(seconds=_secs(a), bauds=_bauds(a))
    b.go()
    print("started")
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", default=os.environ.get("CB_PORT", default_port()),
                    help="serial port of the USB-UART adapter (default %(default)s)")
    ap.add_argument("--sim", action="store_true", help="against the model, not a board")
    ap.add_argument("--sim-app", action="store_true", help="model with a valid app")
    ap.add_argument("--knock", type=float, default=20.0, metavar="S",
                    help="how long to knock while you switch the device on (default %(default)s s)")
    ap.add_argument("--fast", action="store_true",
                    help="knock at 230400 only -- twice as fast, needs a power-on")
    ap.add_argument("--backup", metavar="DIR",
                    help="dump everything to DIR before the first write")
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("id")
    p = sub.add_parser("read"); p.add_argument("addr"); p.add_argument("len")
    p.add_argument("-o", "--out")
    p = sub.add_parser("write"); p.add_argument("addr"); p.add_argument("file")
    p.add_argument("--force", action="store_true", help="write into the bootloader too")
    sub.add_parser("erase")
    p = sub.add_parser("app"); p.add_argument("file")
    p.add_argument("--base", default=hex(APP_BASE)); p.add_argument("--go", action="store_true")
    p.add_argument("--force", action="store_true")
    p = sub.add_parser("blob"); p.add_argument("file")
    p.add_argument("--full-verify", action="store_true")
    p = sub.add_parser("ext"); p.add_argument("file")
    p.add_argument("--full-verify", action="store_true")
    p = sub.add_parser("restore"); p.add_argument("dir")
    p.add_argument("--full-verify", action="store_true")
    p.add_argument("--skip-int", action="store_true")
    p.add_argument("--skip-ext", action="store_true")
    sub.add_parser("go")
    a = ap.parse_args()

    if a.sim:
        link = SimLink(BootSim(app_present=a.sim_app))
    else:
        link = SerialLink(a.port, 115200)
    b = Boot(link)
    try:
        return {"id": cmd_id, "read": cmd_read, "write": cmd_write, "erase": cmd_erase,
                "app": cmd_app, "blob": cmd_blob, "ext": cmd_ext,
                "restore": cmd_restore, "go": cmd_go}[a.cmd](b, a)
    finally:
        link.close()


if __name__ == "__main__":
    sys.exit(main())
