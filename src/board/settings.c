/* Settings in the last 2 KB flash page (0x0803F800). The engine calls this
   once img_verify has stamped the image, so the next boot does not walk the
   compressed blob again. */
#include <string.h>

#include "crc32.h"
#include "hw.h"
#include "platform.h"

#define SET_MAGIC 0x43424453u /* 'CBDS' */
#define BRD_MAGIC 0x44524243u /* 'CBRD' */

struct set_page {
    uint32_t magic;
    uint16_t version;
    uint16_t size;
    uint32_t crc;
    uint8_t data[SETTINGS_MAX];
};

_Static_assert(sizeof(struct set_page) <= 0x800u, "settings page");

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

static int flash_erase(uint32_t page)
{
    flash_wait();
    FLASH_CR |= 1u << 1;
    FLASH_AR = page;
    FLASH_CR |= 1u << 6;
    flash_wait();
    FLASH_CR &= ~(1u << 1);
    return (FLASH_SR & (1u << 2)) ? -1 : 0;
}

static int flash_half(uint32_t addr, uint16_t v)
{
    flash_wait();
    FLASH_CR |= 1u;
    REG16(addr) = v;
    flash_wait();
    FLASH_CR &= ~1u;
    if (FLASH_SR & (1u << 2))
        return -1;
    return REG16(addr) == v ? 0 : -1;
}

/* Both pages have the same layout; only the address and the magic differ. */
static int page_load(uint32_t addr, uint32_t magic, void *dst, uint32_t size, uint16_t version)
{
    const struct set_page *p = (const struct set_page *)addr;
    uint32_t reg;
    if (size > SETTINGS_MAX || !dst)
        return -1;
    if (p->magic != magic || p->version != version || p->size != size)
        return -1;
    reg = crc32_update(CRC32_INIT, &p->version, 4u);
    reg = crc32_update(reg, p->data, size);
    if (crc32_final(reg) != p->crc)
        return -1;
    memcpy(dst, p->data, size);
    return 0;
}

static int page_save(uint32_t addr, uint32_t magic, const void *src, uint32_t size,
                     uint16_t version)
{
    struct set_page page;
    const uint8_t *raw;
    uint32_t i, primask;
    int rc = 0;
    if (size > SETTINGS_MAX || !src)
        return -1;
    memset(&page, 0xFF, sizeof page);
    page.magic = magic;
    page.version = version;
    page.size = (uint16_t)size;
    memcpy(page.data, src, size);
    page.crc = crc32_final(crc32_update(crc32_update(CRC32_INIT, &page.version, 4u),
                                        page.data, size));
    raw = (const uint8_t *)&page;
    __asm volatile("mrs %0, primask\n cpsid i" : "=r"(primask)::"memory");
    flash_unlock();
    if (flash_erase(addr))
        rc = -1;
    for (i = 0; rc == 0 && i < sizeof page; i += 2u) {
        uint16_t h = (uint16_t)(raw[i] | (raw[i + 1u] << 8));
        if (flash_half(addr + i, h))
            rc = -1;
    }
    FLASH_CR |= 1u << 7;
    __asm volatile("msr primask, %0" ::"r"(primask) : "memory");
    return rc;
}

int settings_load(void *dst, uint32_t size, uint16_t version)
{
    return page_load(SETTINGS_PAGE, SET_MAGIC, dst, size, version);
}

int settings_save(const void *src, uint32_t size, uint16_t version)
{
    return page_save(SETTINGS_PAGE, SET_MAGIC, src, size, version);
}

/* The board page: touch calibration and what follows it. Its own page and
   its own magic, so that saving the Doom settings and saving the board
   settings cannot erase each other. */
int board_set_load(void *dst, uint32_t size, uint16_t version)
{
    return page_load(BOARD_PAGE, BRD_MAGIC, dst, size, version);
}

int board_set_save(const void *src, uint32_t size, uint16_t version)
{
    return page_save(BOARD_PAGE, BRD_MAGIC, src, size, version);
}
