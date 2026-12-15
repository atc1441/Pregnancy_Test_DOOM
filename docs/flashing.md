# Flashing

Two ways in. **UART** goes through the device's own bootloader and needs three wires and
no probe — that is the one the case stays shut for. **SWD** needs a J-Link and access to
PA13/PA14, which on a closed device you do not have.

Whichever you use: **dump your device first.** Nothing in this repository can give you
back the firmware it shipped with.

---

## 1. Dump what is there

```
python -I src/tools/uartdump.py --port COM7 --out-dir dumps/mine --verify
```

Start the tool, then switch the device on. It writes:

| File | What |
|---|---|
| `flash_512k.bin` | the whole internal flash, bootloader included |
| `dataflash_p264.bin` | all 4096 dataflash pages, 264 bytes each, extra bytes and all |
| `id.txt` | what the bootloader says about itself |
| `optionbytes.bin`, `systemmemory.bin`, `backup.bin` | the rest |

It takes a few minutes at 115200; `--fast` halves that, see below. The tool **cannot
write**: it passes only commands 0 and 8 to the device and raises on every other one, so
erase, program, magic and go are not merely left undone but impossible.

What a dump cannot get back: the backup registers hold a few bytes of state that the
stock firmware keeps across power cycles, and `backup.bin` records them but the flasher
has no way to restore them. Everything else round-trips.

Going back later:

```
python -I src/tools/uartflash.py --port COM7 restore dumps/mine
```

That writes the application area and the dataflash and sets the magic if the dump had
one. It never touches pages 0..5 — the bootloader, which is still the one from the
factory.

## 2. Wiring

Three test points are brought out of the case:

| Point | What |
|---|---|
| PA9 | bootloader UART **TX** — to your adapter's RX |
| PA10 | bootloader UART **RX** — from your adapter's TX |
| PA8 | not touched by the bootloader. Unknown. Leave it alone |

Ground and power come from wherever your device gets them; the adapter and the device
need a common ground. **3.3 V logic.** The device runs at about 3 V.

The line is **8E1** — eight data bits with even parity, one stop bit. That is unusual
enough to be worth repeating: an adapter set to 8N1 will see only noise. The tools set it
for you; a terminal program will not.

## 3. Getting into the bootloader

After power-on the bootloader listens for 50 ms at 115200, then 50 ms at 230400, and then
jumps into the application. Every command it accepts holds it open another 2 seconds.

So the order is: **start the tool, then switch the device on.** The tool knocks
continuously with the identify command on both baud rates — 60 frames back to back, which
keeps the line busy across the whole 50 ms window — and the first frame that lands keeps
the bootloader awake.

If the application area has been erased, the magic at 0x0807FFF0 is gone with it and the
bootloader **stays forever**. That is the safe state: once you have erased, you have all
the time in the world.

`--fast` knocks at 230400 only. That aims at the second window, so it needs a real
power-on, but everything afterwards runs at twice the speed because an accepted command
freezes the baud rate.

Check the connection before anything else:

```
python -I src/tools/uartflash.py --port COM7 id
```

```
bootloader at 115200 baud
  version 300
  STM32F103VCT6
  F.0018.403.01.01  Dec 19 2012 14:49:52
  magic address 0x0807FFF0
```

## 4. Build

```
python -I src/tools/build.py        # build/doom.elf, .bin, .hex, .map
python -I src/tools/mkblob.py       # build/doomblob.bin
```

`build.py` looks for `arm-none-eabi-gcc` in `src/toolchain/arm-none-eabi` first, then in
`$ARM_GNU_TOOLCHAIN`, then on `PATH`. GCC 10.3 is what the shipped image was built with.

Or download a [release](../../releases) and use the files in it.

## 5. Write it

```
python -I src/tools/uartflash.py --port COM7 --backup dumps/mine app build/doom.bin
python -I src/tools/uartflash.py --port COM7 blob build/doomblob.bin
python -I src/tools/uartflash.py --port COM7 go
```

`app` takes a **raw binary**, not the hex file, and checks it before it erases anything:
the reset vector has to point inside the image, or it refuses. It then erases, writes,
asks the device for a CRC over what it wrote, compares that against its own, and only
then sets the magic. `--backup DIR` dumps everything first.

`blob` writes the game data into the dataflash. It is a 1 MiB write at 115200 and takes a
while; `--fast` is worth it here. The firmware uses 256 bytes of each 264-byte page, and
the tool does that conversion — including the bootloader's quirk that a page is only
written when its 66th word arrives.

`go` leaves the bootloader and starts the firmware. A power cycle does the same.

### The one rule

**Never write below 0x08003000.** That is the bootloader. Its own erase command never
touches it, so writing there only clears more of its bits and leaves it broken — and with
it the only way into a closed device. `uartflash.py` refuses addresses below 0x08003000
unless you pass `--force`.

## SWD instead

With a J-Link on PA13/PA14:

```
python -I src/tools/flash.py        # image + magic, as STM32F103VE
python -I src/tools/loadblob.py     # game data, through the running firmware
```

`flash.py` reads 0x08000000 first and refuses to do anything if no bootloader is there.
It addresses the chip as **STM32F103VE**: this VCT6 has 512 KiB of flash even though the
size register at 0x1FFFF7E0 reports 256, and the settings pages live above the half that
the VC entry knows about.

`loadblob.py` is different from the UART path: it does not write the dataflash itself. It
pushes the data through a mailbox in RAM at 0x2000B000 that the **firmware** watches while
it has no game data yet, and the firmware does the writing. So flash the firmware first,
then feed it the blob. If it is not listening, it says so.

Both accept `--sn` (or `$JLINK_SN`) to pick one probe out of several.

## When it does not work

| What you see | What it usually is |
|---|---|
| `the bootloader does not answer` | the device was not switched on while the tool was knocking; or TX/RX swapped; or the adapter is set to 8N1 |
| only noise, no frames | parity. It is 8E1 |
| `no answer to command 0 (n bytes of noise)` | the application is running and has the line. Power-cycle while knocking |
| the screen says `NO GAME DATA` | the dataflash is empty. Run `blob`, then power-cycle. The firmware waits there and does nothing else |
| `does not fit: the image would reach the magic` | the image is not linked for 0x08003000, or it is not our image |

## Testing the flasher without a device

`src/tools/bootsim.py` is a model of the bootloader, written from its disassembly: the
frame parser's state machine, all eight commands, both flashes with their real page
sizes. Both test suites run against it:

```
python -I src/tools/uartflash_test.py     # 23 checks
python -I src/tools/uartdump_test.py      # 10 checks
```

Every flasher command also takes `--sim`, which talks to the model instead of a serial
port. The whole path runs that way: erase, write, CRC, magic.
