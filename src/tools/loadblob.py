"""Write doomblob.bin into the external flash over SWD.

    python -I src/tools/loadblob.py [--sn 123456789]

The firmware does the writing itself: it watches a mailbox in RAM at
0x2000B000 while it has no game data yet (and during the start screen), and
this tool pushes the blob through that mailbox a few kilobytes at a time.
So the firmware has to be flashed and running first.

Over UART the same job is done by `uartflash.py blob`, which goes through the
device's own bootloader instead and needs no probe.
"""
import ctypes
import os
import shutil
import sys
import time

PROJ = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
BLOB = os.path.join(PROJ, "build", "doomblob.bin")
# The J-Link DLL/shared object. Overridable with $JLINK_DLL.
DLL_CANDIDATES = (
    r"C:\Program Files\SEGGER\JLink\JLink_x64.dll",
    r"C:\Program Files (x86)\SEGGER\JLink\JLinkARM.dll",
    "/opt/SEGGER/JLink/libjlinkarm.so",
    "/usr/lib/libjlinkarm.so",
)
MBOX = 0x2000B000
CHUNK = 3840
MAGIC = 0xC0DE0001


def find_dll():
    env = os.environ.get("JLINK_DLL")
    if env:
        return env
    for cand in DLL_CANDIDATES:
        if os.path.isfile(cand):
            return cand
    raise SystemExit("J-Link library not found -- install the SEGGER J-Link "
                     "software or set JLINK_DLL")


def serial():
    for i, a in enumerate(sys.argv):
        if a == "--sn" and i + 1 < len(sys.argv):
            return int(sys.argv[i + 1])
        if a.startswith("--sn="):
            return int(a.split("=", 1)[1])
    return int(os.environ.get("JLINK_SN", "0") or 0)


def main():
    if not os.path.isfile(BLOB):
        raise SystemExit("no blob: " + BLOB + "  (run src/tools/mkblob.py)")
    data = open(BLOB, "rb").read()
    dll = ctypes.CDLL(find_dll())
    dll.JLINKARM_Open.restype = ctypes.c_int
    dll.JLINKARM_ExecCommand.argtypes = [ctypes.c_char_p, ctypes.c_char_p, ctypes.c_int]
    dll.JLINKARM_TIF_Select.argtypes = [ctypes.c_int]
    dll.JLINKARM_SetSpeed.argtypes = [ctypes.c_uint32]
    dll.JLINKARM_Connect.restype = ctypes.c_int
    dll.JLINKARM_WriteMem.argtypes = [ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p]
    dll.JLINKARM_ReadMem.argtypes = [ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p]
    dll.JLINKARM_Reset.restype = None
    dll.JLINKARM_Go.restype = None
    dll.JLINKARM_Halt.restype = ctypes.c_int
    dll.JLINKARM_Close.restype = None
    dll.JLINKARM_EMU_SelectByUSBSN.argtypes = [ctypes.c_uint32]
    dll.JLINKARM_EMU_SelectByUSBSN.restype = ctypes.c_int

    sn = serial()
    if sn:
        print("select", dll.JLINKARM_EMU_SelectByUSBSN(sn))
    if dll.JLINKARM_Open():
        raise SystemExit("J-Link open failed")
    out = ctypes.create_string_buffer(256)
    dll.JLINKARM_ExecCommand(b"device = STM32F103VE", out, 256)
    print(out.value.decode(errors="replace"))
    dll.JLINKARM_TIF_Select(1)
    dll.JLINKARM_SetSpeed(4000)
    rc = dll.JLINKARM_Connect()
    print("connect", rc)
    if rc:
        dll.JLINKARM_Close()
        raise SystemExit("connect failed")

    def read_u32(addr):
        buf = (ctypes.c_uint32 * 1)()
        dll.JLINKARM_ReadMem(addr, 4, ctypes.cast(buf, ctypes.c_void_p))
        return buf[0]

    def write(addr, raw):
        buf = (ctypes.c_uint8 * len(raw)).from_buffer_copy(raw)
        dll.JLINKARM_WriteMem(addr, len(raw), ctypes.cast(buf, ctypes.c_void_p))

    deadline = time.time() + 20
    while read_u32(MBOX) != MAGIC:
        if time.time() > deadline:
            dll.JLINKARM_Close()
            raise SystemExit("no mailbox: the firmware is not waiting for a blob.\n"
                             "It only listens while it has no game data, and\n"
                             "during the start screen. Power-cycle and retry.")
        time.sleep(0.1)
    print("mailbox up, %d bytes" % len(data))

    def command(cmd, addr, payload, timeout):
        if payload:
            write(MBOX + 20, payload)
        write(MBOX + 8, addr.to_bytes(4, "little"))
        write(MBOX + 12, len(payload).to_bytes(4, "little"))
        write(MBOX + 16, (0).to_bytes(4, "little"))
        write(MBOX + 4, cmd.to_bytes(4, "little"))
        t = time.time() + timeout
        while time.time() < t:
            st = read_u32(MBOX + 16)
            if st == 2:
                return
            if st == 3:
                raise SystemExit("device rejected command %d at %x" % (cmd, addr))
            time.sleep(0.01)
        raise SystemExit("timeout on command %d" % cmd)

    # No chip erase. at45_prog uses command 0x82, "page program through buffer
    # with built-in erase", so every page written is erased on the way in. The
    # chip erase was only ever redundant, and it was the least reliable step in
    # the whole tool: it timed out at 90 s and again at 240, and a timed-out
    # erase let the writes land on an unerased chip. The device then accepted
    # the header and could not find DOOM.DAT, which points at nothing useful.
    # Pages past the blob keep their old contents; the directory is part of the
    # blob and says they are unused, so nothing reads them.
    off = 0
    while off < len(data):
        part = data[off:off + CHUNK]
        command(1, off, part, 30)
        off += len(part)
        if off % (CHUNK * 8) == 0 or off == len(data):
            print("  %d / %d" % (off, len(data)))
    print("rescan")
    command(2, 0, b"", 10)
    dll.JLINKARM_Reset()
    dll.JLINKARM_Go()
    dll.JLINKARM_Close()
    print("reset, Doom should start")


if __name__ == "__main__":
    sys.exit(main() or 0)
