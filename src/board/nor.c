/* AT45DB081E as the engine's NOR. The chip stays in 264-byte pages.
   A linear address uses the first 256 bytes of each page. The Doom volume
   is a deflate image of a logical NOR; gameplay writes land in a copy-on-write
   tail so a save does not rewrite the compressed blocks. */
#include <string.h>

#include "board.h"
#include "crc32.h"
#include "hw.h"
#include "nor.h"
#include "inflate.h"
#include "platform.h"

/* 2048. Smaller was tried twice and both times the whole image had to give
   something up to fit the AT45: at 512 bytes 1389 of 6104 blocks could only
   be stored as placeholders, and the game came out flickering and broken
   wherever the profile had not walked. The block stays at what the data fits
   in losslessly. A flash page is 2048, so a page holds one entry. */
#define BLOCK 2048u
#define FPAGE 2048u
#define PHYS_SIZE 0x100000u
#define OV_MAX 48u

struct blob_hdr {
    char magic[8];
    uint32_t logical_size;
    uint32_t block;
    uint32_t nblocks;
    uint32_t index_phys;
    uint32_t payload_phys;
    uint32_t dir_phys;
    uint32_t dir_bytes;
    uint32_t ov_phys;
    uint32_t ov_slots;
    uint32_t slot_bytes;
    uint32_t crc;
};

_Static_assert(sizeof(struct blob_hdr) == 52, "blob header");

volatile struct nor_stats nor_stats;

static struct blob_hdr hdr;
static int blob_ok;
static int spi_ok;
static uint32_t jedec;
/* One decoded block is not enough: a column and a map record live in
   different blocks and evict each other on every read. */
/* Two slots leave room under the frame for R_ReplayWall in SRAM. */
#define NSLOT 2u
static uint32_t slot_id[NSLOT];
static uint16_t slot_age[NSLOT];
static uint8_t slot_mem[NSLOT][BLOCK];
static unsigned held;
static uint8_t comp[BLOCK];
#define cache (slot_mem[held])

static void flash_drop(void);

static void slots_drop(void)
{
    unsigned i;
    for (i = 0; i < NSLOT; i++) {
        slot_id[i] = 0xFFFFFFFFu;
        slot_age[i] = 0;
    }
    held = 0;
    flash_drop();
}

static void slot_touch(unsigned s)
{
    uint16_t a = 0;
    unsigned i;
    for (i = 0; i < NSLOT; i++)
        if (slot_age[i] > a)
            a = slot_age[i];
    slot_age[s] = (uint16_t)(a + 1u);
}

/* Decoded blocks in the internal flash above the image. The two RAM slots
   thrash, so a block that is not in this cache is inflated again on every
   miss (about 10 ms). The tag's low 16 bits are the block. The high 16
   bits count hits since the last report, so a full cache can drop a block
   that the current view does not read. Pages stay above the image and out
   of the settings page. */
#define FPAGE_MAX 56u
#define EPP (FPAGE / BLOCK)            /* cache entries per flash page */
#define FENT_MAX (FPAGE_MAX * EPP)
#define F_EMPTY 0xFFFFu
#define F_DEAD 0xFFFEu
static uint16_t ftag[FENT_MAX];
static uint16_t fent;
static uint32_t opened[2];             /* pages erased in this session */
static uint16_t seen[64];
static uint32_t fbase;
static uint32_t cnt_ram, cnt_flash, cnt_spi;
static uint32_t cyc_flash, cyc_spi, cyc_store, primed = 0xFFFFFFFFu;
/* cyc_spi used to cover both the raw partial reads and the whole compressed
   path including inflate, which made the two indistinguishable and sent an
   analysis of bytes per second badly astray. */
static uint32_t cyc_raw;
/* Where each block's payload starts, for the direct path. One entry was not
   enough: the renderer interleaves blocks, so almost every read changed the
   memo and paid three small SPI transactions to look the offset up again.
   Direct mapped by block, 32 entries, 192 bytes. off 0 means "compressed or
   overlay, let ensure() have it", 0xFFFFFFFF means "not looked up yet". */
#define RMAP 32u
static uint16_t rmap_blk[RMAP];
static uint32_t rmap_off[RMAP];
static uint32_t cnt_raw;
static uint32_t cyc_rd, cyc_inf, byt_rd, n_ovl, byt_req, cyc_nor, cyc_ram, cyc_look;
/* Never cleared by nor_view_report, so the renderer can take deltas of its own
   and say how much of a phase was waiting for data rather than drawing. */
uint32_t nor_cyc_total;
/* Totals the report never clears, for the spread measurement: a decompression
   costs about 3 ms, so a handful of them in one view is the difference between
   a smooth and a stuttering one. */
uint32_t nor_tot_miss, nor_tot_miss_cyc;

static uint8_t fn, farm, seen_i;
/* Set to 1 over SWD to log every block that has to be unpacked. That list goes
   into mkblob, which then stores exactly those blocks raw so they cost only an
   SPI read. Guessing from the compression ratio caught 15 percent of misses. */
volatile uint8_t nor_profile;  /* set to 1 over SWD to record the read set */

static void flash_drop(void)
{
    unsigned i;
    opened[0] = opened[1] = 0;
    for (i = 0; i < fent; i++)
        ftag[i] = F_EMPTY;
    for (i = 0; i < 64u; i++)
        seen[i] = 0xFFFFu;
    seen_i = 0;
}

static void flash_wait(void)
{
    while (FLASH_SR & 1u)
        iwdg_kick();
}

static void flash_unlock(void)
{
    if (FLASH_CR & (1u << 7)) {
        FLASH_KEYR = 0x45670123u;
        FLASH_KEYR = 0xCDEF89ABu;
    }
}

static int page_blank(uint32_t page)
{
    const uint32_t *p = (const uint32_t *)page;
    unsigned i;
    for (i = 0; i < FPAGE / 4u; i++)
        if (p[i] != 0xFFFFFFFFu)
            return 0;
    return 1;
}

static int flash_erase_page(uint32_t page)
{
    uint32_t pm;
    int rc;
    iwdg_kick();
    __asm volatile("mrs %0, primask\n cpsid i" : "=r"(pm)::"memory");
    FLASH_SR = 0x34u;
    flash_wait();
    FLASH_CR |= 1u << 1;
    FLASH_AR = page;
    FLASH_CR |= 1u << 6;
    flash_wait();
    FLASH_CR &= ~(1u << 1);
    rc = (FLASH_SR & 0x14u) ? -1 : 0;
    __asm volatile("msr primask, %0" ::"r"(pm) : "memory");
    return rc;
}

/* Programs one entry into already erased flash. The page carries several
   entries now, so erasing it for a later one would throw the earlier ones
   away; flash_store() erases a page once, on its first use in this session. */
static int flash_prog(uint32_t addr, const uint8_t *src)
{
    uint32_t i;
    flash_unlock();
    for (i = 0; i < BLOCK; i += 2u) {
        uint32_t pm;
        uint16_t h = (uint16_t)src[i] | ((uint16_t)src[i + 1u] << 8);
        int bad;
        iwdg_kick();
        __asm volatile("mrs %0, primask\n cpsid i" : "=r"(pm)::"memory");
        FLASH_SR = 0x34u;
        FLASH_CR |= 1u;
        REG16(addr + i) = h;
        while (FLASH_SR & 1u)
            ;
        FLASH_CR &= ~1u;
        bad = (FLASH_SR & 0x14u) || REG16(addr + i) != h;
        __asm volatile("msr primask, %0" ::"r"(pm) : "memory");
        if (bad) {
            FLASH_CR |= 1u << 7;
            return -1;
        }
    }
    FLASH_CR |= 1u << 7;
    return memcmp((const void *)addr, src, BLOCK) ? -1 : 0;
}

static uint32_t ent_addr(unsigned e)
{
    return fbase + (uint32_t)(e / EPP) * FPAGE + (uint32_t)(e % EPP) * BLOCK;
}

static int repeat_miss(uint32_t block)
{
    unsigned i;
    uint16_t b = (uint16_t)block;
    for (i = 0; i < 64u; i++)
        if (seen[i] == b)
            return 1;
    seen[seen_i++ & 63u] = b;
    return 0;
}

static int flash_find(uint32_t block)
{
    unsigned i;
    uint16_t b = (uint16_t)block;
    for (i = 0; i < fent; i++)
        if (ftag[i] == b)
            return (int)i;
    return -1;
}

/* Set while a block is pinned: it skips the "seen twice" rule, because a
   pinned block is chosen for what it is and not for how often it was read. */
static uint8_t flash_force;
/* Set once the pinning is done. Programming one entry takes about 54 ms --
   a visible jolt -- and with the read set stored raw there is almost nothing
   left worth caching: measured 0,09 decompressions a view. */
static uint8_t flash_shut;

static void flash_store(uint32_t block)
{
    unsigned i, e, pg;
    if (!farm || !fent || block >= F_DEAD)
        return;
    if (flash_find(block) >= 0)
        return;
    /* repeat_miss first, even when the cache is closed: the ring seen[] is the
       only window on the stream of misses that costs no RAM on the device, and
       it can be read over SWD while the game runs. With flash_shut on the left
       of the ||, repeat_miss never ran and the ring stayed empty -- in exactly
       the situation where it is wanted. The cost is 64 comparisons against a
       decompression of 2.2 ms. */
    if (!flash_force && (!repeat_miss(block) || flash_shut))
        return;
    e = fent;
    for (i = 0; i < fent; i++) {
        if (ftag[i] == F_EMPTY) {
            e = i;
            break;
        }
    }
    /* Full means the view still has to fetch what did not fit. Erasing a live
       entry to make room wears the flash and does not shrink that tail. */
    if (e == fent)
        return;
    pg = e / EPP;
    flash_unlock();
    if (!(opened[pg >> 5] & (1u << (pg & 31u)))) {
        uint32_t page = fbase + (uint32_t)pg * FPAGE;
        if (!page_blank(page) && flash_erase_page(page)) {
            FLASH_CR |= 1u << 7;
            return;
        }
        opened[pg >> 5] |= 1u << (pg & 31u);
    }
    FLASH_CR |= 1u << 7;
    if (flash_prog(ent_addr(e), cache))
        ftag[e] = F_DEAD;
    else
        ftag[e] = (uint16_t)block;
}

/* The pinned range, in physical blocks. A read inside it asks the internal
   flash before the raw path; outside it the raw path comes first, because a
   raw block can never be in that cache and flash_find walks every entry. */
static uint32_t pin_lo = 0xFFFFFFFFu, pin_hi;
uint32_t nor_pin_ms;

static const uint8_t *flash_page(uint32_t block)
{
    int e;
    if (!fent || block >= F_DEAD)
        return 0;
    /* Pinned blocks lie in order: nor_pin_range puts lo, lo+1, lo+2 ... into
       slots 0, 1, 2 ... so finding the slot is a subtraction instead of a loop
       over all 32 entries. That is not a micro-optimisation: a mapped access
       costs a measured 2.4 us in total and the loop was a good part of it,
       with several hundred such accesses in every tic. Checking ftag costs one
       comparison and catches every case where the assumption no longer
       holds. */
    if (block >= pin_lo && block < pin_hi) {
        e = (int)(block - pin_lo);
        if (e < (int)fent && ftag[e] == (uint16_t)block)
            return (const uint8_t *)ent_addr((unsigned)e);
    }
    e = flash_find(block);
    if (e < 0)
        return 0;
    return (const uint8_t *)ent_addr((unsigned)e);
}

static void flash_init(void)
{
    extern uint8_t __image_end;
    uint32_t base = ((uint32_t)&__image_end + (FPAGE - 1u)) & ~(FPAGE - 1u);
    uint32_t n;
    fn = 0;
    fent = 0;
    if (base >= BOARD_PAGE)
        return;
    n = (BOARD_PAGE - base) / FPAGE;
    if (n > FPAGE_MAX)
        n = FPAGE_MAX;
    fbase = base;
    fn = (uint8_t)n;
    fent = (uint16_t)(n * EPP);
    flash_drop();
    rtt_printf("flash cache %u x %u B at %08x\n", (unsigned)fent, (unsigned)BLOCK,
               (unsigned)fbase);
}

void nor_view_begin(void) { farm = 1; }

void nor_view_report(unsigned frame_ms, unsigned span_ms)
{
    unsigned div = board_hz() / 1000u;
    unsigned i, occ = 0;
    if (!div)
        div = 1u;
    for (i = 0; i < fent; i++)
        if (ftag[i] < F_DEAD)
            occ++;
    rtt_printf("frame %u ms ram %u flash %u spi %u  f %u s %u st %u c %u\n", frame_ms,
               (unsigned)cnt_ram, (unsigned)cnt_flash, (unsigned)cnt_spi,
               (unsigned)(cyc_flash / div), (unsigned)(cyc_spi / div),
               (unsigned)(cyc_store / div), occ);
    rtt_printf("    span %u ms nor %u | roh %u ms/%u/%u B | entpacken %u ms/%u (lesen %u inf %u) | fcache %u ms/%u | look %u\n",
               span_ms, (unsigned)(cyc_nor / div),
               (unsigned)(cyc_raw / div), (unsigned)cnt_raw, (unsigned)byt_rd,
               (unsigned)(cyc_spi / div), (unsigned)cnt_spi,
               (unsigned)(cyc_rd / div), (unsigned)(cyc_inf / div),
               (unsigned)(cyc_flash / div), (unsigned)cnt_flash,
               (unsigned)(cyc_look / div));
    cyc_rd = cyc_inf = byt_rd = n_ovl = byt_req = cyc_nor = cyc_ram = cyc_look = cnt_raw = 0;
    cnt_ram = cnt_flash = cnt_spi = 0;
    cyc_flash = cyc_spi = cyc_store = cyc_raw = 0;
}

struct mbox {
    volatile uint32_t magic;
    volatile uint32_t cmd;
    volatile uint32_t addr;
    volatile uint32_t len;
    volatile uint32_t status;
    uint8_t data[4000];
};

int board_blob_ok(void) { return blob_ok; }
uint32_t board_jedec(void) { return jedec; }
uint32_t board_blob_bytes(void) { return blob_ok ? hdr.logical_size : 0; }

static void cs(int level) { pin_set(GPIOB, 10u, level); }

static uint8_t xfer(uint8_t v)
{
    while ((SPI2_SR & 2u) == 0u)
        ;
    SPI2_DR = v;
    while ((SPI2_SR & 1u) == 0u)
        ;
    return (uint8_t)SPI2_DR;
}

/* Sending the five command bytes without waiting for RXNE was tried and is
   3 ms a view *slower*: the TXE-then-BSY-then-drain handshake it needs before
   the data phase costs more than the receive polls it saves. (Testing BSY
   alone is faster still and wrong -- the byte may sit in the holding register
   with BSY clear, the data then shifts by five and the engine faults.) */
static int at45_wait_ms(uint32_t limit)
{
    uint32_t t = plat_ms();
    for (;;) {
        uint8_t s;
        iwdg_kick();
        cs(0);
        xfer(0xD7);
        s = xfer(0xFF);
        cs(1);
        if (s & 0x80u)
            return 0;
        if (plat_ms() - t > limit)
            return -1;
    }
}

static int at45_wait(void) { return at45_wait_ms(100u); }

/* One byte in flight. A second queued byte loses its clock on this
   STM32F1: the last RXNE never arrives and the read sits here forever. */
static const uint8_t spi_pad = 0xFFu;

/* Receiving by hand costs about 87 cycles a byte; at 16 MHz the SPI itself
   only needs 32, so two thirds of the read was the polling loop. DMA moves
   the payload at the bus rate. Full duplex means something has to clock the
   bus, so channel 5 pushes the same pad byte out of flash with MINC off while
   channel 4 collects the answer.

   This is NOT the two-byte pipeline that deadlocked twice before: nothing is
   in flight by hand here, the peripheral drives both channels. The spin is
   bounded anyway, because SysTick keeps kicking the watchdog and a lost
   transfer would otherwise hang the device for good rather than reset it. */
static void spi_rx(uint8_t *p, uint32_t n)
{
    /* Was 32. The typical raw read is 20 bytes and so fell to the polling
       loop below, where every SPI2_SR poll is a read over the 32 MHz APB bus
       -- more expensive than the byte it waits for. Measured: 30 us a read of
       which only about 16 are the wire. DMA has a fixed setup of some fifteen
       register writes, so the threshold wants to sit where that setup is
       cheaper than polling the bytes, not at a round number. */
    if (n >= 8u) {
        uint32_t guard = 4000000u;
        while (SPI2_SR & 1u)            /* stale byte would shift everything */
            (void)SPI2_DR;
        DMA1_IFCR = DMA1_CGIF4 | DMA1_CGIF5;
        DMA1_CCR4 = 0;
        DMA1_CCR5 = 0;
        DMA1_CPAR4 = SPI2_DR_ADDR;
        DMA1_CMAR4 = (uint32_t)p;
        DMA1_CNDTR4 = n;
        DMA1_CCR4 = (1u << 7) | (2u << 12);          /* P->M, MINC, high prio */
        DMA1_CPAR5 = SPI2_DR_ADDR;
        DMA1_CMAR5 = (uint32_t)&spi_pad;
        DMA1_CNDTR5 = n;
        DMA1_CCR5 = (1u << 4) | (1u << 12);          /* M->P, no MINC */
        SPI2_CR2 |= 3u;                               /* RXDMAEN | TXDMAEN */
        DMA1_CCR4 |= 1u;                              /* receiver first */
        DMA1_CCR5 |= 1u;
        while (!(DMA1_ISR & DMA1_TCIF4) && --guard)
            ;
        DMA1_CCR5 = 0;
        DMA1_CCR4 = 0;
        SPI2_CR2 &= ~3u;
        DMA1_IFCR = DMA1_CGIF4 | DMA1_CGIF5;
        while ((SPI2_SR & (1u << 7)) && --guard)      /* BSY */
            ;
        while (SPI2_SR & 1u)
            (void)SPI2_DR;
        if (guard)
            return;
        nor_stats.errors++;                           /* fall through and retry by hand */
    }
    while (n--) {
        while ((SPI2_SR & 2u) == 0u)
            ;
        SPI2_DR = 0xFFu;
        while ((SPI2_SR & 1u) == 0u)
            ;
        *p++ = (uint8_t)SPI2_DR;
    }
}

/* Short reads send command and data in one DMA transfer. By hand the five
   command bytes cost 87 cycles each because every RXNE poll is a read over
   the 32 MHz APB bus; a record read is sixteen bytes, so that handshake was
   a third of the whole transaction. The answer to the command bytes lands in
   the same buffer and is dropped. 64 B covers every record and directory
   read; longer reads amortise the command over their payload anyway. */
#define SHORT_MAX 64u

static void spi_both(const uint8_t *tx, uint8_t *rx, uint32_t n)
{
    uint32_t guard = 4000000u;
    while (SPI2_SR & 1u)
        (void)SPI2_DR;
    DMA1_IFCR = DMA1_CGIF4 | DMA1_CGIF5;
    DMA1_CCR4 = 0;
    DMA1_CCR5 = 0;
    DMA1_CPAR4 = SPI2_DR_ADDR;
    DMA1_CMAR4 = (uint32_t)rx;
    DMA1_CNDTR4 = n;
    DMA1_CCR4 = (1u << 7) | (2u << 12);          /* P->M, MINC, high prio */
    DMA1_CPAR5 = SPI2_DR_ADDR;
    DMA1_CMAR5 = (uint32_t)tx;
    DMA1_CNDTR5 = n;
    DMA1_CCR5 = (1u << 4) | (1u << 7) | (1u << 12);  /* M->P, MINC */
    SPI2_CR2 |= 3u;
    DMA1_CCR4 |= 1u;
    DMA1_CCR5 |= 1u;
    while (!(DMA1_ISR & DMA1_TCIF4) && --guard)
        ;
    DMA1_CCR5 = 0;
    DMA1_CCR4 = 0;
    SPI2_CR2 &= ~3u;
    DMA1_IFCR = DMA1_CGIF4 | DMA1_CGIF5;
    while ((SPI2_SR & (1u << 7)) && --guard)
        ;
    while (SPI2_SR & 1u)
        (void)SPI2_DR;
    if (!guard)
        nor_stats.errors++;
}

static void at45_read(uint32_t phys, void *dst, uint32_t n)
{
    uint8_t *p = dst;
    while (n) {
        uint32_t off = phys & 255u;
        uint32_t k = 256u - off;
        uint32_t addr;
        if (k > n)
            k = n;
        addr = ((phys >> 8) << 9) | off;
        if (k <= SHORT_MAX) {
            /* On the stack: the fixed core has no room left, and what goes
               out on MOSI after the address is a don't care for 0x0B. */
            uint8_t tx[5u + SHORT_MAX], rx[5u + SHORT_MAX];
            tx[0] = 0x0Bu;
            tx[1] = (uint8_t)(addr >> 16);
            tx[2] = (uint8_t)(addr >> 8);
            tx[3] = (uint8_t)addr;
            tx[4] = 0xFFu;
            cs(0);
            spi_both(tx, rx, 5u + k);
            cs(1);
            memcpy(p, rx + 5, k);
            p += k;
            phys += k;
            n -= k;
            continue;
        }
        cs(0);
        xfer(0x0B);
        xfer((uint8_t)(addr >> 16));
        xfer((uint8_t)(addr >> 8));
        xfer((uint8_t)addr);
        xfer(0xB7);
        spi_rx(p, k);
        cs(1);
        p += k;
        phys += k;
        n -= k;
    }
}

static int at45_prog(uint32_t phys, const uint8_t *src, uint32_t n)
{
    uint32_t addr, i;
    if ((phys & 255u) || n == 0u || n > 256u)
        return -1;
    addr = (phys >> 8) << 9;
    cs(0);
    xfer(0x82);
    xfer((uint8_t)(addr >> 16));
    xfer((uint8_t)(addr >> 8));
    xfer((uint8_t)addr);
    for (i = 0; i < n; i++)
        xfer(src[i]);
    cs(1);
    return at45_wait();
}

/* Write a whole page raw: all 264 bytes, not only the 256 the blob uses. A
   dump of a stock device has content in the last eight bytes of a page as
   well -- in 4028 of 4096 pages -- and cannot be played back without this.
   The address is page<<9, which is the AT45's form with 264-byte pages. */
static int at45_prog_raw(uint32_t page, const uint8_t *src)
{
    uint32_t addr = page << 9, i;
    cs(0);
    xfer(0x82u);
    xfer((uint8_t)(addr >> 16));
    xfer((uint8_t)(addr >> 8));
    xfer((uint8_t)addr);
    for (i = 0; i < 264u; i++)
        xfer(src[i]);
    cs(1);
    return at45_wait();
}

/* The same for reading. 0x03 needs no dummy byte and runs on across page
   boundaries, so one access covers several pages. */
static void at45_read_raw(uint32_t page, uint8_t *dst, uint32_t n)
{
    uint32_t addr = page << 9, i;
    cs(0);
    xfer(0x03u);
    xfer((uint8_t)(addr >> 16));
    xfer((uint8_t)(addr >> 8));
    xfer((uint8_t)addr);
    for (i = 0; i < n; i++)
        dst[i] = xfer(0xFFu);
    cs(1);
}

static int at45_chip_erase(void)
{
    cs(0);
    xfer(0xC7);
    xfer(0x94);
    xfer(0x80);
    xfer(0x9A);
    cs(1);
    return at45_wait_ms(60000u);
}

static void rmap_drop(void)
{
    unsigned i;
    for (i = 0; i < RMAP; i++) {
        rmap_blk[i] = 0xFFFFu;
        rmap_off[i] = 0xFFFFFFFFu;
    }
}

static void blob_load(void)
{
    uint32_t reg;
    blob_ok = 0;
    slots_drop();
    rmap_drop();
    at45_read(0, &hdr, sizeof hdr);
    if (memcmp(hdr.magic, "CBDOOM01", 8))
        return;
    reg = crc32_final(crc32_update(CRC32_INIT, &hdr, 48u));
    if (reg != hdr.crc)
        return;
    if (hdr.block != BLOCK || !hdr.nblocks || hdr.nblocks > (PHYS_SIZE / BLOCK) * 8u || hdr.logical_size != hdr.nblocks * BLOCK)
        return;
    if (hdr.dir_bytes < hdr.nblocks * 2u || hdr.ov_slots == 0u || hdr.ov_slots > OV_MAX)
        return;
    if (hdr.slot_bytes != BLOCK || hdr.ov_phys + hdr.ov_slots * BLOCK > PHYS_SIZE)
        return;
    if (hdr.index_phys >= hdr.ov_phys || hdr.dir_phys >= hdr.ov_phys)
        return;
    blob_ok = 1;
}

static int ensure(uint32_t block)
{
    unsigned i, s;
    uint16_t slot = 0;
    uint16_t oldest;
    for (i = 0; i < NSLOT; i++) {
        if (slot_id[i] == block) {
            held = i;
            slot_touch(i);
            return 0;
        }
    }
    if (!blob_ok || block >= hdr.nblocks)
        return -1;
    s = 0;
    oldest = slot_age[0];
    for (i = 1; i < NSLOT; i++) {
        if (slot_age[i] < oldest) {
            oldest = slot_age[i];
            s = i;
        }
    }
    held = s;
    slot_id[s] = 0xFFFFFFFFu;
    {
        uint32_t tr = plat_cycles();
        at45_read(hdr.dir_phys + block * 2u, &slot, 2u);
        cyc_rd += plat_cycles() - tr;
        byt_rd += 2u;
    }
    if (slot >= 1u && slot <= hdr.ov_slots) {
        uint32_t tr = plat_cycles();
        n_ovl++;
        at45_read(hdr.ov_phys + (uint32_t)(slot - 1u) * BLOCK, cache, BLOCK);
        cyc_rd += plat_cycles() - tr;
        byt_rd += BLOCK;
    } else {
        uint32_t off = 0;
        uint16_t clen = 0;
        unsigned long dlen = BLOCK, slen;
        uint32_t tr = plat_cycles();
        at45_read(hdr.index_phys + block * 4u, &off, 4u);
        at45_read(off, &clen, 2u);
        cyc_rd += plat_cycles() - tr;
        byt_rd += 6u;
        if (clen == 0u) {
            at45_read(off + 2u, cache, BLOCK);
        } else {
            int rc;
            if (clen > sizeof comp) {
                nor_stats.errors++;
                return -1;
            }
            tr = plat_cycles();
            at45_read(off + 2u, comp, clen);
            cyc_rd += plat_cycles() - tr;
            byt_rd += clen;
            slen = clen;
            tr = plat_cycles();
            rc = inflate_raw(cache, BLOCK, comp, clen, 1);
            cyc_inf += plat_cycles() - tr;
            dlen = rc ? 0u : BLOCK;
            if (rc || dlen != BLOCK) {
                nor_stats.errors++;
                memset(cache, 0xFF, BLOCK);
                return -1;
            }
        }
    }
    slot_id[s] = block;
    slot_touch(s);
    if (nor_profile)
        rtt_printf("m%u\n", (unsigned)block);
    {
        uint32_t ts = plat_cycles();
        flash_store(block);
        cyc_store += plat_cycles() - ts;
    }
    return 0;
}

static int dir_put(uint32_t block, uint16_t slot)
{
    uint32_t a = hdr.dir_phys + block * 2u;
    uint32_t base = a & ~255u;
    uint32_t o = a - base;
    at45_read(base, comp, 256u);
    comp[o] = (uint8_t)slot;
    comp[o + 1u] = (uint8_t)(slot >> 8);
    slots_drop();
    return at45_prog(base, comp, 256u);
}

static int find_slot(uint32_t block, uint16_t *out)
{
    uint8_t used[OV_MAX];
    uint32_t b;
    uint16_t have = 0;
    memset(used, 0, sizeof used);
    at45_read(hdr.dir_phys + block * 2u, &have, 2u);
    if (have >= 1u && have <= hdr.ov_slots) {
        *out = have;
        return 0;
    }
    for (b = 0; b < hdr.nblocks; b++) {
        uint16_t s = 0;
        at45_read(hdr.dir_phys + b * 2u, &s, 2u);
        if (s >= 1u && s <= hdr.ov_slots)
            used[s - 1u] = 1u;
    }
    for (b = 0; b < hdr.ov_slots; b++) {
        if (!used[b]) {
            *out = (uint16_t)(b + 1u);
            return 0;
        }
    }
    return -1;
}

static int store_block(uint32_t block)
{
    uint16_t slot = 0;
    uint32_t i;
    if (find_slot(block, &slot))
        return -1;
    for (i = 0; i < BLOCK; i += 256u) {
        if (at45_prog(hdr.ov_phys + (uint32_t)(slot - 1u) * BLOCK + i, cache + i, 256u))
            return -1;
    }
    return dir_put(block, slot);
}


/* Is this block stored raw, and where? Three small reads the first time a
   block is touched, then remembered -- consecutive reads walk one block. */
static uint32_t raw_off;

static int raw_lookup(uint32_t block)
{
    unsigned e = (unsigned)(block % RMAP);
    uint16_t slot = 0, clen = 0;
    uint32_t off = 0;
    if (rmap_blk[e] == (uint16_t)block && rmap_off[e] != 0xFFFFFFFFu) {
        raw_off = rmap_off[e];
        return raw_off != 0u;
    }
    rmap_blk[e] = (uint16_t)block;
    rmap_off[e] = 0;
    raw_off = 0;
    if (!blob_ok || block >= hdr.nblocks)
        return 0;
    at45_read(hdr.dir_phys + block * 2u, &slot, 2u);
    if (slot >= 1u && slot <= hdr.ov_slots)
        return 0;                       /* overlay: ensure() handles it */
    at45_read(hdr.index_phys + block * 4u, &off, 4u);
    at45_read(off, &clen, 2u);
    if (clen != 0u)
        return 0;                       /* compressed, ensure() handles it */
    rmap_off[e] = off + 2u;
    raw_off = off + 2u;
    return 1;
}

void nor_pin_range(uint32_t phys_lo, uint32_t phys_hi)
{
    uint32_t b, lo = phys_lo / BLOCK, hi = (phys_hi + BLOCK - 1u) / BLOCK;
    uint32_t t0 = plat_ms();
    if (!blob_ok || !fent)
        return;
    pin_lo = lo;
    pin_hi = hi;
    flash_force = 1;
    for (b = lo; b < hi && b < hdr.nblocks; b++) {
        if (flash_find(b) >= 0)
            continue;
        if (ensure(b))
            break;
        /* ensure() stores it already; held is the slot it filled */
    }
    flash_force = 0;
    flash_shut = 1;
    /* Report only as far as what really fitted. When a map does not fit the
       internal cache entirely, every block above that used to cost twice: a
       search over all slots that never finds anything, and then the raw way
       over SPI regardless. */
    while (pin_hi > pin_lo && flash_find(pin_hi - 1u) < 0)
        pin_hi--;
    nor_pin_ms = plat_ms() - t0;
    rtt_printf("pin %u..%u von %u..%u in %u ms\n", (unsigned)pin_lo, (unsigned)pin_hi,
               (unsigned)lo, (unsigned)hi, (unsigned)nor_pin_ms);
}

void nor_read(uint32_t phys, void *dst, uint32_t n)
{
    uint32_t t_nor = plat_cycles();
    uint8_t *p = dst;
    nor_stats.sync++;
    nor_stats.bytes += n;
    if (!blob_ok) {
        memset(dst, 0xFF, n);
        return;
    }
    while (n) {
        uint32_t block, off, k;
        if (phys >= hdr.logical_size) {
            memset(p, 0xFF, n);
            return;
        }
        block = phys / BLOCK;
        off = phys % BLOCK;
        k = BLOCK - off;
        if (k > n)
            k = n;
        byt_req += k;
        {
            unsigned i, hit = 0;
            const uint8_t *fp;
            uint32_t t0;
            for (i = 0; i < NSLOT; i++)
                if (slot_id[i] == block)
                    hit = 1;
            if (hit) {
                t0 = plat_cycles();
                if (ensure(block)) {
                    memset(p, 0xFF, n);
                    return;
                }
                cnt_ram++;
                memcpy(p, cache + off, k);
                primed = block;
                cyc_ram += plat_cycles() - t0;
            } else if (block >= pin_lo && block < pin_hi
                       && (t0 = plat_cycles(), fp = flash_page(block)) != 0) {
                cyc_look += plat_cycles() - t0;
                t0 = plat_cycles();
                cnt_flash++;
                memcpy(p, fp + off, k);
                cyc_flash += plat_cycles() - t0;
            } else if (raw_lookup(block)) {
                /* The raw test comes before the flash cache now. A raw block
                   can never be in that cache: only ensure() fills a RAM slot
                   that flash_store then programs, and the dispatch never
                   reaches ensure() for a raw block. flash_find walks all 47
                   entries, so asking it first cost every raw read a full scan
                   -- and raw reads are three quarters of them.
                   Stored uncompressed: read exactly the bytes asked for and
                   leave the RAM slots alone. Pulling the whole 2 KiB in was
                   64 percent of all time, and only 42 percent of it was ever
                   used -- two slots cannot hold a working set this size, so
                   the same block was fetched again and again for a few bytes.
                   No inflate means no reason to have the whole block. */
                t0 = plat_cycles();
                at45_read(raw_off + off, p, k);
                cnt_raw++;
                byt_rd += k;
                cyc_raw += plat_cycles() - t0;
            } else if ((t0 = plat_cycles(), fp = flash_page(block)) != 0) {
                cyc_look += plat_cycles() - t0;
                t0 = plat_cycles();
                cnt_flash++;
                /* The old code promoted a twice-read block into a RAM slot by
                   copying all 2 KiB. Flash is memory mapped, so the copy only
                   moved the read; measured at 16 percent of everything. */
                memcpy(p, fp + off, k);
                cyc_flash += plat_cycles() - t0;
            } else {
                t0 = plat_cycles();
                if (ensure(block)) {
                    cyc_spi += plat_cycles() - t0;
                    memset(p, 0xFF, n);
                    return;
                }
                cnt_spi++;
                nor_tot_miss++;
                nor_tot_miss_cyc += plat_cycles() - t0;
                primed = block;
                memcpy(p, cache + off, k);
                cyc_spi += plat_cycles() - t0;
            }
        }
        p += k;
        phys += k;
        n -= k;
    }
    {
        uint32_t d = plat_cycles() - t_nor;
        cyc_nor += d;
        nor_cyc_total += d;
    }
}

int nor_read_async(uint32_t phys, void *dst, uint32_t n, int prio)
{
    (void)prio;
    nor_read(phys, dst, n);
    nor_stats.async++;
    nor_stats.async_chunks++;
    return 1;
}

bool nor_done(int ticket)
{
    (void)ticket;
    return true;
}
void nor_wait(int ticket) { (void)ticket; }
void nor_wait_all(void) {}

int nor_col_start(uint32_t phys, void *dst, uint32_t n)
{
    if (!n || n > 256u)
        return -1;
    nor_read(phys, dst, n);
    return 0;
}

void nor_col_wait(void) {}

uint8_t nor_status(uint8_t cmd)
{
    (void)cmd;
    return 0;
}

uint32_t nor_jedec(void) { return jedec; }

int nor_erase(uint32_t phys, unsigned cmd)
{
    uint32_t len = cmd == NOR_ERASE_64K ? 65536u : 4096u;
    uint32_t end;
    if (!blob_ok)
        return -1;
    phys &= ~(len - 1u);
    end = phys + len;
    while (phys < end) {
        uint32_t block = phys / BLOCK;
        uint32_t i;
        int blank = 1;
        if (block >= hdr.nblocks)
            return 0;
        if (ensure(block))
            return -1;
        for (i = 0; i < BLOCK; i++) {
            if (cache[i] != 0xFFu) {
                blank = 0;
                break;
            }
        }
        if (!blank) {
            memset(cache, 0xFF, BLOCK);
            if (store_block(block))
                return -1;
        }
        phys += BLOCK;
    }
    return 0;
}

int nor_program(uint32_t phys, const void *src, uint32_t n)
{
    const uint8_t *p = src;
    if (!blob_ok || !n)
        return n ? -1 : 0;
    while (n) {
        uint32_t block = phys / BLOCK;
        uint32_t off = phys % BLOCK;
        uint32_t k = BLOCK - off;
        if (block >= hdr.nblocks)
            return -1;
        if (k > n)
            k = n;
        if (ensure(block))
            return -1;
        if (memcmp(cache + off, p, k)) {
            memcpy(cache + off, p, k);
            if (store_block(block))
                return -1;
        }
        p += k;
        phys += k;
        n -= k;
    }
    return 0;
}

void nor_recover(void)
{
    cs(1);
    slots_drop();
}

int nor_read16(uint32_t phys, void *dst, uint32_t n)
{
    nor_read(phys, dst, n);
    return 0;
}

static void spi_init(void)
{
    RCC_AHBENR |= 1u << 0;      /* DMA1, for spi_rx */
    RCC_APB1ENR |= 1u << 14;
    RCC_APB2ENR |= 1u << 3;
    pin_cfg(GPIOB, 13u, PIN_AF_50);
    pin_cfg(GPIOB, 14u, PIN_AF_50);
    pin_cfg(GPIOB, 15u, PIN_AF_50);
    pin_cfg(GPIOB, 10u, PIN_PP_50);
    pin_cfg(GPIOB, 11u, PIN_PP_50);
    pin_cfg(GPIOB, 12u, PIN_PP_50);
    pin_set(GPIOB, 11u, 1);
    pin_set(GPIOB, 12u, 1);
    cs(1);
    /* mode 3, master, software NSS, PCLK/8 until the probe below. */
    SPI2_CR1 = (1u << 0) | (1u << 1) | (1u << 2) | (2u << 3) | (1u << 6) | (1u << 8) | (1u << 9);
}

/* br is SPI_CR1 BR[2:0]: 0 = PCLK/2, 2 = PCLK/8. SPE must be off to change it. */
static void spi_set_br(unsigned br)
{
    SPI2_CR1 &= ~(1u << 6);
    SPI2_CR1 = (1u << 0) | (1u << 1) | (1u << 2) | ((br & 7u) << 3) | (1u << 6)
             | (1u << 8) | (1u << 9);
}

static uint32_t jedec_read(void)
{
    uint8_t a, b, c;
    cs(0);
    xfer(0x9Fu);
    a = xfer(0x00);
    b = xfer(0x00);
    c = xfer(0x00);
    cs(1);
    return ((uint32_t)a << 16) | ((uint32_t)b << 8) | c;
}

void at45_sleep(void)
{
    if (!spi_ok)
        return;
    cs(0);
    xfer(0xB9);
    cs(1);
}

int nor_init(void)
{
    uint8_t a, b, c;
    spi_init();
    spi_ok = 1;
    cs(0);
    xfer(0xAB);
    cs(1);
    plat_delay_ms(1);
    if (at45_wait()) {
        rtt_puts("at45 busy\n");
    }
    cs(0);
    xfer(0x9F);
    a = xfer(0);
    b = xfer(0);
    c = xfer(0);
    cs(1);
    jedec = ((uint32_t)a << 16) | ((uint32_t)b << 8) | c;
    rtt_printf("at45 %06x\n", (unsigned)jedec);
    if (jedec == 0u || jedec == 0xFFFFFFu)
        return -1;
    {
        static const unsigned brs[] = {0u, 1u, 2u};
        unsigned i;
        for (i = 0; i < 3u; i++) {
            spi_set_br(brs[i]);
            if (jedec_read() == jedec) {
                rtt_printf("spi br %u\n", brs[i]);
                break;
            }
        }
    }
    blob_load();
    flash_init();
    rtt_printf("blob %s %u\n", blob_ok ? "ok" : "none", (unsigned)(blob_ok ? hdr.logical_size : 0));
    return 0;
}

void board_mbox_init(void)
{
    struct mbox *m = (struct mbox *)MBOX_ADDR;
    memset(m, 0, sizeof *m);
    m->magic = 0xC0DE0001u;
}

static int mbox_write(uint32_t addr, const uint8_t *src, uint32_t n)
{
    while (n) {
        uint32_t off = addr & 255u;
        uint32_t k = 256u - off;
        uint8_t page[256];
        if (addr + k > PHYS_SIZE)
            return -1;
        if (k > n)
            k = n;
        if (k != 256u || off)
            at45_read(addr & ~255u, page, 256u);
        memcpy(page + off, src, k);
        if (at45_prog(addr & ~255u, page, 256u))
            return -1;
        src += k;
        addr += k;
        n -= k;
    }
    slots_drop();
    return 0;
}

int board_mbox_poll(void)
{
    struct mbox *m = (struct mbox *)MBOX_ADDR;
    uint32_t cmd, addr, len;
    int rc;
    if (m->magic != 0xC0DE0001u || m->cmd == 0u || m->status == 1u)
        return 0;
    cmd = m->cmd;
    addr = m->addr;
    len = m->len;
    m->status = 1u;
    __asm volatile("dsb");
    rc = 0;
    if (cmd == 1u) {
        if (len > sizeof m->data)
            rc = -1;
        else
            rc = mbox_write(addr, m->data, len);
    } else if (cmd == 3u) {
        rc = at45_chip_erase();
        slots_drop();
        blob_ok = 0;
    } else if (cmd == 4u) {
        if (len > sizeof m->data)
            rc = -1;
        else
            at45_read(addr, m->data, len);
    } else if (cmd == 2u) {
        blob_load();
        rc = blob_ok ? 0 : -1;
    } else if (cmd == 5u || cmd == 6u) {
        /* Raw pages: addr is the page number, len the byte count, a multiple
           of 264. That is what lets a dump be played back and checked byte
           for byte. */
        uint32_t np = len / 264u, i;
        if (len == 0u || len % 264u || len > sizeof m->data || addr + np > 4096u) {
            rc = -1;
        } else if (cmd == 6u) {
            at45_read_raw(addr, m->data, len);
        } else {
            for (i = 0; i < np && !rc; i++)
                rc = at45_prog_raw(addr + i, m->data + i * 264u);
            slots_drop();
            blob_ok = 0;
        }
    } else {
        rc = -1;
    }
    m->cmd = 0u;
    m->status = rc ? 3u : 2u;
    __asm volatile("dsb");
    return cmd == 2u && blob_ok;
}

/* Times the decoder on its own: the compressed bytes are fetched once, then
   decoded n times out of RAM, so no SPI and no flash programming sit in the
   loop. Call it before the engine starts -- it clobbers comp and slot 0. */
unsigned nor_inflate_bench(uint32_t block, unsigned n, int tables)
{
    uint16_t slot = 0, clen = 0;
    uint32_t off = 0, t;
    unsigned i;
    if (!blob_ok || block >= hdr.nblocks)
        return 0;
    at45_read(hdr.dir_phys + block * 2u, &slot, 2u);
    if (slot >= 1u && slot <= hdr.ov_slots)
        return 0;                       /* this one is stored raw */
    at45_read(hdr.index_phys + block * 4u, &off, 4u);
    at45_read(off, &clen, 2u);
    if (!clen || clen > sizeof comp)
        return 0;
    at45_read(off + 2u, comp, clen);
    t = plat_ms();
    for (i = 0; i < n; i++)
        inflate_raw(slot_mem[0], BLOCK, comp, clen, tables);
    t = plat_ms() - t;
    slot_id[0] = 0xFFFFFFFFu;           /* slot 0 now holds bench output */
    return t;
}

/* Times the AT45 path on its own: n reads of the same span, no decoding.
   Together with nor_inflate_bench this splits a cache miss into its two
   halves, which is how the real bottleneck was found -- it was assumed to be
   the decoder and it is not. */
unsigned nor_spi_bench(uint32_t block, unsigned n, uint32_t bytes)
{
    uint32_t off = 0, t;
    unsigned i;
    if (!blob_ok || block >= hdr.nblocks || bytes > sizeof comp)
        return 0;
    at45_read(hdr.index_phys + block * 4u, &off, 4u);
    t = plat_ms();
    for (i = 0; i < n; i++)
        at45_read(off + 2u, comp, bytes);
    return plat_ms() - t;
}

/* The whole miss path over n different blocks: directory, index, payload and
   decode, exactly what ensure() does on a cache miss. Safe to call at boot
   because farm is still 0 there, so flash_store() returns without programming
   anything. Benching a single block was misleading -- block sizes vary from
   17 to 1965 bytes and the decode time goes with them. */
unsigned nor_miss_bench(uint32_t first, unsigned n)
{
    uint32_t t;
    unsigned i;
    if (!blob_ok || first + n > hdr.nblocks)
        return 0;
    t = plat_ms();
    for (i = 0; i < n; i++) {
        unsigned k;
        for (k = 0; k < NSLOT; k++)
            slot_id[k] = 0xFFFFFFFFu;
        ensure(first + i);
    }
    t = plat_ms() - t;
    for (i = 0; i < NSLOT; i++)
        slot_id[i] = 0xFFFFFFFFu;
    return t;
}
