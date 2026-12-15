# How the port works

How DOOM gets its data on this board, where the memory goes, and which parts break
quietly when they are changed.

## The shape of the problem

A Cortex-M3 at 64 MHz, 48 KiB of RAM, and the game data in a serial flash at the far end
of a 16 MHz SPI bus. DOOM wants 4 MiB of WAD and a zone allocator. Neither is available,
so:

- The WAD is converted ahead of time into `src/data/DOOM.DAT`, a pack with its own
  section table: flats, texture data, patch data, and the maps as records the engine's
  level setup reads directly. Two maps are in it, **E1M1** and **E1M5**.
- That pack is compressed into `build/doomblob.bin` (`src/tools/mkblob.py`) as a logical
  FAT12 volume split into 2048-byte blocks, each one deflated on its own.
- The dataflash holds the blob. Reads go through two 2 KiB RAM slots, and whatever is
  decompressed gets kept in the spare internal flash.

The renderer is not the bottleneck on this board. 61% of a frame is game logic, and over
half of that is waiting on flash, so the data path is what the frame rate depends on.

## The cache, from the outside in

| Where | Size | Cost of a hit |
|---|---|---|
| RAM slots | 2 x 2048 B | a `memcpy` |
| Internal flash cache | whole 2 KiB pages above the image, up to 56 of them | a `memcpy` |
| Dataflash, stored raw | 365 of 1526 blocks | one SPI read, 0.6 ms |
| Dataflash, compressed | the rest | SPI plus about 2.2 ms to inflate |

Which blocks are stored raw comes out of two measurements in `src/tools/`.
`hotblocks.txt` lists what the game reads and how often, 11020 requests over 266 blocks.
`missblocks.txt` lists what it was still inflating while playing. `mkblob.py` stores the
blocks from the second list raw first and fills the remaining budget from the first: the
hot list buys the average frame, the miss list buys the worst one. Together they cover
11020 of 11020 measured requests.

The internal flash cache only writes a page on the **second** miss of a block, and only
while a view is being drawn. It never evicts: when it is full it stops. Eviction costs flash
endurance and buys nothing here, because the working set is bigger than the cache either
way.

## The renderer

DOOM draws a column at a time. Here that is turned into strips: pass 1 walks the BSP and
records what should be drawn, pass 2 replays it. `R_ReplayWall` is copied into RAM at
startup (`.ramfunc`), because running it from flash costs more than the copy.

`detailLevel` picks how many columns are drawn across 240 pixels:

| Level | Columns | Measured |
|---|---|---|
| 2 (shipped) | 80 | 20.1 FPS |
| 3 | 40 | 29.7 FPS |

It is set in one place, `bank_splash()` in `src/board/shell.c`. Doubling the horizontal
resolution costs a third of the frame rate and is worth every point of it now that the
decompressor is out of the way.

Two settings are **sticky** and have to be written on every level, not only when they
change: `R_SetStripWidth` and `R_SetFlatSlots`. A level that needs fewer flat slots after
one that needed more would otherwise keep the old strip width and lay a three-slot flat
cache into space budgeted for one — which is in the middle of the arena, where the objects
and their function pointers live, and the crash it causes lands far from its cause.

## Memory

RAM, 48 KiB, from `src/board/stm32f103.ld`:

```
0x20000000  stack          4 KiB
0x20001000  core           18 KiB   BSS, data, the two decode slots, .ramfunc
0x20005800  frame base     26 KiB   split at run time per map and skill:
                                      view buffer   8.2 .. 14.9 KiB
                                      record cache  2.3 ..  6.3 KiB
                                      arena         3.8 KiB at least
0x2000C000  end
```

Core RAM is full to **4 bytes**. Anything new in BSS has to pay for itself by taking
something else out. The linker script asserts the frame, cache, arena and stack bounds,
so a change that does not fit fails the link instead of the device.

Flash: see [hardware.md](hardware.md#flash-map). The image ends just past 0x08032000
(where exactly depends on the compiler) and
everything from the next page boundary to 0x0807E800 is the block cache.

## Settings

Two 2 KiB pages, because a page has to be erased whole and two sets of settings on one
page would wipe each other out:

- **board page** (0x0807E800): touch calibration, language, brightness, sleep timeout,
  sound, and the strip reader's working point and empty-head response.
- **game page** (0x0807F000): what DOOM itself stores.

The board page is versioned. Loading migrates v3 and v4 layouts forward, so settings
survive a firmware update that adds a field.

## Start-up

`clock_init` runs before anything else and has one job worth knowing about: the bootloader
hands over **with the PLL running at 36 MHz**, and PLLMUL cannot be changed while PLLON is
set. So it parks on HSI, switches the PLL off, and only then sets up 64 MHz. `SCB_VTOR` is
set to the firmware's own vector table — the bootloader does that too, but a cold reset
does not.

Then: rails to their idle levels in the stock firmware's order, the panel, the dataflash,
the block cache, and a start screen with a progress bar. First picture in 300..400 ms.
Most of that is deliberate: the start screen is held for 400 ms so it does not flash past.

## The game data pack

`DOOM.DAT` is built from the shareware IWAD by a converter that is not part of this
repository; the pack it produces is. It is 2003760 bytes with a `DMCDOOM` header, a
section table at byte 256 and a map table at byte 1792. Each map carries up to three
*plans*: precomputed budgets for the view buffer, record cache, flat slots and arena,
chosen per skill group, so the run-time split above needs no allocator.

If you want a different map in it, you need that converter. The pack format is readable
from `src/doom/port/data/` if you want to write one.
