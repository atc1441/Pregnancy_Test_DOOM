"""uartdump against the model: is the dump really the memory, and is the bolt
against writing really a bolt?

  python -I src/tools/uartdump_test.py
"""
import os, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from bootsim import BootSim, AT45_PAGE, AT45_LIMIT, MAGIC_ADDR, FLASH_BASE  # noqa
import uartflash as uf     # noqa
import uartdump as ud      # noqa

fails = []


def check(name, cond, detail=""):
    print("%-50s %s%s" % (name, "ok" if cond else "FAIL", "  " + detail if detail else ""))
    if not cond:
        fails.append(name)


def main():
    sim = BootSim(app_present=True)
    # A recognisable pattern in both memories
    for i in range(0, ud.FLASH_SIZE, 4):
        sim.flash[i:i + 4] = ((i * 2654435761) & 0xFFFFFFFF).to_bytes(4, "little")
    sim.flash[MAGIC_ADDR - FLASH_BASE:MAGIC_ADDR - FLASH_BASE + 4] = \
        (0x87654321).to_bytes(4, "little")
    for p in range(4096):
        sim.at45[p * AT45_PAGE:(p + 1) * AT45_PAGE] = bytes(
            ((p * 31 + i * 7) & 0xFF) for i in range(AT45_PAGE))
    flash_before = bytes(sim.flash)
    at45_before = bytes(sim.at45)

    out = tempfile.mkdtemp(prefix="dump")
    rc = ud.main(["--out-dir", out], link=uf.SimLink(sim))
    check("the dump runs through", rc == 0)

    got_int = open(os.path.join(out, "flash_512k.bin"), "rb").read()
    got_ext = open(os.path.join(out, "dataflash_p264.bin"), "rb").read()
    check("internal: 512 KiB", len(got_int) == ud.FLASH_SIZE, "%d" % len(got_int))
    # The top eight bytes cannot be read over this protocol (see uartdump.py),
    # so the dump fills them. Everything below them must still match exactly.
    tail = ud.UNREADABLE_TAIL
    check("internal: byte for byte as in the device, as far as it can be read",
          got_int[:-tail] == flash_before[:-tail])
    check("internal: the unreadable tail is filled with 0xFF",
          got_int[-tail:] == b"\xff" * tail)
    check("internal: the magic is in the dump",
          int.from_bytes(got_int[MAGIC_ADDR - FLASH_BASE:][:4], "little") == 0x87654321)
    check("external: 4096 times 264", len(got_ext) == AT45_LIMIT, "%d" % len(got_ext))
    check("external: byte for byte as in the device", got_ext == at45_before)
    check("external: the eight extra bytes are there",
          got_ext[256:264] == at45_before[256:264])

    check("nothing in the device changed",
          bytes(sim.flash) == flash_before and bytes(sim.at45) == at45_before)

    # The bolt
    b = ud.ReadOnlyBoot(uf.SimLink(sim))
    blocked = 0
    for name, fn in (("erase", lambda: b.erase()),
                     ("program", lambda: b.program(0x08003000, b"\x00\x00\x00\x00")),
                     ("magic", lambda: b.magic()),
                     ("go", lambda: b.go()),
                     ("crc", lambda: b.crc(0x08000000, 4)),
                     ("command 1 directly", lambda: b.talk(1)),
                     ("command 2 directly", lambda: b.talk(2, b"\x00" * 8)),
                     ("command 3 directly", lambda: b.talk(3)),
                     ("command 7 directly", lambda: b.talk(7))):
        try:
            fn()
        except PermissionError:
            blocked += 1
        except Exception:                               # noqa: BLE001
            pass
    check("every writing path is barred", blocked == 9, "%d of 9" % blocked)
    check("and the device is still untouched",
          bytes(sim.flash) == flash_before and bytes(sim.at45) == at45_before)

    for f in os.listdir(out):
        os.unlink(os.path.join(out, f))
    os.rmdir(out)
    print()
    print("%d checks failed" % len(fails))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
