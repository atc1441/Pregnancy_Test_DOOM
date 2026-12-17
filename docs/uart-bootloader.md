# The device's own bootloader

The device has a serial bootloader in the first six flash pages, and it stays there: its
own erase command never touches it. This is its protocol, as `src/tools/uartflash.py` and
`src/tools/uartdump.py` speak it. `src/tools/bootsim.py` implements the same thing as a
model, which is what the test suites run against.

What it is good for: re-flashing a **closed** device through the three test points that
are brought out, **PA8, PA9, PA10**.

## Where it lives

| Area | Addresses | What |
|---|---|---|
| Bootloader | 0x08000000 .. 0x08002FFF | pages 0..5, its own vector table at 0x08000000 |
| Application | 0x08003000 .. 0x0807FFFF | pages 6..255, its own vector table at 0x08003000 |
| Magic | 0x0807FFF0 | `0x87654321` = "there is a valid application here" |

To start the application it sets `SCB.VTOR` to 0x08003000, loads the MSP from the first
word and jumps the reset vector.

## The line

- **PA9** = USART1 TX, alternate function push-pull, 50 MHz
- **PA10** = USART1 RX, floating input
- **PA8 is never touched by the bootloader.** What the third test point is for is unknown.
- 9 data bits with **even parity**, 1 stop bit — on a PC that is **8E1**.
- **115200 baud**, switching to **230400** after 50 ms.

The core runs at 36 MHz while the bootloader is in charge (HSI/2 x PLL9), and SysTick at
1 ms.

## The window

1. Start at 115200, counter 50.
2. After **50 ms** with no command: switch to 230400, counter 50 again.
3. After another **50 ms**: if the magic is there, jump into the application.

**Every accepted command sets the counter to 2000**, so each one holds the bootloader open
for 2 seconds, and the next extends it again.

**With no magic the bootloader stays forever**, at 230400. That is the safe state: once
you have erased (command 1 takes the magic with it), you can take as long as you like.

That safe state is only reached when the erase *finishes*. It clears the application
first and the magic last, so an erase abandoned part way leaves the magic standing over
an empty application -- measured here as `app 0x08003000: ffffffff` with
`magic 0x0807FFF0: 21436587` still set. The bootloader then jumps into nothing and
crashes, so neither it nor the running firmware's knock handler answers, and the only way
back in is the 100 ms window after a reset or a power cycle. It is recoverable, but it is
the one state worth not entering: wait the erase out rather than cutting it short.

## Frame format

The same shape as IEC 60870-5 FT1.2, with its own contents.

To the device:

```
68  L  L  68  00  00  CMD  data[L]  CS  16
```

From the device:

```
68  L  L  68  80  00  CMD  data[L]  CS  16
```

- `L` counts **only the data bytes**, not the three bytes before them.
- `CS` = the sum of everything between the second 0x68 and CS, masked to a byte, so
  `(dir + 0 + CMD + sum(data)) & 0xFF`. `dir` is 0 towards the device and 0x80 back.
- An acknowledgement is **one single byte, 0x90** — not a frame.

The parser is a state machine over exactly that sequence; any byte out of place throws it
back to the start.

## One address space, two flashes

Reading and writing see both memories at once:

| Address | Goes to |
|---|---|
| < 0x108000 | **the external dataflash**: page = addr / 264, offset = addr % 264 |
| >= 0x108000 | **the MCU address itself** — internal flash, RAM, registers |

0x108000 is 4096 x 264, the whole dataflash. So the same three wires can also fill the
external flash, which is what `uartflash.py blob` uses.

## Commands

| CMD | Data in | Answer |
|---|---|---|
| 0 | — | frame 0: status 0, version 300, MCU name, a build string, four zero bytes, magic address 0x0807FFF0 |
| 1 | — | 0x90, then erase of pages 6..255, then frame 4 like command 4 |
| 2 | address (4, LE) + payload | 0x90 on success, else frame 2 with 12 bytes: error code, address, the word at that address |
| 3 | — | writes the magic; 0x90 or frame 2 |
| 4 | — | 0x90, then frame 4: 8 bytes (the first address from 0x08003000 that is not 0xFF, and the word there) or empty |
| 5 | empty, or 8 bytes: address + length | frame 5, 5 bytes: status 0 + CRC16 |
| 7 | — | 0x90, then jumps into the application |
| 8 | 4 bytes address + 1 byte length (max 120) | frame 8: status 0, address (4), length (1), data |

Error codes from command 2: **1** = the range would overwrite the magic, refused.
**2** = programming failed, or the read-back did not match.

### The top of flash cannot be read

Command 8 is answered with **silence** -- no frame, no error code, nothing -- when the read
starts at or above the magic (0x0807FFF0), and equally when it would run past
0x0807FFF8. Measured on a device:

| Request | Answer |
|---|---|
| `0x0807FF80` + 120 | fine, and the magic is in the data |
| `0x0807FF88` + 120 | nothing |
| `0x0807FFF0` + 1 | nothing |
| `0x0807FFF8` + 1 | nothing |

So the guard that stops command 2 from overwriting the magic covers the read path too, and
it refuses by saying nothing rather than by returning error 1. The last **eight bytes** of
flash are therefore not readable over this protocol at all. They are erased (0xFF) on the
devices seen so far; `uartdump.py` fills them in and reports that it did.

Command 2 writes **word by word** (`len >> 2`), so the payload should be a multiple of 4.
`L` is a single byte, which leaves room for up to 251 payload bytes in one frame.

Command 5 with address 0 means "from 0x08003000", and then reads the length as an end
address. With no data it resets the CRC state; several calls accumulate.

There is one quirk worth knowing when writing the dataflash: a page is only committed when
its **66th word** arrives. Write 65 words and nothing lands. `uartflash.py` always pads to
whole pages because of it.

### The build string differs between devices

Command 0 returns a build string, and it is not the same everywhere. Two devices seen so
far:

| Device | String |
|---|---|
| one | `F.0018.403.01.01  Dec 19 2012 14:49:52` |
| another | `STM32F10x&F.0009.403.01.06  Jul  5 2011 17:07:44` |

Both answer version 300 and both name the magic at 0x0807FFF0, so the protocol is the
same; only the string is not. Do not match on it.

## Two things that look like silence but are not

Both cost an afternoon, and both come from treating a quiet line as a ready device.

**The first command after the knock is swallowed.** The knock sends sixty frames in one
go to be sure one lands in the 50 ms window. The device answers every one of them, and
while it is working through that backlog it ignores what arrives on top. Measured: knock,
then three command 0 in a row -- the first gets nothing, the second and third answer at
once. Spend one throwaway command after knocking, and the real one gets through.

**Commands 1 and 5 acknowledge before they work.** Erase answers `0x90` immediately and
then erases a quarter of a megabyte; the CRC answers `0x90` and then reads however much
was asked for. Only when they are finished does the frame come (4 for erase, 5 for the
CRC). In between the line is silent -- so a reader that waits for silence collects the
ack, decides it is done, and sends the next command into a device that is still busy and
deaf. That next command simply vanishes, with no error anywhere.

So: wait for the frame you expect, not for the line to go quiet.

## CRC16

Table driven, 256 entries of 16 bits, the ordinary CCITT table for polynomial **0x1021**.
The loop is **not** the usual one:

```c
crc = tab[crc >> 8] ^ (crc << 8) ^ byte;   /* the byte goes in at the bottom, not into the index */
```

Start value **0xFFFF**, and what the device reports is that value XOR **0xF021**.

```python
TAB = []
for i in range(256):
    c = i << 8
    for _ in range(8):
        c = ((c << 1) ^ 0x1021) & 0xFFFF if c & 0x8000 else (c << 1) & 0xFFFF
    TAB.append(c)

def boot_crc16(data, crc=0xFFFF):
    for b in data:
        crc = (TAB[crc >> 8] ^ (crc << 8) ^ b) & 0xFFFF
    return crc        # reported as crc ^ 0xF021
```

## A flash, step by step

1. **Get in.** Power off, power on, and send command 0 continuously while it comes up —
   first at 115200, then at 230400. Once it answers it stays (2 s per command).
2. **Erase** (command 1). That takes the magic with it, so from here the bootloader will
   not run away no matter how long you take.
3. **Write** (command 2) in chunks of, say, 240 bytes, counting the address along.
   Internal flash from 0x08003000, dataflash from 0, the address decides.
4. **Check** (command 5 over what you wrote, or read it back with command 8).
5. **Set the magic** (command 3).
6. **Start** (command 7), or power-cycle.

That is exactly what `src/tools/uartflash.py app` does.

## Still unknown

- **PA8.** The bootloader never reads it.
- **A way back into the bootloader from a running application.** The magic is only ever
  touched by the bootloader itself. The stock application has its own USART1 handler, and
  whether that offers a way back has not been looked at.
