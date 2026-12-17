# The hardware

The parts of the board the firmware drives, and the values it drives them with. Where a
datasheet and the device disagree, what stands here is what the device does.

## MCU

**STM32F103VCT6**, Cortex-M3, LQFP100.

- **512 KiB of flash.** The size register at 0x1FFFF7E0 reports 0x0100, which is 256 KiB,
  and the part number says the same. It is wrong: a word written at 0x08060000 reads
  back, and 0x08020000 does not change with it, so it is not a mirror. Programmers have
  to be told `STM32F103VE`, or they will refuse the upper half.
- 48 KiB SRAM, all of it used.
- **64 MHz.** No crystal is fitted, so the PLL runs off HSI/2 with a multiplier of 16.
  That is the ceiling on this board. Flash latency 2 with the prefetch on.
- The bootloader hands the application over with **the PLL already running at 36 MHz**.
  PLLMUL cannot be changed while PLLON is set, so `clock_init` parks on HSI and switches
  the PLL off before it sets its own. Without that the firmware would run at 36 MHz and
  nothing would look wrong except every measured time.
- IWDG is kicked every 64 ms. SysTick is 1 kHz.

## Flash map

```
0x08000000  bootloader, 12 KiB     pages 0..5, the device's own. Never written from here
0x08003000  our image              src/tools/memmap.py prints its size
after it    block cache            whole 2 KiB pages, grown as the game runs
0x0807E800  board page             touch calibration, language, sensor, brightness, sleep
0x0807F000  game page              volume, key setup
0x0807F800  free                   the bootloader's magic 0x87654321 sits at 0x0807FFF0
```

## Display

Solomon **SSD1289**, 240x320, RGB565, on the FSMC.

| | |
|---|---|
| Bus | bank 1 NE1, command at 0x60000000, data at 0x60020000 (address bit 16 is RS) |
| Timing | BCR1 0x5011, measured BTR 0x00000201. Faster settings left the glass blank |
| Reset | PD6 |
| Panel registers | the stock firmware's list, kept as it is. R01h = 0x72EF, R11h = 0x6838, gamma R30..R3B unchanged |
| Reported ID | 0x9919 on one device, 0x1313 on another. Read R00 twice: the first read is a dummy |

A word store to 0x60020000 pushes two pixels: the FSMC splits it into two halfword
accesses and both carry bit 16. That is the fast path for filling.

The panel is portrait, 240 wide and 320 tall, and the firmware uses it that way: the game
view sits in the upper part, the controls below it from y = 150 down.

**GRAM reads back.** Set a window (R44 both ends of the fast axis, R45/R46 the slow one,
R4F/R4E the corner the counter starts from), send command 0x22, throw the first read away
and every read after that hands over one pixel and steps on. The fast axis is mirrored
against screen x, so the stream is row by row from the top and right to left inside a row;
`src/board/lcd.c` has how that was measured.

Because the FSMC is memory mapped, a debug probe can do all of this itself without any
code on the device -- it drives the same bus cycles the CPU would. That is all
`src/tools/shot.py` is: it halts the core, sets the window, reads 240x320 pixels and
writes a PNG. The firmware never finds out.

## Touch

Four-wire resistive, read with ADC1.

| | |
|---|---|
| Plate A | PB0 = ADC1_IN8, driven from PC6 |
| Plate B | PB1 = ADC1_IN9, driven from PC7 |
| Default calibration | X0 980, X1 3135, Y0 1309, Y1 2734 — from the stock firmware |
| Sampling | every 10 ms from the SysTick handler; only a stable change is pushed |

Calibration is in the service menu: four crosses and a check tap. If the result would be
unusable — points too close together, or the check tap lands somewhere else — nothing is
stored.

The touch areas are bigger than what is drawn: the round FIRE button is 42 px
of radius on the glass and 52 px sensitive, the MENU pill grows 16 px on every side, and
the D-pad catches the rest of the left half by sector, so a finger that misses an arm
still moves. `src/board/plat.c` holds the numbers; `src/board/lcd.c` holds the one table
that both drawing and hit testing read, so the two cannot drift apart.

## Dataflash

Atmel **AT45DB081E**, 1 MiB, JEDEC 0x1F2500, on SPI2 in mode 3.

| | |
|---|---|
| CS | PB10 |
| SCK / MISO / MOSI | PB13 / PB14 / PB15 |
| Page | **264 bytes**, not 256. 4096 of them |
| Clock | BR = 0, about 16 MHz |
| Reads | DMA, one page at a time |

Two rules the firmware keeps and you should too: **never** send the command that puts the
chip into 256-byte page mode (it is a one-time programmable bit), and **never** chip-erase
it. The firmware uses the first 256 bytes of each page for the game data and lets the
flasher deal with the other 8.

## The rest

| | |
|---|---|
| Backlight | PC9, PWM from TIM8 channel 4 at 1 kHz. BDTR MOE has to be set or nothing comes out. The timer is set up once and only CCR4 moves afterwards |
| Piezo | TIM5 channel 2 on PA1, PA2 held low. 3000 Hz, which is what the stock firmware used — a piezo off its resonance is much quieter |
| RTC | 32 kHz crystal, counter is seconds since 2000-01-01. A password in BKP_DR2 marks the counter as ours |
| Strip reader | seven LED/photodiode pairs: five zones, one step channel (PE1 + PC5), one presence channel (PD2 + PC5), active low. DAC1 on PA4 sets the working point, DAC2 on PA5 is the second rail, the sum is read on PA6, stick presence on PA7 |
| Standby | STOP mode with the RTC alarm, 3 uA; the device wakes on its own button |

## Test points

**PA8, PA9, PA10** are brought out of the closed case.

- **PA9** is USART1 TX, **PA10** is USART1 RX: that is the bootloader's line, 8E1, 115200
  then 230400. See [uart-bootloader.md](uart-bootloader.md).
- **PA8** is not touched by the bootloader at all. What it is for is unknown — ground, a
  strap, or something the application uses. Leave it unconnected.

SWD is on **PA13/PA14**, which are not brought out. The firmware never reconfigures them.
It also never touches the option bytes.

## What the firmware does not touch

- It does not write below 0x08003000.
- It does not change the option bytes.
- It does not chip-erase the dataflash or touch its page-size bit.
