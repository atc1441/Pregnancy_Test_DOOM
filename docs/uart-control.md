# Talking to the running firmware

The bootloader described in [uart-bootloader.md](uart-bootloader.md) can put firmware on a
closed device over two test points, which is enough to flash it and nothing else. It is
gone the moment the application starts, and it knows nothing about what the application is
doing.

Everything this project needed to watch while the game ran -- what the strip reader sees,
whether a stick is in the head, what the settings hold -- came over SWD. That works on a
bench with a J-Link and nowhere else. So the firmware answers for itself as well, on the
same two pins, and a bench with nothing but a USB-serial adapter can still look inside.

## The frame

The bootloader's format, unchanged:

```
68 L L 68 00 00 CMD data[L] CS 16      to the device
68 L L 68 80 00 CMD data[L] CS 16      back
```

`CS` is `(dir + 0 + CMD + sum(data)) & 0xFF`. 115200 baud, **8E1** -- even parity, as the
bootloader uses.

The commands are numbered from 0x40 up, where the bootloader has nothing, so no frame can
be mistaken for the other side's. The firmware ignores any command outside its own range,
and the bootloader ignores these.

| CMD | name | sends | gets back |
|---|---|---|---|
| 0x40 | hello | -- | `"CBD"`, version, uptime in ms, game data present, stick in head |
| 0x41 | read | addr(4) + len(1) | addr(4) + the bytes |
| 0x42 | write | addr(4) + bytes | addr(4) + how many landed |
| 0x43 | settings get | -- | the whole `board_set_t` |
| 0x44 | settings put | off(1) + bytes | off(1) + how many landed |
| 0x45 | settings save | -- | 1 on success |
| 0x46 | boot | -- | nothing; restarts into the bootloader's window |
| 0x47 | time | secs(4), or nothing to only read | secs(4), running(1) |

## What it will and will not touch

Reading is allowed anywhere that exists: flash, SRAM, the peripheral block, the panel
behind the FSMC, the core registers, the system memory. Reading is harmless and is usually
the whole point. An address outside those ranges is refused rather than read, because a
fault raised by a diagnostic command helps nobody.

Writing goes only to RAM and to peripherals. Flash is left to the bootloader, which erases
properly: writing single words into programmed flash can only clear bits, and the result
looks like a bug somewhere else entirely. Settings are the exception, and they have their
own command -- `settings put` changes the copy in RAM, `settings save` writes it through
the normal path, the same one the settings screen uses.

## The cost of asking

It all runs in the USART1 interrupt, so a command interrupts whatever the device was
doing. At 115200 a byte takes 87 us: the longest answer, 120 bytes of memory, holds the
processor for about 11 ms. That is noticeable in a frame of the game and harmless outside
one. `settings save` writes flash and stalls the core for longer still, which is why it is
a separate command rather than part of every change.

`hello` reports the stick from the buffered state rather than measuring: a real reading
lights the beam and waits 65 ms for it to settle, and doing that inside an interrupt would
stop everything, the game included.

## Use

```
python -I src/tools/uartctl.py --port COM3 hello
python -I src/tools/uartctl.py --port COM3 read 0x20000000 64
python -I src/tools/uartctl.py --port COM3 write 0x20000000 deadbeef
python -I src/tools/uartctl.py --port COM3 settings
python -I src/tools/uartctl.py --port COM3 set bl_pct 80
python -I src/tools/uartctl.py --port COM3 save
python -I src/tools/uartctl.py --port COM3 time          # set it from this machine
python -I src/tools/uartctl.py --port COM3 time --show   # only read it
python -I src/tools/uartctl.py --port COM3 boot
```

`set` names the fields of `board_set_t`; `settings` prints them all. The tool and
`src/board/board.h` carry the same layout in two places and have to be kept in step --
`settings` says so plainly if the lengths disagree rather than printing nonsense, and
`src/tools/uartctl_test.py` parses the header and compares the two field by field, so a
change on one side fails a test instead of quietly printing numbers from wrong offsets.
It needs no device.

The firmware mirrors its own log on this line, so an answer can arrive with log text
around it. The tool looks for its frame inside what came back instead of assuming the
reply starts at the first byte.

## The clock

Seconds since 2000-01-01 00:00, local time, which is how the firmware counts.
`board_rtc_set` does the work rather than the registers being written directly: the RTC
wants its backup domain unlocked, a configuration window entered and the write waited out,
and getting that wrong from outside stops the clock instead of merely setting it wrong.

`uartflash.py app --go` sets it by itself once the firmware is up, because a device that
has only ever been flashed shows `--:--` and the machine doing the flashing knows the
time. It is a convenience and not part of the flash: if the firmware does not answer, the
flasher says so and still reports success, because the firmware really is on the device.
`--no-clock` skips it.

## Getting back to the bootloader

`boot` restarts the device, which opens the bootloader's 100 ms window; the flasher has to
knock inside it. The flasher does this by itself -- the same nine bytes that make up its
knock are watched for here too, so `uartflash.py` can be pointed at a running device
without anyone touching the power.
