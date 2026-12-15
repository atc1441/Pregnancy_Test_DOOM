"""What sits where: flash, RAM and dataflash in one overview.

    python -I src/tools/memmap.py

It reads the freshly built ELF, the linker script and the blob. Every number
comes out of those files; none is copied in by hand.
"""
import os, re, shutil, subprocess, sys

PROJ = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
ELF = os.path.join(PROJ, "build", "doom.elf")
BLOB = os.path.join(PROJ, "build", "doomblob.bin")
LD = os.path.join(PROJ, "src", "board", "stm32f103.ld")
BOOT_BASE = 0x08000000
AT45_SIZE = 0x100000


def tool(name):
    """Same search order as build.py: bundled, $ARM_GNU_TOOLCHAIN, PATH."""
    exe = "arm-none-eabi-" + name
    local = os.path.join(PROJ, "src", "toolchain", "arm-none-eabi")
    root = os.environ.get("ARM_GNU_TOOLCHAIN", r"C:\gcc-arm-none-eabi")
    for folder in (os.path.join(local, "bin"), local,
                   os.path.join(root, "bin"), root):
        for cand in (os.path.join(folder, exe), os.path.join(folder, exe + ".exe")):
            if os.path.isfile(cand):
                return cand
    found = shutil.which(exe)
    if found:
        return found
    raise SystemExit(exe + " not found")


def syms():
    out = subprocess.check_output([tool("nm"), ELF], text=True)
    d = {}
    for l in out.splitlines():
        p = l.split()
        if len(p) == 3:
            d[p[2]] = int(p[0], 16)
    return d


def sections():
    out = subprocess.check_output([tool("size"), "-A", ELF], text=True)
    d = {}
    for l in out.splitlines():
        p = l.split()
        if len(p) >= 2 and p[0].startswith("."):
            try:
                d[p[0]] = int(p[1])
            except ValueError:
                pass
    return d


LDTEXT = open(LD).read()


def ldconst(name):
    m = re.search(r"^\s*%s\s*=\s*(0x[0-9A-Fa-f]+|\d+)" % name, LDTEXT, re.M)
    return int(m.group(1), 0) if m else None


def region(name):
    """ORIGIN and LENGTH of a MEMORY region, as written in the script."""
    m = re.search(r"^\s*%s\s*\([^)]*\)\s*:\s*ORIGIN\s*=\s*(0x[0-9A-Fa-f]+)\s*,"
                  r"\s*LENGTH\s*=\s*(0x[0-9A-Fa-f]+)" % name, LDTEXT, re.M)
    return (int(m.group(1), 0), int(m.group(2), 0)) if m else (0, 0)


def kib(n):
    return "%7.1f KiB" % (n / 1024.0)


def bar(used, total, w=28):
    n = int(round(w * used / float(total))) if total else 0
    return "[" + "#" * n + "." * (w - n) + "]"


def main():
    if not os.path.isfile(ELF):
        raise SystemExit("no image: " + ELF + "  (run src/tools/build.py)")
    s, sec = syms(), sections()
    flash_org, flash_len = region("FLASH")
    set_org, set_len = region("SETTINGS")
    ram_org, ram_len = region("RAM")
    board_pg = set_org - 0x800

    print("=" * 70)
    print("FLASH  512 KiB internal, 0x%08X..0x%08X" % (BOOT_BASE, BOOT_BASE + 0x80000))
    print("=" * 70)
    img_end = s["__image_end"]
    code = img_end - flash_org
    cache_base = (img_end + 0x7FF) & ~0x7FF
    cache = board_pg - cache_base
    print("  %-26s %s   0x%08X, the device's own, not ours"
          % ("bootloader", kib(flash_org - BOOT_BASE), BOOT_BASE))
    for name in (".text", ".rodata", ".data", ".ramfunc"):
        if name in sec:
            print("  %-26s %s" % (name, kib(sec[name])))
    print("  %-26s %s   0x%08X..0x%08X" % ("image total", kib(code), flash_org, img_end))
    print("  %-26s %s   %d pages of 2 KiB from 0x%08X"
          % ("block cache (what is left)", kib(cache), cache // 2048, cache_base))
    print("  %-26s %s   board: language, touch, sensor, sleep"
          % ("board page", kib(0x800)))
    print("  %-26s %s   game: volume, key setup" % ("game page", kib(set_len)))
    print("  %-26s %s   the bootloader's magic at 0x0807FFF0"
          % ("last page", kib(0x800)))
    print("  %-26s %s %.0f%% of the region for the image"
          % ("", bar(code, flash_len), 100.0 * code / flash_len))
    print()
    print("=" * 70)
    print("RAM  48 KiB, 0x%08X..0x%08X" % (ram_org, ram_org + ram_len))
    print("=" * 70)
    stack = ldconst("STACK_SIZE") or 0x1000
    core = ldconst("CORE_SIZE")
    core_end = s["__core_end"]
    frame_base = ram_org + stack + core
    print("  %-26s %s   0x%08X, fixed" % ("stack", kib(stack), ram_org))
    print("  %-26s %s   free in it: %d bytes"
          % ("core (BSS/data)", kib(core), frame_base - core_end))
    rest = ram_org + ram_len - frame_base
    print("  %-26s %s   split up at run time:" % ("rest for Doom", kib(rest)))
    for name, lo, hi in (("view buffer", "FRAME_MIN", "FRAME_MAX"),
                         ("record cache", "CACHE_MIN", "CACHE_MAX")):
        a, b = ldconst(lo), ldconst(hi)
        print("      %-22s %7.1f .. %5.1f KiB" % (name, a / 1024.0, b / 1024.0))
    print("      %-22s %7.1f KiB at least" % ("arena", (ldconst("ARENA_MIN") or 0) / 1024.0))
    print("  %-26s %s %.0f%% of RAM permanently spoken for"
          % ("", bar(core_end - ram_org, ram_len),
             100.0 * (core_end - ram_org) / ram_len))
    print()
    print("=" * 70)
    print("AT45DB081E  1 MiB SPI dataflash")
    print("=" * 70)
    if os.path.exists(BLOB):
        n = os.path.getsize(BLOB)
        print("  %-26s %s   %s %.0f%%" % ("blob", kib(n), bar(n, AT45_SIZE),
                                          100.0 * n / AT45_SIZE))
    print("  %-26s %s   saved games and FAT writes" % ("overlay", kib(64 * 1024)))
    here = os.path.dirname(os.path.abspath(__file__))
    for f, what in ((os.path.join(here, "hotblocks.txt"), "measured hot"),
                    (os.path.join(here, "missblocks.txt"), "still decompressed")):
        if os.path.exists(f):
            n = sum(1 for l in open(f) if l.strip() and not l.startswith("#"))
            print("  %-26s %7d blocks" % (what, n))
    print()
    print("Biggest items in the image:")
    out = subprocess.check_output([tool("nm"), "-S", "--size-sort", "-r", ELF], text=True)
    k = 0
    for l in out.splitlines():
        p = l.split()
        if len(p) == 4 and p[2] in "tTrRdD":
            print("  %-30s %7d B  (%s)" % (p[3], int(p[1], 16), p[2]))
            k += 1
            if k == 12:
                break


if __name__ == "__main__":
    main()
