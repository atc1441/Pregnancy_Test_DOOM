"""Pull what is on the glass over SWD and write it to a PNG.

    python -I src/tools/shot.py [out.png] [--sn 123456789] [--scale 2]
                                [--keep-halted] [--raw]

There is no framebuffer in RAM to copy -- the firmware draws straight into the
panel's own GRAM over the FSMC, so that is where the picture lives. The FSMC is
memory mapped, which is the whole trick here: the debug probe reads those
addresses itself and drives the same bus cycles the CPU would. Nothing is
uploaded to the device, no stub runs on it, and the firmware never knows.

How a read works on this SSD1289:

  - R44 holds both ends of the fast axis, R45/R46 the ends of the slow one,
    R4F/R4E the corner the counter starts from. The fast axis is MIRRORED
    against screen x (m = 239 - x); see the measurement note in
    src/board/lcd.c, which is where those numbers were established.
  - command 0x22 opens GRAM, and the FIRST read after it is a dummy.
  - every further read hands over one pixel, RGB565, and steps the counter.

The pixels come back fast axis first, so the stream is row by row from the top
and, inside a row, right to left. That is undone below.

The core is halted while the window registers are rewritten, or the firmware
would draw into the middle of the readout. It is resumed afterwards unless
--keep-halted. Taking a shot of a running game can leave the panel's write
window pointing at the wrong place for one more blit, after which the next
primitive sets its own window and it is over.

--scale blows the image up by a whole number for a README. --raw also writes
the untouched RGB565 stream next to the PNG.
"""
import os
import struct
import subprocess
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import flash  # jlink_exe(), serial(), failures(), DEV

PROJ = flash.PROJ
SCRIPT = os.path.join(PROJ, "build", "shot.jlink")
W, H = 240, 320
GRAM = 0x60020000  # FSMC data window (A16 high), one pixel per 16 bit read
CMD = 0x60000000   # FSMC command window (A16 low)
# A16 is the register select line, so every address in GRAM..GRAM+0x1FFFF is a
# data access. One savebin may therefore cover 0x20000 bytes, 65536 pixels,
# before the address has to come back to the start -- the GRAM counter inside
# the panel keeps going regardless.
CHUNK = 0x20000


def arg(name, default=None):
    for i, a in enumerate(sys.argv):
        if a == name and i + 1 < len(sys.argv):
            return sys.argv[i + 1]
        if a.startswith(name + "="):
            return a.split("=", 1)[1]
    return default


def out_name():
    for a in sys.argv[1:]:
        if not a.startswith("-") and a.lower().endswith(".png"):
            return a
    return os.path.join(PROJ, "build", "shot.png")


def jlink(lines):
    head = []
    sn = flash.serial()
    if sn:
        head.append("usb " + sn)
    head += ["si swd", "device " + flash.DEV, "speed 4000", "connect"]
    os.makedirs(os.path.dirname(SCRIPT), exist_ok=True)
    with open(SCRIPT, "w", newline="\n") as f:
        f.write("\n".join(head + lines + ["exit", ""]))
    return subprocess.run([flash.jlink_exe(), "-NoGui", "1", "-ExitOnError", "0",
                           "-CommandFile", SCRIPT],
                          capture_output=True, text=True).stdout


def reg(r, v):
    """One panel register: the value goes through the data window right after
    the register number went through the command window."""
    return ["w2 0x%08X 0x%04X" % (CMD, r), "w2 0x%08X 0x%04X" % (GRAM, v)]


def grab(parts):
    lines = ["halt", "w2 0x%08X 0x0000" % CMD, "mem16 0x%08X 2" % GRAM]
    lines += reg(0x44, (W - 1) << 8)      # fast axis: m 0..239, both ends
    lines += reg(0x45, 0)                 # slow axis: y 0..319
    lines += reg(0x46, H - 1)
    lines += reg(0x4E, 0)                 # and the corner the counter starts at
    lines += reg(0x4F, 0)
    lines += ["w2 0x%08X 0x0022" % CMD,   # open GRAM
              "mem16 0x%08X 1" % GRAM]    # the dummy read
    for path, n in parts:
        lines.append("savebin %s 0x%08X 0x%X" % (path, GRAM, n))
    if "--keep-halted" not in sys.argv:
        lines.append("go")
    return jlink(lines)


def panel_id(out):
    """R00 of the SSD1289, read back through the same path the pixels take.

    The very first attempt at this tool wrote a perfectly black PNG and said
    nothing: the probe had not reached the FSMC at all and every read came
    back 0. One register with an answer of its own turns that into a sentence
    instead of a picture of nothing.

    What the answer IS varies -- this device says 0x1313, docs/hardware.md has
    one that says 0x9919 -- so the test is only that the panel said something.
    A dead bus reads as all zeros or all ones, and neither is an ID."""
    for line in out.splitlines():
        if line.strip().upper().startswith("%08X = " % GRAM):
            words = line.split("=", 1)[1].split()
            if len(words) >= 2:
                return int(words[1], 16)   # the first read after 0x22 is a dummy
    return None


def to_rgb(raw):
    """The GRAM stream to 8-bit RGB rows.

    The fast axis is mirrored against screen x, so pixel k of the stream sits
    at x = 239 - k % 240, y = k // 240. Each channel is widened by repeating
    its own top bits, which is what keeps white at 255 instead of 248."""
    px = struct.unpack("<%dH" % (len(raw) // 2), raw)
    rgb = bytearray(len(px) * 3)
    for k, v in enumerate(px):
        r, g, b = (v >> 11) & 0x1F, (v >> 5) & 0x3F, v & 0x1F
        o = ((k // W) * W + (W - 1 - k % W)) * 3
        rgb[o] = (r << 3) | (r >> 2)
        rgb[o + 1] = (g << 2) | (g >> 4)
        rgb[o + 2] = (b << 3) | (b >> 2)
    return bytes(rgb)


def enlarge(rgb, w, h, n):
    """Whole-number nearest neighbour, so a 240 px panel is legible in a
    README without a resampler inventing pixels that were never on the glass."""
    big = bytearray(w * n * h * n * 3)
    for y in range(h):
        row = bytearray()
        for x in range(w):
            row += rgb[(y * w + x) * 3:(y * w + x) * 3 + 3] * n
        for yy in range(n):
            o = (y * n + yy) * w * n * 3
            big[o:o + len(row)] = row
    return bytes(big), w * n, h * n


def png(path, w, h, rgb):
    def chunk(tag, body):
        return (struct.pack(">I", len(body)) + tag + body
                + struct.pack(">I", zlib.crc32(tag + body) & 0xFFFFFFFF))
    raw = b"".join(b"\x00" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)))
        f.write(chunk(b"IDAT", zlib.compress(raw, 9)))
        f.write(chunk(b"IEND", b""))


def main():
    name = out_name()
    base = os.path.splitext(name)[0]
    need = W * H * 2
    parts, left, i = [], need, 0
    while left > 0:
        n = min(CHUNK, left)
        parts.append((os.path.join(PROJ, "build", "shot%d.bin" % i), n))
        left -= n
        i += 1
    for path, _ in parts:
        if os.path.exists(path):
            os.remove(path)

    # The first session after the probe has been idle for a while comes back
    # with every read a zero -- registers, SRAM, the lot -- and the one after
    # it is fine. Whatever J-Link is settling in that first connect, a second
    # session is the cure, so take one rather than hand over a black picture.
    for attempt in range(3):
        out = grab(parts)
        pid = panel_id(out)
        if pid not in (None, 0x0000, 0xFFFF):
            if attempt:
                print("the panel only answered on attempt %d" % (attempt + 1))
            break
        for path, _ in parts:
            if os.path.exists(path):
                os.remove(path)
    else:
        print(out)
        raise SystemExit("three times over, a read of the panel's R00 came back "
                         "as %s -- the probe is not reaching the FSMC, and every "
                         "pixel behind it would be a lie"
                         % ("0x%04X" % pid if pid is not None else "nothing at all"))
    bad = flash.failures(out)
    raw = b""
    for path, n in parts:
        if not os.path.isfile(path):
            print(out)
            raise SystemExit("J-Link wrote no %s -- is the probe wired and the "
                             "device powered?" % os.path.basename(path))
        with open(path, "rb") as f:
            raw += f.read()
        os.remove(path)
    if len(raw) != need:
        print(out)
        raise SystemExit("got %d bytes of pixels, wanted %d" % (len(raw), need))
    if bad:
        print("\n".join(bad))
        raise SystemExit("J-Link complained")

    if "--raw" in sys.argv:
        with open(base + ".565", "wb") as f:
            f.write(raw)

    rgb = to_rgb(raw)
    w, h = W, H
    n = int(arg("--scale", "1"))
    if n > 1:
        rgb, w, h = enlarge(rgb, w, h, n)
    png(name, w, h, rgb)
    print("%s  %dx%d" % (name, w, h))


if __name__ == "__main__":
    main()
