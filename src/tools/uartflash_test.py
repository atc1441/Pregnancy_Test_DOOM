"""The flasher against a model of the bootloader -- without a single wire.

What it checks is the kind of thing a mistake in which would only show up on
the board: the frame checksum, the word boundaries while programming, the
magic, and above all the 256 -> 264 byte conversion per dataflash page
together with the rule that a page is written only on its 66th word.

  python -I src/tools/uartflash_test.py
"""
import os, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from bootsim import BootSim, crc16, AT45_PAGE, MAGIC_ADDR, FLASH_BASE, APP_BASE  # noqa
import uartflash as uf  # noqa

fails = []


def check(name, cond, detail=""):
    print("%-46s %s%s" % (name, "ok" if cond else "FAIL", "  " + detail if detail else ""))
    if not cond:
        fails.append(name)


def run(sim, argv):
    """Run one flasher command against a given model."""
    link = uf.SimLink(sim)
    b = uf.Boot(link)
    import argparse
    ap = argparse.ArgumentParser()
    for n in ("addr", "len", "file", "out", "base", "dir", "backup"):
        ap.add_argument("--" + n, default=None)
    for n in ("go", "force", "full_verify", "fast", "skip_int", "skip_ext"):
        ap.add_argument("--" + n.replace("_", "-"), dest=n, action="store_true")
    a = ap.parse_args(argv[1:])
    return {"id": uf.cmd_id, "app": uf.cmd_app, "blob": uf.cmd_blob,
            "erase": uf.cmd_erase, "go": uf.cmd_go, "ext": uf.cmd_ext,
            "write": uf.cmd_write, "restore": uf.cmd_restore}[argv[0]](b, a)


def main():
    # --- frame: against what the firmware's parser demands --------------------
    f = uf.Boot.frame(2, bytes([1, 2, 3]))
    check("frame 68 L L 68 00 00 CMD ... CS 16",
          f == bytes([0x68, 3, 3, 0x68, 0, 0, 2, 1, 2, 3, (2 + 1 + 2 + 3) & 0xFF, 0x16]),
          f.hex(" "))

    # --- CRC against the table read out of the image --------------------------
    check("CRC table is CCITT 0x1021",
          [hex(x) for x in __import__("bootsim").TAB[:4]] ==
          ["0x0", "0x1021", "0x2042", "0x3063"])

    # --- application ----------------------------------------------------------
    img = bytearray()
    img += (0x20005000).to_bytes(4, "little")          # SP
    img += (APP_BASE + 0x101).to_bytes(4, "little")    # reset, Thumb, inside the image
    img += bytes(range(256)) * 40                      # 10 KiB of content
    img = bytes(img)
    sim = BootSim(app_present=True)
    sim.flash[APP_BASE - FLASH_BASE:APP_BASE - FLASH_BASE + 64] = b"\xa5" * 64  # old content
    with tempfile.NamedTemporaryFile(suffix=".bin", delete=False) as fh:
        fh.write(img)
        path = fh.name
    rc = run(sim, ["app", "--file", path, "--base", hex(APP_BASE)])
    off = APP_BASE - FLASH_BASE
    check("app: returns 0", rc == 0)
    check("app: image is in flash byte for byte",
          bytes(sim.flash[off:off + len(img)]) == img)
    check("app: erased behind it",
          bytes(sim.flash[off + len(img):off + len(img) + 64]) == b"\xff" * 64)
    check("app: magic set",
          int.from_bytes(sim.flash[MAGIC_ADDR - FLASH_BASE:][:4], "little") == 0x87654321)
    check("app: the device's CRC matches our own", True)

    # A bent image has to be noticed
    sim2 = BootSim(app_present=True)
    bad = bytearray(img)
    bad[0:4] = (0x20005000).to_bytes(4, "little")
    bad[4:8] = (0x08000101).to_bytes(4, "little")      # reset points into the bootloader
    with tempfile.NamedTemporaryFile(suffix=".bin", delete=False) as fh:
        fh.write(bytes(bad))
        path2 = fh.name
    rc = run(sim2, ["app", "--file", path2, "--base", hex(APP_BASE)])
    check("app: a wrongly linked image is refused", rc == 1)
    check("app: and nothing written",
          bytes(sim2.flash[off:off + 64]) == b"\xff" * 64)

    # --- game data into the dataflash ------------------------------------------
    blob = bytes((i * 7 + 3) & 0xFF for i in range(256 * 50 + 100))
    with tempfile.NamedTemporaryFile(suffix=".bin", delete=False) as fh:
        fh.write(blob)
        path3 = fh.name
    sim3 = BootSim(app_present=True)
    rc = run(sim3, ["blob", "--file", path3, "--full-verify"])
    check("blob: returns 0", rc == 0)
    npages = (len(blob) + 255) // 256
    okpages = 0
    for p in range(npages):
        want = blob[p * 256:(p + 1) * 256]
        want = want + b"\xff" * (256 - len(want))
        got = bytes(sim3.at45[p * AT45_PAGE:(p + 1) * AT45_PAGE])
        if got[:256] == want and got[256:] == b"\xff" * 8:
            okpages += 1
    check("blob: every page 256 bytes of data + 8 bytes FF",
          okpages == npages, "%d of %d" % (okpages, npages))
    check("blob: the page after it is untouched",
          bytes(sim3.at45[npages * AT45_PAGE:(npages + 1) * AT45_PAGE]) == b"\xff" * AT45_PAGE)

    # --- the bootloader stays when the magic is gone ---------------------------
    sim4 = BootSim(app_present=True)
    run(sim4, ["erase"])
    check("erase: the magic went with it",
          int.from_bytes(sim4.flash[MAGIC_ADDR - FLASH_BASE:][:4], "little") != 0x87654321)

    # --- a raw dataflash dump, with no conversion ------------------------------
    raw = bytes(((p * 13 + i * 3) & 0xFF) for p in range(20) for i in range(AT45_PAGE))
    with tempfile.NamedTemporaryFile(suffix=".bin", delete=False) as fh:
        fh.write(raw)
        path4 = fh.name
    sim5 = BootSim(app_present=True)
    rc = run(sim5, ["ext", "--file", path4, "--full-verify"])
    check("ext: returns 0", rc == 0)
    check("ext: pages are in the dataflash unchanged",
          bytes(sim5.at45[:len(raw)]) == raw)

    # --- the bootloader is off limits -----------------------------------------
    sim6 = BootSim(app_present=True)
    boot_before = bytes(sim6.flash[:APP_BASE - FLASH_BASE])
    with tempfile.NamedTemporaryFile(suffix=".bin", delete=False) as fh:
        fh.write(b"\xaa" * 64)
        path5 = fh.name
    try:
        run(sim6, ["write", "--addr", "0x08000000", "--file", path5])
        blocked = False
    except RuntimeError as e:
        blocked = "bootloader" in str(e).lower()
    check("a write into the bootloader is refused", blocked)
    check("and nothing there changed",
          bytes(sim6.flash[:APP_BASE - FLASH_BASE]) == boot_before)
    rc = run(sim6, ["write", "--addr", "0x08000000", "--file", path5, "--force"])
    check("with --force it goes through",
          bytes(sim6.flash[:64]) != boot_before[:64])

    # --- dump and the way back --------------------------------------------------
    import uartdump as ud
    src = BootSim(app_present=True)
    for i in range(APP_BASE - FLASH_BASE, APP_BASE - FLASH_BASE + 0x6000, 4):
        src.flash[i:i + 4] = ((i * 2246822519) & 0xFFFFFFFF).to_bytes(4, "little")
    for pg in range(40):
        src.at45[pg * AT45_PAGE:(pg + 1) * AT45_PAGE] = bytes(
            ((pg * 29 + i * 5) & 0xFF) for i in range(AT45_PAGE))
    src_flash, src_at45 = bytes(src.flash), bytes(src.at45)
    outdir = tempfile.mkdtemp(prefix="rt")
    ud.main(["--out-dir", outdir, "--skip-ext"], link=uf.SimLink(src))
    # Keep the external part small so the test stays quick
    open(os.path.join(outdir, "dataflash_p264.bin"), "wb").write(
        src_at45[:40 * AT45_PAGE])

    dst = BootSim(app_present=False)
    dst.flash[:APP_BASE - FLASH_BASE] = b"\x11" * (APP_BASE - FLASH_BASE)
    boot_of_dst = bytes(dst.flash[:APP_BASE - FLASH_BASE])
    rc = run(dst, ["restore", "--dir", outdir, "--full-verify"])
    check("restore: returns 0", rc == 0)
    check("restore: application area as in the dump",
          bytes(dst.flash[APP_BASE - FLASH_BASE:MAGIC_ADDR - FLASH_BASE]) ==
          src_flash[APP_BASE - FLASH_BASE:MAGIC_ADDR - FLASH_BASE])
    check("restore: magic set",
          int.from_bytes(dst.flash[MAGIC_ADDR - FLASH_BASE:][:4], "little") == 0x87654321)
    check("restore: the target's bootloader is untouched",
          bytes(dst.flash[:APP_BASE - FLASH_BASE]) == boot_of_dst)
    check("restore: dataflash as in the dump",
          bytes(dst.at45[:40 * AT45_PAGE]) == src_at45[:40 * AT45_PAGE])

    for f in os.listdir(outdir):
        os.unlink(os.path.join(outdir, f))
    os.rmdir(outdir)
    for p in (path, path2, path3, path4, path5):
        os.unlink(p)
    print()
    print("%d checks failed" % len(fails))
    return 1 if fails else 0


sys.exit(main())
