"""Build the Doom image for the pregnancy test.

    python -I src/tools/build.py

Output goes to build/: doom.elf, doom.bin, doom.hex and doom.map. The image
is linked for 0x08003000, which is where the device's own bootloader expects
an application -- see docs/flashing.md.

Everything it compiles lives under src/: the board layer in src/board and the
Doom engine in src/doom. The compiler is arm-none-eabi-gcc. It is taken from
src/toolchain/arm-none-eabi if that folder exists, else from
$ARM_GNU_TOOLCHAIN, else from PATH.
"""
import os
import shutil
import subprocess
import sys

HERE = os.path.abspath(os.path.dirname(__file__))
PROJ = os.path.abspath(os.path.join(HERE, "..", ".."))
SRC = os.path.join(PROJ, "src", "doom")
GEN = os.path.join(SRC, "gen")
BOARD = os.path.join(PROJ, "src", "board")
OUT = os.path.join(PROJ, "build")


def tool(name):
    """Find one of the arm-none-eabi tools.

    A toolchain dropped into src/toolchain/arm-none-eabi comes first, so a
    build can be made to need nothing installed. $ARM_GNU_TOOLCHAIN is next,
    and PATH last."""
    exe = "arm-none-eabi-" + name
    local = os.path.join(PROJ, "src", "toolchain", "arm-none-eabi")
    for folder in (os.path.join(local, "bin"), local):
        for candidate in (os.path.join(folder, exe), os.path.join(folder, exe + ".exe")):
            if os.path.isfile(candidate):
                return candidate
    root = os.environ.get("ARM_GNU_TOOLCHAIN", r"C:\gcc-arm-none-eabi")
    for folder in (os.path.join(root, "bin"), root):
        for candidate in (os.path.join(folder, exe), os.path.join(folder, exe + ".exe")):
            if os.path.isfile(candidate):
                return candidate
    found = shutil.which(exe)
    if found:
        return found
    raise SystemExit(exe + " not found")


CC = tool("gcc")
OBJCOPY = tool("objcopy")
SIZE = tool("size")
NM = tool("nm")

ARCH = [
    "-mcpu=cortex-m3", "-mthumb", "-mfloat-abi=soft",
    "-ffreestanding", "-fno-builtin", "-fno-common", "-fwrapv", "-fsigned-char",
    "-ffunction-sections", "-fdata-sections", "-std=gnu11",
]
# GCC 14 turned these four from warnings into errors, and -w does not silence
# an error -- that is how a build that is green on GCC 10 dies on GCC 14. They
# are checked in a pass of their own below, because -w (which the engine files
# need) suppresses them here whatever the order of the options.
STRICT = [
    "-Werror=implicit-function-declaration", "-Werror=implicit-int",
    "-Werror=int-conversion", "-Werror=incompatible-pointer-types",
]
DEFS = [
    "-DDMC_FW", "-DDMC_HASHORDER", "-DDMC_SINE_L1", "-DOVL_RESIDENT", "-DRC_SETS=32",
]
INC = [
    "-I" + BOARD,
    "-I" + os.path.join(SRC, "input"),
    "-I" + os.path.join(SRC, "board"),
    "-I" + os.path.join(SRC, "platform"),
    "-I" + os.path.join(SRC, "platform", "apps"),
    "-I" + os.path.join(SRC, "port", "game"),
    "-I" + os.path.join(SRC, "port", "data"),
    "-I" + os.path.join(SRC, "port", "render"),
    "-I" + os.path.join(SRC, "port", "obj"),
    "-I" + os.path.join(SRC, "port", "math"),
    "-I" + os.path.join(SRC, "port", "ovl"),
    "-I" + os.path.join(SRC, "port", "usb"),
    "-I" + os.path.join(SRC, "engine"),
    "-I" + os.path.join(SRC, "engine", "stub", "include"),
    "-I" + os.path.join(SRC, "tests", "lockstep"),
    "-I" + os.path.join(SRC, "controller", "rc-n1"),
    "-I" + GEN,
]


def sources():
    eng_skip = {"am_map.c", "z_zone.c", "m_argv.c", "w_wad.c", "w_file.c"}
    game_skip = {"dmc_hash.c", "dmc_usb.c", "dmc_report.c"}
    out = []
    for name in sorted(os.listdir(os.path.join(SRC, "engine"))):
        if name.endswith(".c") and name not in eng_skip:
            out.append(os.path.join(SRC, "engine", name))
    for folder in ("port/data", "port/render", "port/obj", "port/game"):
        for name in sorted(os.listdir(os.path.join(SRC, folder))):
            if not name.endswith(".c"):
                continue
            if folder == "port/game" and name in game_skip:
                continue
            out.append(os.path.join(SRC, folder, name))
    out.append(os.path.join(SRC, "port", "math", "trig.c"))
    for name in ("info.c", "colormap.c", "trig_tables.c", "view.c"):
        out.append(os.path.join(GEN, name))
    for name in ("text.c", "font8x8.c", "rt.c", "usbd.c", "ovl_resident.c"):
        out.append(os.path.join(SRC, "platform", "mcu", name))
    out.append(os.path.join(SRC, "input", "gestures.c"))
    for name in (
        "startup.c", "rtt.c", "uartctl.c", "lcd.c", "font_ui.c", "nor.c",
        "inflate.c", "plat.c", "ui.c", "settings.c", "rtc.c", "shell.c",
        "fault.c",
    ):
        out.append(os.path.join(BOARD, name))
    return out


def check(srcs):
    """Parse every file with the four diagnostics that are fatal from GCC 14 on.

    This runs without -w, so the promotion to an error actually takes effect;
    every other warning the old engine code produces is thrown away. It is
    -fsyntax-only, so it costs a parse and no code generation."""
    bad = 0
    for src in srcs:
        cmd = [CC] + ARCH + DEFS + INC + STRICT + ["-fsyntax-only", src]
        p = subprocess.run(cmd, capture_output=True, text=True)
        if p.returncode:
            bad += 1
            for line in (p.stderr or "").splitlines():
                if "error:" in line:
                    print(line)
    if bad:
        print("%d file(s) a newer compiler would refuse" % bad)
    return bad


def main():
    obj = os.path.join(OUT, "obj")
    os.makedirs(obj, exist_ok=True)
    objs = []
    if check(sources()):
        return 1
    for src in sources():
        base = os.path.relpath(src, PROJ).replace(":", "").replace("\\", "_").replace("/", "_")
        dest = os.path.join(obj, base + ".o")
        slashed = src.replace("\\", "/")
        warn = ["-w"] if ("/engine/" in slashed or src.endswith("info.c") 
                          or src.endswith("trig_tables.c") or src.endswith("colormap.c")) else ["-Wall", "-Wextra", "-Wno-unused-parameter"]
        extra = []
        # Calls out of R_ReplayWall have to reach flash. Only that file
        # pays for the long branches; the linker veneers the calls in.
        if src.endswith("r_segs.c"):
            extra = extra + ["-mlong-calls"]
        opt = ["-O3"] if src.endswith((
            "r_inner.c", "r_plane.c", "r_things.c", "r_bsp.c", "r_segs.c", "r_draw.c",
            "inflate.c",
            # The column and texture path: r_data.c picks the mip level and
            # calls the column fetchers, fetch.c works out the offsets, nor.c
            # gets the bytes. Together that is most of the time in a view.
            "r_data.c", "fetch.c", "nor.c",
        )) else ["-O2"]
        # STRICT after warn on purpose: the engine files are compiled with -w,
        # and -w would suppress the warnings again if it came last.
        cmd = [CC] + ARCH + opt + DEFS + INC + warn + STRICT + extra + ["-c", src, "-o", dest]
        print(os.path.basename(src))
        subprocess.check_call(cmd)
        if src.endswith("r_segs.c"):
            subprocess.check_call([
                OBJCOPY, "--rename-section", ".text.R_ReplayWall=.ramfunc", dest
            ])
        objs.append(dest)
    elf = os.path.join(OUT, "doom.elf")
    ld = [
        CC, "-mcpu=cortex-m3", "-mthumb", "-mfloat-abi=soft", "-nostdlib",
        "-Wl,--gc-sections", "-Wl,--defsym,__dmc_variant=3", "-Wl,--wrap=D_PostEvent",
        "-Wl,-T," + os.path.join(BOARD, "stm32f103.ld"),
        "-Wl,-Map," + os.path.join(OUT, "doom.map"),
    ] + objs + ["-lgcc", "-o", elf]
    print("link")
    subprocess.check_call(ld)
    subprocess.check_call([OBJCOPY, "-O", "binary", elf, os.path.join(OUT, "doom.bin")])
    subprocess.check_call([OBJCOPY, "-O", "ihex", elf, os.path.join(OUT, "doom.hex")])
    subprocess.check_call([SIZE, elf])
    undef = subprocess.check_output([NM, "-u", elf], text=True)
    bad = [ln for ln in undef.splitlines() if " U " in ln or ln.startswith("U ")]
    if bad:
        print("undefined:")
        print("\n".join(bad))
        return 1
    print("image", elf)
    return 0


if __name__ == "__main__":
    sys.exit(main())
