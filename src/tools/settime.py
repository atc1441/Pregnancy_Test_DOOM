"""Set the device's clock to this computer's time, over SWD.

    python -I src/tools/settime.py [--sn 123456789] [lead_seconds]

The firmware has already unlocked the backup domain at startup (PWR_CR DBP in
board_rtc_init), so the write sequence from the reference manual is enough:
set CNF, write the counter, clear CNF. The password in BKP_DR2 is what tells
the firmware that the counter holds its own timebase (seconds since
1 January 2000) and not some leftover value.

The clock can also be set on the device itself: hold MENU, then SET CLOCK.
"""
import datetime, os, re, shutil, subprocess, sys

PROJ = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
EPOCH = datetime.datetime(2000, 1, 1)
LEAD = 0          # measured: with no lead it lands on the second


def is_segger(path):
    """A JDK ships a tool called jlink too, and PATH hands it over happily.
    The real one prints a SEGGER banner even when the arguments mean nothing
    to it."""
    try:
        p = subprocess.run([path, "-NoGui", "1", "-CommandFile", os.devnull],
                           capture_output=True, text=True, timeout=30,
                           stdin=subprocess.DEVNULL)
    except (OSError, subprocess.SubprocessError):
        return False
    return "SEGGER" in (p.stdout or "") + (p.stderr or "")


def jlink_exe():
    seen = []
    for name in ("JLink.exe", "JLinkExe", "JLink"):
        found = shutil.which(name)
        if found and found not in seen:
            seen.append(found)
    for cand in (r"C:\Program Files\SEGGER\JLink\JLink.exe",
                 r"C:\Program Files (x86)\SEGGER\JLink\JLink.exe",
                 "/opt/SEGGER/JLink/JLinkExe"):
        if os.path.isfile(cand) and cand not in seen:
            seen.append(cand)
    for cand in seen:
        if is_segger(cand):
            return cand
    raise SystemExit("JLink not found -- install the SEGGER J-Link software")


def serial():
    for i, a in enumerate(sys.argv):
        if a == "--sn" and i + 1 < len(sys.argv):
            return sys.argv[i + 1]
        if a.startswith("--sn="):
            return a.split("=", 1)[1]
    return os.environ.get("JLINK_SN", "")


def jlink(cmds, tag):
    out_dir = os.path.join(PROJ, "build")
    os.makedirs(out_dir, exist_ok=True)
    path = os.path.join(out_dir, "settime_%s.jlink" % tag)
    with open(path, "w", newline="\n") as fh:
        fh.write("\n".join(cmds) + "\n")
    argv = [jlink_exe(), "-NoGui", "1", "-ExitOnError", "0"]
    sn = serial()
    if sn:
        argv += ["-SelectEmuBySN", sn]
    argv += ["-Device", "STM32F103VE", "-If", "SWD", "-Speed", "4000",
             "-CommandFile", path]
    p = subprocess.run(argv, capture_output=True, text=True, timeout=120)
    return p.stdout


def main():
    rest = [a for a in sys.argv[1:] if not a.startswith("--") and a.isdigit()]
    lead = int(rest[0]) if rest else LEAD
    now = datetime.datetime.now() + datetime.timedelta(seconds=lead)
    secs = int((now - EPOCH).total_seconds())
    print("setting %s (%d s since 2000-01-01)"
          % (now.strftime("%Y-%m-%d %H:%M:%S"), secs))
    jlink(["connect", "halt",
           "w4 0x40002804 0x0000001F",                 # CRL: set CNF, keep flags
           "w4 0x40002818 0x%08X" % (secs >> 16),      # CNTH
           "w4 0x4000281C 0x%08X" % (secs & 0xFFFF),   # CNTL
           "w4 0x40002804 0x0000000F",                 # clear CNF
           "w4 0x40006C08 0x00005A17",                 # the firmware's password
           "w4 0x40006C0C 0x00000001",
           "g", "qc"], "w")
    out = jlink(["connect", "halt", "mem32 0x40002818 0x1", "mem32 0x4000281C 0x1",
                 "mem32 0x40006C08 0x1", "g", "qc"], "r")
    v = [int(x, 16) for x in re.findall(r"^[0-9A-F]{8} = ([0-9A-F]{8})", out, re.M)]
    if len(v) < 3:
        print(out[-800:]); sys.exit("no answer from the device")
    got = ((v[0] & 0xFFFF) << 16) | (v[1] & 0xFFFF)
    print("device reads %s, password %04X"
          % ((EPOCH + datetime.timedelta(seconds=got)).strftime("%Y-%m-%d %H:%M:%S"), v[2]))
    print("off the computer clock by %+d s"
          % (got - int((datetime.datetime.now() - EPOCH).total_seconds())))


if __name__ == "__main__":
    main()
