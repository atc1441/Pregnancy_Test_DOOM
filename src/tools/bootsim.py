"""A model of the device's bootloader, line by line out of the disassembled
stock firmware (see docs/uart-bootloader.md).

It lets the flasher be tested before a single wire is soldered. What is
modelled: the frame parser's state machine, all eight commands, the internal
flash with its 2 KiB pages and the dataflash with its 264-byte pages --
including the quirk that a page is written only once its 66th word arrives.
"""

APP_BASE = 0x08003000
MAGIC_ADDR = 0x0807FFF0
MAGIC = 0x87654321
FLASH_BASE = 0x08000000
FLASH_SIZE = 0x80000          # 512 KiB, measured
AT45_PAGES = 4096
AT45_PAGE = 264
AT45_LIMIT = AT45_PAGES * AT45_PAGE   # 0x108000


def _tab():
    t = []
    for i in range(256):
        c = i << 8
        for _ in range(8):
            c = ((c << 1) ^ 0x1021) & 0xFFFF if c & 0x8000 else (c << 1) & 0xFFFF
        t.append(c)
    return t


TAB = _tab()


def crc16(data, crc=0xFFFF):
    """Like boot_crc16_update: the byte falls in at the bottom, not into the index."""
    for b in data:
        crc = (TAB[crc >> 8] ^ (crc << 8) ^ b) & 0xFFFF
    return crc


class BootSim:
    def __init__(self, flash=None, at45=None, app_present=False):
        self.flash = bytearray(flash or b"\xff" * FLASH_SIZE)
        self.at45 = bytearray(at45 or b"\xff" * AT45_LIMIT)
        if app_present:
            self.flash[MAGIC_ADDR - FLASH_BASE:MAGIC_ADDR - FLASH_BASE + 4] = \
                MAGIC.to_bytes(4, "little")
        self.out = bytearray()
        self.st = 0
        self.ln = 0
        self.cs = 0
        self.idx = 0
        self.cmd = 0
        self.buf = bytearray()
        self.pagebuf = bytearray(AT45_PAGE)   # the 66 words in dword_20000038
        self.crc = 0xFFFF
        self.crc_key = (0, 0)
        self.left = False                     # command 7 seen
        self.erased = False

    # ------------------------------------------------------------------ memory
    def _rd(self, addr, n):
        if addr < AT45_LIMIT:
            page, off = divmod(addr, AT45_PAGE)
            return bytes(self.at45[page * AT45_PAGE + off:page * AT45_PAGE + off + n])
        o = addr - FLASH_BASE
        if 0 <= o <= FLASH_SIZE - n:
            return bytes(self.flash[o:o + n])
        return b"\xff" * n

    def _program_words(self, addr, data):
        """boot_program_words: word by word, len>>2 words."""
        nwords = len(data) >> 2
        if addr >= 0x107FFF:
            for i in range(nwords):
                o = addr + 4 * i - FLASH_BASE
                w = data[4 * i:4 * i + 4]
                if not (0 <= o <= FLASH_SIZE - 4):
                    return addr + 4 * i
                for k in range(4):
                    # flash can only clear bits
                    self.flash[o + k] &= w[k]
        else:
            page, rest = divmod(addr, AT45_PAGE)
            wi = rest >> 2
            for i in range(nwords):
                self.pagebuf[4 * wi:4 * wi + 4] = data[4 * i:4 * i + 4]
                if wi == 65:
                    self.at45[page * AT45_PAGE:(page + 1) * AT45_PAGE] = self.pagebuf
                    wi = 0
                    page += 1
                else:
                    wi += 1
        return 0

    # ------------------------------------------------------------------ frames
    def _send(self, cmd, data=b""):
        cs = (cmd + 0x80 + sum(data)) & 0xFF
        self.out += bytes([0x68, len(data), len(data), 0x68, 0x80, 0x00, cmd])
        self.out += bytes(data) + bytes([cs, 0x16])

    def _ack(self):
        self.out.append(0x90)

    # ---------------------------------------------------------------- commands
    def _do(self, cmd, data):
        if cmd == 0:
            s = b"\x00" + (300).to_bytes(4, "little") + b"STM32F103VCT6\x00"
            s += b"F.0018.403.01.01  Dec 19 2012 14:49:52\x00"
            s += b"\x00\x00\x00\x00" + MAGIC_ADDR.to_bytes(4, "little")
            self._send(0, s[:255])
        elif cmd == 1:
            self._ack()
            for p in range(6, 256):
                o = (p << 11)
                self.flash[o:o + 0x800] = b"\xff" * 0x800
            self.erased = True
            self._scan()
        elif cmd == 2:
            if len(data) - 4 < 1:
                return
            addr = int.from_bytes(data[:4], "little")
            body = data[4:]
            code, where = 0, addr
            if addr + len(body) - 1 >= MAGIC_ADDR:
                code, where = 1, addr
            else:
                bad = self._program_words(addr, body)
                if bad:
                    code, where = 2, bad
                elif addr >= 0x108000:
                    got = self._rd(addr, len(body))
                    for i, (a, b) in enumerate(zip(got, body)):
                        if a != b:
                            code, where = 2, addr + i
                            break
            if code:
                self._send(2, bytes([code]) + where.to_bytes(4, "little")
                           + self._rd(where & ~3, 4))
            else:
                self._ack()
        elif cmd == 3:
            self._program_words(MAGIC_ADDR, MAGIC.to_bytes(4, "little"))
            if int.from_bytes(self._rd(MAGIC_ADDR, 4), "little") == MAGIC:
                self._ack()
            else:
                self._send(2, b"")
        elif cmd == 4:
            self._ack()
            self._scan()
        elif cmd == 5:
            self._ack()
            if len(data) >= 8:
                addr = int.from_bytes(data[:4], "little")
                ln = int.from_bytes(data[4:8], "little")
                if addr == 0:
                    addr, ln = APP_BASE, (ln - APP_BASE) & 0xFFFFFFFF
                if self.crc_key != (addr, ln):
                    self.crc_key = (addr, ln)
                    self.crc = crc16(self._rd(addr, ln), self.crc)
                    self.crc ^= 0xF021
            else:
                self.crc_key = (0, 0)
                self.crc = 0xFFFF
            self._send(5, b"\x00" + self.crc.to_bytes(2, "little") + b"\x00\x00")
        elif cmd == 7:
            self._ack()
            self.left = True
        elif cmd == 8:
            if len(data) < 5:
                return
            addr = int.from_bytes(data[:4], "little")
            n = data[4]
            if n >= 0x79:
                n = 120
            # The device answers a read at the very top of flash with silence:
            # nothing comes back when it starts inside the magic, and nothing
            # when it would run past MAGIC_ADDR + 8. Measured on a real one --
            # 0x0807FF80 + 120 returns the magic, 0x0807FF88 + 120 returns
            # nothing at all. The guard in front of command 2 evidently covers
            # reading too. Without this the model was easier to satisfy than
            # the device, which is the one thing a model must never be.
            if addr >= MAGIC_ADDR or addr + n > MAGIC_ADDR + 8:
                if FLASH_BASE <= addr < FLASH_BASE + 0x80000:
                    return
            self._send(8, b"\x00" + addr.to_bytes(4, "little") + bytes([n])
                       + self._rd(addr, n))
        else:
            self._ack()

    def _scan(self):
        area = self.flash[APP_BASE - FLASH_BASE:APP_BASE - FLASH_BASE + 0x7CFF0]
        for i, b in enumerate(area):
            if b != 0xFF:
                a = APP_BASE + i
                self._send(4, a.to_bytes(4, "little") + self._rd(a, 4))
                return
        self._send(4, b"")

    # ----------------------------------------------------------- state machine
    def feed(self, data):
        for b in bytes(data):
            self._byte(b)
        out, self.out = bytes(self.out), bytearray()
        return out

    def _byte(self, a):
        s = self.st
        if s == 0:
            if a == 0x68:
                self.st = 1
        elif s == 1:
            self.ln = a
            self.idx = 0
            self.buf = bytearray()
            self.st = 2
        elif s == 2:
            self.st = 3 if a == self.ln else 0
        elif s == 3:
            if a == 0x68:
                self.cs = 0
                self.st = 4
            else:
                self.st = 0
        elif s in (4, 5):
            self.st = s + 1 if a == 0 else 0
        elif s == 6:
            self.cs = (self.cs + a) & 0xFF
            self.cmd = a
            self.st = 7 if self.ln else 8
        elif s == 7:
            self.cs = (self.cs + a) & 0xFF
            self.buf.append(a)
            self.idx += 1
            if self.idx == self.ln:
                self.st = 8
        elif s == 8:
            self.st = 9 if a == self.cs else 0
        elif s == 9:
            self.st = 0
            if a == 0x16:
                self._do(self.cmd, bytes(self.buf))
