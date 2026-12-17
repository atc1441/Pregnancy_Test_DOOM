/* STM32F103VCT6: 512 KB flash (measured, not from the datasheet -- the size
   register reports 256), 48 KB SRAM. RC_SETS is 32, so the record cache is
   2336 bytes and an E1M1 plan fits under 48 KB.

   The image starts at 0x08003000 and not at 0x08000000: below it sits the
   device's own bootloader (pages 0 to 5). Its erase command never drops it,
   and while it is there the device can be re-flashed over two wires without
   opening the case. It jumps to us when its magic is at 0x0807FFF0.

       0x08000000  bootloader, 12 KB      -- not our area
       0x08003000  our image
       after it    block cache up to 0x0807E800
       0x0807E800  board page
       0x0807F000  game page
       0x0807F800  stays free: the bootloader's magic lives there */

MEMORY
{
    FLASH    (rx)  : ORIGIN = 0x08003000, LENGTH = 0x7B800
    SETTINGS (r)   : ORIGIN = 0x0807F000, LENGTH = 0x800
    RAM      (rwx) : ORIGIN = 0x20000000, LENGTH = 0xC000
}

STACK_SIZE = 0x1000;
/* Four decoded AT45 blocks live in the core. The plan budget still fits. */
/* Raised from 0x4800 by 32 bytes: the fixed core was full to the last byte
   and the result strip of the game needs three pointers' worth. The dynamic
   region below loses the same 32 out of about 26,500, which no frame plan
   notices. */
CORE_SIZE  = 0x4820;

FRAME_BASE = ORIGIN(RAM) + STACK_SIZE + CORE_SIZE;
RAM_END    = ORIGIN(RAM) + LENGTH(RAM);

FRAME_MIN = 8368;
FRAME_MAX = 15208;
CACHE_MIN = 2336;
CACHE_MAX = 6432;
ARENA_MIN = 3848;
SETTINGS_PAGE = ORIGIN(SETTINGS);

ENTRY(Reset_Handler)

TIC_OFFSET = 6912;
TIC_SIZE   = 1456;
STRIP_MAX  = 6400;
RC_SIZE    = 2336;
FLAT_SLOT  = 1024;
USB_RAM    = 4608;

SECTIONS
{
    .stack (NOLOAD) :
    {
        __stack_bottom = .;
        . += STACK_SIZE;
        __stack_top = .;
    } > RAM

    .text :
    {
        KEEP(*(.vectors))
        *(.text .text.*)
        *(.rodata .rodata.*)
        . = ALIGN(4);
    } > FLASH

    .data :
    {
        __data_start = .;
        *(SORT_BY_ALIGNMENT(.data*))
        . = ALIGN(4);
        __data_end = .;
    } > RAM AT > FLASH
    __data_load = LOADADDR(.data);

    .bss (NOLOAD) :
    {
        __bss_start = .;
        *(SORT_BY_ALIGNMENT(.bss*))
        *(COMMON)
        . = ALIGN(4);
        __bss_end = .;
    } > RAM

    /* R_ReplayWall, copied from flash at reset. It must stay under the frame. */
    .ramfunc :
    {
        . = ALIGN(4);
        __ramfunc_start = .;
        *(.ramfunc)
        . = ALIGN(4);
        __ramfunc_end = .;
    } > RAM AT > FLASH
    __ramfunc_load = LOADADDR(.ramfunc);
    __core_end = .;

    .dynram FRAME_BASE (NOLOAD) :
    {
        __frame_start = .;
        __dyn_start = .;
        *(.dynram .dynram.*)
        . = ALIGN(4);
        __dyn_free = .;
    } > RAM

    __image_end = __ramfunc_load + SIZEOF(.ramfunc);
    __settings_page = SETTINGS_PAGE;
    __ram_end = RAM_END;
    __frame_min = FRAME_MIN;
    __frame_max = FRAME_MAX;
    __core_size = __core_end - __data_start;
    dmc_tic = FRAME_BASE + TIC_OFFSET;
    usb_ram = FRAME_BASE + FRAME_MIN;

    /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.ARM.attributes) }
}

ASSERT(__stack_bottom == ORIGIN(RAM), "the stack must start at 0x20000000")
ASSERT(__stack_top == ORIGIN(RAM) + STACK_SIZE && STACK_SIZE >= 0x800, "stack")
ASSERT(FRAME_BASE == ORIGIN(RAM) + STACK_SIZE + CORE_SIZE, "frame region")
ASSERT(__data_start == __stack_top, "core follows the stack")
ASSERT(__core_end <= FRAME_BASE, "fixed core over CORE_SIZE")
ASSERT(FRAME_BASE % 16 == 0, "FRAME_BASE alignment")
ASSERT(__dyn_free == FRAME_BASE, "no static data in the frame region")
ASSERT(TIC_OFFSET >= STRIP_MAX, "tic scratch overlaps strips")
ASSERT(TIC_OFFSET + TIC_SIZE <= FRAME_MIN, "tic scratch past the frame")
ASSERT(dmc_tic % 4 == 0, "tic scratch alignment")
ASSERT(CACHE_MIN == RC_SIZE && CACHE_MAX >= RC_SIZE + 4 * FLAT_SLOT, "cache budget")
ASSERT(FRAME_BASE + FRAME_MAX + CACHE_MAX + ARENA_MIN <= __ram_end, "largest plan")
ASSERT(FRAME_BASE + FRAME_MIN + CACHE_MIN + ARENA_MIN <= __ram_end, "smallest plan")
ASSERT(RAM_END == ORIGIN(RAM) + 0xC000, "SRAM end")
ASSERT(__ram_end == RAM_END, "arena end")
ASSERT(usb_ram + USB_RAM <= RAM_END, "usb ram")
ASSERT(__image_end <= ORIGIN(SETTINGS), "image runs into the settings page")
