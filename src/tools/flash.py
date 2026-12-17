"""Write the image to the device over SWD with a SEGGER J-Link.

    python -I src/tools/flash.py [--sn 123456789] [--no-run] [--no-magic]

Since the move the image sits at **0x08003000**. The device's own bootloader
lives below it at 0x08000000..0x08002FFF and must stay there -- it is what
makes UART flashing possible later, and without it a bare chip starts from
erased flash. This tool never writes that area, and it refuses to run if
nothing is there, so a half-flashed device is not the first surprise.

What it does write:

  - the image, from build/doom.hex (linked for 0x08003000)
  - the magic 0x87654321 at 0x0807FFF0, without which the bootloader will
    not jump into the application

The chip is addressed as **STM32F103VE**: the VCT6 on this board has a
measured 512 KiB of flash even though the size register at 0x1FFFF7E0 still
reports 256 KiB, and the settings pages live above what the VC entry knows.

--sn picks a probe by its USB serial (or set JLINK_SN); with one probe
attached it is not needed. --no-run leaves the core halted. --no-magic skips
the magic, which is only useful while debugging the bootloader handover.
"""
import os
import shutil
import subprocess
import sys

PROJ = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
HEX = os.path.join(PROJ, "build", "doom.hex")
SCRIPT = os.path.join(PROJ, "build", "flash.jlink")
DEV = "STM32F103VE"
MAGIC_ADDR = 0x0807FFF0
MAGIC = 0x87654321


def is_segger(path):
    """A JDK also ships a tool called jlink, and on a case-insensitive
    filesystem PATH hands it over happily. Ask the binary who it is: the real
    one prints a SEGGER banner even when the arguments make no sense to it."""
    try:
        p = subprocess.run([path, "-NoGui", "1", "-CommandFile", os.devnull],
                           capture_output=True, text=True, timeout=30,
                           stdin=subprocess.DEVNULL)
    except (OSError, subprocess.SubprocessError):
        return False
    return "SEGGER" in (p.stdout or "") + (p.stderr or "")


def jlink_exe():
    """JLink.exe on Windows, JLinkExe elsewhere. PATH first, then the usual
    install folders."""
    seen = []
    for name in ("JLink.exe", "JLinkExe", "JLink"):
        found = shutil.which(name)
        if found and found not in seen:
            seen.append(found)
    for cand in (r"C:\Program Files\SEGGER\JLink\JLink.exe",
                 r"C:\Program Files (x86)\SEGGER\JLink\JLink.exe",
                 "/opt/SEGGER/JLink/JLinkExe",
                 "/usr/bin/JLinkExe"):
        if os.path.isfile(cand) and cand not in seen:
            seen.append(cand)
    for cand in seen:
        if is_segger(cand):
            return cand
    if seen:
        raise SystemExit("found %s, but that is not SEGGER's JLink -- a JDK "
                         "ships a jlink too. Give the real one on PATH or "
                         "install the J-Link software." % seen[0])
    raise SystemExit("JLink not found -- install the SEGGER J-Link software "
                     "or put JLink.exe on PATH")


def serial():
    for i, a in enumerate(sys.argv):
        if a == "--sn" and i + 1 < len(sys.argv):
            return sys.argv[i + 1]
        if a.startswith("--sn="):
            return a.split("=", 1)[1]
    return os.environ.get("JLINK_SN", "")


def jlink(lines):
    head = []
    sn = serial()
    if sn:
        head.append("usb " + sn)
    head += ["si swd", "device " + DEV, "speed 4000", "connect"]
    os.makedirs(os.path.dirname(SCRIPT), exist_ok=True)
    with open(SCRIPT, "w", newline="\n") as f:
        f.write("\n".join(head + lines + ["exit", ""]))
    return subprocess.run([jlink_exe(), "-NoGui", "1", "-ExitOnError", "0",
                           "-CommandFile", SCRIPT],
                          capture_output=True, text=True).stdout


def failures(out):
    """Real problem reports out of J-Link's chatter. It announces itself with
    "J-Link Commander will now exit on Error", which is a setting and not a
    complaint -- matching that line called every good flash a failure."""
    bad = []
    for line in out.splitlines():
        line = line.strip()
        if line.startswith("J-Link Commander will now exit"):
            continue
        if "rror" in line or "Failed" in line or "Timeout" in line:
            bad.append(line)
    return bad


def have_boot():
    """Is there a bootloader at 0x08000000?

    The first word is its stack pointer, the second its reset vector. Both
    0xFFFFFFFF means erased flash."""
    out = jlink(["mem32 0x08000000 0x2"])
    for line in out.splitlines():
        if line.startswith("08000000 = "):
            words = line.split("=")[1].split()
            return words[0].upper() != "FFFFFFFF"
    print(out)
    raise SystemExit("could not read the chip -- is the probe wired and the "
                     "device powered?")


def main():
    if not os.path.isfile(HEX):
        raise SystemExit("no image: " + HEX + "  (run src/tools/build.py)")
    if not have_boot():
        raise SystemExit(
            "nothing at 0x08000000: this device has no bootloader.\n"
            "A stock device always has one, so either the probe is reading a\n"
            "different chip or the bootloader was erased earlier. It is not in\n"
            "this repository -- it is the manufacturer's code. Restore it from\n"
            "your own backup (src/tools/uartdump.py makes one) before flashing.")
    cmds = ["loadfile " + HEX.replace("\\", "/")]
    if "--no-magic" not in sys.argv:
        magic = os.path.join(PROJ, "build", "magic.bin")
        open(magic, "wb").write(MAGIC.to_bytes(4, "little"))
        cmds.append("loadbin %s, 0x%08X" % (magic.replace("\\", "/"), MAGIC_ADDR))
    if "--no-run" not in sys.argv:
        cmds += ["r", "g"]
    out = jlink(cmds)
    bad = failures(out)
    for l in bad:
        print(l)
    if not bad and "O.K." not in out:
        bad = ["J-Link never reported a finished download"]
        print(bad[0])
    print("written" if not bad else "FAILED")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
