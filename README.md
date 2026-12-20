# Congratulations, it's DOOM

A digital pregnancy test, the kind with a little screen that spells the result out for you,
playing DOOM. Nothing was bolted on: the STM32 that used to stare at a test strip now runs
E1M1 at 20 frames a second on the device's own 240x320 panel, with a D-pad drawn on the
same touch glass, and fires a shotgun through a piezo that was built to beep once. Pick
DOOM from the menu and the result window shows exactly what the thing was made to show.
Two blue lines. Positive.

The chip is an STM32F103VCT6: Cortex-M3 at 64 MHz, 512 KiB of flash, 48 KiB of RAM, and a
1 MiB serial dataflash where the game lives. A DOOM WAD does not fit and the engine's WAD
loader is not even built in, so the maps, textures and sprites are packed ahead of time,
deflated block by block, and pulled off the SPI bus while you walk. The device's own bootloader is
left exactly where it is, so the case never has to come open: firmware and game data go in
over the two test points PA9 and PA10.


Here is a YouTube video that shows the general function
https://youtu.be/s5oWpTba09I

[![YoutubeVideo](https://img.youtube.com/vi/s5oWpTba09I/0.jpg)](https://www.youtube.com/watch?v=s5oWpTba09I)


| | | |
|---|---|---|
| ![Start screen](docs/img/menu.png) | ![DOOM](docs/img/doom.png) | ![Settings](docs/img/settings.png) |
| start screen | E1M1 | settings |

Those are the device's own pixels, pulled out of the panel over SWD with
[`src/tools/shot.py`](src/tools/shot.py) -- not mock-ups and not a camera.

## The firmware

**DOOM.** The full engine with E1M1 and E1M5 of the shareware IWAD, 80 columns wide, about
20 frames a second. Saved games, menus, intermission screens and the finale all work.
Sound comes out of the device's piezo. The controls are drawn on the glass and read from
the touch panel: a D-pad with 42 px arms, a round FIRE that also triggers USE, and a MENU
button.

**The test stick is a trigger.** A strip in the reader head holds FIRE down for as long as
it is in, and taps USE once on the way in, exactly like the FIRE button -- the head is a
switch, and what the game reads is its level, not the moment it changed. That matters: put
the strip in and then start a game, which is the way round anyone would do it, and an
insertion the game had to catch would already be over. The head is sampled from the SysTick
interrupt while the game has it armed, so the trigger follows within 10 ms -- a third of the
time the glass buttons need.

What the head answers on is light, not a level: the strip takes light off the detector, 660
counts against 1060 for an empty head, measured one state at a time with a used strip and an
unused one. Both sit in the same band, because the paper decides this and not the lines
printed on it. The gate, the working point and one lit zone are set up once and left standing
while the game has the head, so a poll is a single conversion of about twenty microseconds.

And because it is a pregnancy test holding the trigger, a monster killed that way gets an
answer:

| | |
|---|---|
| ![Verdict](docs/img/doom-verdict.png) | ![Verdict, German](docs/img/doom-verdict-de.png) |

Which answer is `M_Random`'s business, not `P_Random`'s -- a line of text drawn from the
play simulation's generator would pull every recorded demo out of step. It grows out of the
middle of the view over half a second and stands there for two and a half.

It is drawn into the picture, not over it. The renderer sends the whole 3D view every frame,
so words painted on the finished frame were wiped and put back twenty times a second, which
is exactly what that looks like. Instead the characters go into the strip buffer between
`R_DrawStrip` and the pump, as palette indices among the wall columns -- nothing comes after
them, so there is nothing to flicker and nothing to clean up afterwards. They are sampled
out of the 8x8 font at three rows per column of width, because a rendered column is three
glass pixels wide and a row is one. The engine's own message line is no use for this: the
status band is addressed to glass rows 200..239, which is where the pad and FIRE are, so
nothing written there is ever seen.

**The start screen** is the test. It draws the stick with its result window, the time, and
three buttons: DOOM, SETTINGS and OFF. The window stays empty until something has actually
been measured -- an empty head says INSERT TEST and nothing else, because a result nobody
measured is worse than no result.

![The start screen with a strip in the head](docs/img/home-stick.jpg)

Push a strip in and it reads it by itself, without being told which button to press, and
says what the device was built to say: NOT PREGNANT, PREGNANT, or TEST INVALID when the
control line is missing. The lines in the window are drawn the way they were found, grey or
blue, and the window shows a minus or a plus. Underneath it prints what the reader actually
saw, channel by channel, so the verdict can be checked rather than believed.

The backlight goes dim for the last five seconds before standby, which comes after an idle
time you can set.

**SETTINGS** holds everything else:

| Entry | What it does |
|---|---|
| SLEEP | idle minutes until standby, or off |
| BRIGHTNESS | backlight |
| SOUND | piezo on or off |
| LANGUAGE | German or English |
| SET CLOCK | set the real-time clock |
| TOUCH CALIBRATION | tap four crosses, then one check tap |
| SENSOR | measure the optical strip reader, or calibrate it on an empty head |

Settings are kept in flash and survive a firmware update. Every string exists in both
languages; a device that has never been set up starts in English.

The strip reader needs a baseline from an empty head before it can read anything, and
without one it is not asked to guess. A device that has never been calibrated takes that
baseline at the first start, and only then asks whether the head was empty. That order
looks backwards and is not: the presence check drives the beam from the calibrated working
point, so before there is a calibration it falls back to a default and reads an empty head
as 614 against a threshold of 860 -- a strip that is not there. After calibrating, the same
reading means something, and if it turns out a strip was in the head the baseline has the
strip baked into it and is thrown away rather than kept. A wrong zero is worse than none:
it makes every later reading plausible and wrong.

## Numbers

| | |
|---|---|
| Frame rate at 80 columns | 20.1 FPS |
| Frame rate at 40 columns | 29.7 FPS |
| Power-on to start screen | 300..400 ms |
| Current at 3.0 V, backlight 100 / 50 / 10 % | 239 / 133 / 47 mA |
| Standby | 3 uA |

The game data sits in the external dataflash as a deflate image. The blocks the game reads
most often are stored uncompressed; the rest are inflated into two RAM slots and cached in
the unused internal flash above the firmware. `src/tools/memmap.py` prints the full layout
of a built image.

## Hardware

| Part | Detail |
|---|---|
| MCU | STM32F103VCT6, Cortex-M3, 512 KiB flash, 48 KiB SRAM |
| Clock | HSI/2 x PLL16 = 64 MHz. No crystal is fitted |
| Display | Solomon SSD1289, 240x320 RGB565, FSMC bank 1 NE1, reset on PD6 |
| Touch | four-wire resistive, ADC1 on PB0/PB1, drivers PC6/PC7 |
| Dataflash | Atmel AT45DB081E, 1 MiB, 264-byte pages, SPI2 (PB10, PB13, PB14, PB15) |
| Backlight | PC9, PWM from TIM8 channel 4 at 1 kHz |
| Piezo | TIM5 channel 2 on PA1, PA2 held low |
| Strip reader | seven LED/photodiode pairs, working point on DAC1 (PA4), read on PA6, stick presence on PA7 |
| Test points | PA9 is the bootloader's UART TX, PA10 its RX. PA8 is unused by the bootloader |

The flash size register reports 256 KiB and the part number agrees, but the chip has
512 KiB. A word written at 0x08060000 reads back and 0x08020000 does not change with it.
Programmers have to be told `STM32F103VE` or they refuse the upper half.

More in [docs/hardware.md](docs/hardware.md).

## Before you flash

- **Dump your device first.** The stock firmware and the contents of the stock dataflash
  are not in this repository. Your own dump is the only way back.
- Flashing can brick the device. No warranty of any kind, see [`COPYING`](COPYING).

## Flashing

Full instructions, wiring and troubleshooting: [docs/flashing.md](docs/flashing.md).

Dump what is on the device now. This tool only reads; it cannot write.

```
python -I src/tools/uartdump.py --port COM7 --out-dir dumps/mine --verify
```

Build, or take the files from a [release](../../releases):

```
python -I src/tools/build.py      # build/doom.elf .bin .hex .map
python -I src/tools/mkblob.py     # build/doomblob.bin
```

`arm-none-eabi-gcc` is found in `src/toolchain/arm-none-eabi`, in `$ARM_GNU_TOOLCHAIN`, or
on `PATH`.

Write it over UART, through the device's own bootloader. Start the tool, then switch the
device on.

![The test points on the back of the case](docs/img/test-points.jpg)

Five pads sit under the battery lid, reachable without opening the case: from the top,
battery positive, PA8 which the bootloader leaves alone, PA9 its TX, PA10 its RX, and
ground. TX goes to the adapter's RX and RX to its TX. The device runs at 3.3 V, so the
adapter has to as well.

```
python -I src/tools/uartflash.py --port COM7 app  build/doom.bin
python -I src/tools/uartflash.py --port COM7 blob build/doomblob.bin
python -I src/tools/uartflash.py --port COM7 go
```

The same two pins reach the running firmware, not just the bootloader. It answers for
itself: memory, settings, and a way back into the bootloader without touching the power.
That is what a bench with no debugger needs to see what the device is doing.

```
python -I src/tools/uartctl.py --port COM7 hello
python -I src/tools/uartctl.py --port COM7 settings
python -I src/tools/uartctl.py --port COM7 read 0x20000000 64
```

Full description: [docs/uart-control.md](docs/uart-control.md).

Or over SWD with a J-Link on PA13/PA14, which a closed device does not expose:

```
python -I src/tools/flash.py      # image and the bootloader's magic
python -I src/tools/loadblob.py   # game data, through the running firmware
```

The image is linked for 0x08003000 and the bootloader's magic goes to 0x0807FFF0. Nothing
in this repository writes below 0x08003000. That is the bootloader, its own erase command
never clears it, and while it is intact the device can be re-flashed over three wires.

## Screenshots

There is no framebuffer in RAM to copy: the firmware draws straight into the panel's own
GRAM over the FSMC. The FSMC is memory mapped, so a J-Link can read those pixels itself --
it drives the same bus cycles the CPU would, and nothing is uploaded to the device.

```
python -I src/tools/shot.py docs/img/menu.png            # whatever is on the glass
python -I src/tools/shot.py shot.png --scale 2           # for a README
```

The core is halted while the panel's read window is set, and resumed afterwards. Every
image in this file was made with it, including these two:

| | |
|---|---|
| ![DOOM title](docs/img/doom-title.png) | ![Sensor](docs/img/sensor.png) |
| the title screen, over the touch D-pad | the strip reader's own page |

## Layout

```
src/board/    panel, touch, dataflash, clock, backlight, menus, settings
src/doom/     the DOOM engine and the port layer that runs it on this board
src/data/     DOOM.DAT, the packed game data
src/tools/    build, pack, flash, dump, screenshots, and tests for the flasher
docs/         flashing, hardware, the UART protocols, internals
docs/img/     the screenshots above, straight off the device
build/        output, not in git
```

How the port works, what the memory map looks like and which parts are easy to break:
[docs/internals.md](docs/internals.md).

## Releases

Every push builds the firmware and publishes it: `doom.hex`, `doom.bin`, `doom.elf`,
`doomblob.bin` and `SHA256SUMS`, plus a zip with the flashing tools and docs. The version
comes from the `VERSION` file and the build number; a pushed `v*` tag makes a release of
that name.

## Licences and credits

**GPL-2.0-or-later**, because the DOOM engine is. The full text is in [`COPYING`](COPYING).
Anyone who hands on a built binary has to hand on the source of that same build with it.

| What | Where | Licence |
|---|---|---|
| DOOM, Copyright (C) 1993-1996 id Software, Inc. | `src/doom/engine/` | GPL-2.0-or-later |
| Chocolate Doom, Copyright (C) 2005-2014 Simon Howard and contributors, including its PC speaker rules | `src/doom/engine/`, `src/doom/port/game/s_pcspk.c` | GPL-2.0-or-later |
| Code shared with Raven Software's Heretic and Hexen through Chocolate Doom, Copyright (C) 1993-2008 Raven Software | `src/doom/engine/m_misc.c`, `m_controls.*`, `v_video.c`, `d_ticcmd.h`, `tables.h` | GPL-2.0-or-later |
| Overrun emulation from PrBoom-plus, Copyright (C) 2005, 2006 Andrey Budko | `src/doom/engine/p_map.c`, `p_maputl.c`, `p_spec.c` | GPL-2.0-or-later |
| doomgeneric by ozkl, commit `dcb7a8dbc7a16ce3dda29382ac9aae9d77d21284`. Every imported file is listed with its hash in `src/doom/engine/UPSTREAM.txt` | `src/doom/engine/` | GPL-2.0-or-later |
| The DOOM port this firmware builds on: the strip renderer, the data pack readers, the overlay and object code, Copyright (C) 2026 Artur Bieniek | `src/doom/` | GPL-2.0-or-later |
| font8x8 by Daniel Hepper, after Marcel Sondaar's `font8_8.asm` and the IBM VGA fonts | `src/doom/platform/mcu/font8x8.c` | public domain |
| Raster images of DejaVu Sans Bold, rendered by `src/tools/mkfont.py`. Only the rasters are here, not the font file | `src/board/font_ui.c` | Bitstream Vera / Arev, notice in that file |
| Board layer and tools: panel, touch, dataflash, clock, backlight, menus, settings | `src/board/`, `src/tools/` | GPL-2.0-or-later |

Licence headers stay with the code they came with: the files under `src/doom/` keep their
authors' notices, and `src/board/font_ui.c` keeps the font's. Nothing else carries a
per-file header; the board layer and the tools are covered by this section.

`src/data/DOOM.DAT` is packed from id Software's DOOM 1.9 **shareware** IWAD, which may be
redistributed. It holds episode 1 maps E1M1 and E1M5 and is not the registered game. The
registered IWAD, and anything converted from one, is not here and must not be added. The
strings and tables in the pack that come from the engine stay GPL-2.0-or-later.

Not affiliated with, endorsed or sponsored by id Software, ZeniMax Media, Microsoft, or the
maker of the device. DOOM is a registered trademark of id Software LLC, a ZeniMax Media
company.
