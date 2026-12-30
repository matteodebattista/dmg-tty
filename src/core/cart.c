#include "core/cart.h"

#include <stdlib.h>
#include <string.h>

#define HDR_TITLE 0x134
#define HDR_TYPE 0x147
#define HDR_ROM_SIZE 0x148
#define HDR_RAM_SIZE 0x149
#define HDR_CHECKSUM 0x14D
#define HDR_END 0x150

/* --------------------------------------------- mapper: none (ROM [+RAM]) */

static uint8_t rom_read_rom(const gb_cart *c, uint16_t addr)
{
    return c->rom[addr];
}

static void rom_write_rom(gb_cart *c, uint16_t addr, uint8_t value)
{
    (void)c; (void)addr; (void)value;
}

static uint8_t rom_read_ram(const gb_cart *c, uint16_t addr)
{
    return c->ram ? c->ram[(addr - 0xA000u) % c->ram_size] : 0xFF;
}

static void rom_write_ram(gb_cart *c, uint16_t addr, uint8_t value)
{
    if (c->ram) {
        c->ram[(addr - 0xA000u) % c->ram_size] = value;
        c->save_dirty = true;
    }
}

const gb_cart_ops gb_cart_ops_rom = {
    "ROM", rom_read_rom, rom_write_rom, rom_read_ram, rom_write_ram, NULL
};

/* ------------------------------------------------------------- loading */

static size_t ram_size_from_header(uint8_t code)
{
    switch (code) {
    case 0x02: return 8u * 1024;
    case 0x03: return 32u * 1024;
    case 0x04: return 128u * 1024;
    case 0x05: return 64u * 1024;
    default: return 0;
    }
}

gb_cart_status gb_cart_init(gb_cart *c, const uint8_t *data, size_t size)
{
    uint8_t checksum = 0;
    bool has_ram;
    size_t i;

    memset(c, 0, sizeof *c);
    if (size < HDR_END)
        return GB_CART_ERR_TOO_SMALL;
    if (data[HDR_ROM_SIZE] > 0x08)
        return GB_CART_ERR_BAD_HEADER;

    c->type = data[HDR_TYPE];
    switch (c->type) {
    case 0x00: case 0x08: case 0x09:
        c->ops = &gb_cart_ops_rom;
        break;
    case 0x01: case 0x02: case 0x03:
        c->ops = &gb_cart_ops_mbc1;
        c->m.mbc1.bank_lo = 1;
        break;
    case 0x0F: case 0x10: case 0x11: case 0x12: case 0x13:
        c->ops = &gb_cart_ops_mbc3;
        c->m.mbc3.rom_bank = 1;
        c->m.mbc3.has_rtc = c->type == 0x0F || c->type == 0x10;
        break;
    case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E:
        c->ops = &gb_cart_ops_mbc5;
        c->m.mbc5.rom_bank = 1;
        break;
    default:
        return GB_CART_ERR_UNSUPPORTED_MAPPER;
    }
    has_ram = c->type == 0x02 || c->type == 0x03 || c->type == 0x08 || c->type == 0x09 ||
              c->type == 0x10 || c->type == 0x12 || c->type == 0x13 || c->type == 0x1A ||
              c->type == 0x1B || c->type == 0x1D || c->type == 0x1E;
    c->has_battery = c->type == 0x03 || c->type == 0x09 || c->type == 0x0F || c->type == 0x10 ||
                     c->type == 0x13 || c->type == 0x1B || c->type == 0x1E;

    /*
     * Trust the header for the bank count (always a power of two) but never
     * allocate less than the file: mappers index with `% rom_banks`.
     */
    c->rom_banks = 2u << data[HDR_ROM_SIZE];
    while ((size_t)c->rom_banks * 0x4000 < size)
        c->rom_banks *= 2;
    c->rom_size = (size_t)c->rom_banks * 0x4000;
    c->rom = malloc(c->rom_size);
    if (!c->rom)
        return GB_CART_ERR_NO_MEMORY;
    memset(c->rom, 0xFF, c->rom_size);
    memcpy(c->rom, data, size);

    /*
     * Some ROMs (Blargg's among them) declare a "+RAM" cartridge type but
     * leave the RAM size byte at 0. Give those one 8 KiB bank.
     */
    c->ram_size = ram_size_from_header(data[HDR_RAM_SIZE]);
    if (c->ram_size == 0 && has_ram)
        c->ram_size = 8u * 1024;
    if (c->ram_size) {
        c->ram = calloc(1, c->ram_size);
        if (!c->ram) {
            gb_cart_free(c);
            return GB_CART_ERR_NO_MEMORY;
        }
    }

    for (i = 0; i < 16 && data[HDR_TITLE + i] >= 0x20 && data[HDR_TITLE + i] < 0x7F; i++)
        c->title[i] = (char)data[HDR_TITLE + i];

    for (i = HDR_TITLE; i < HDR_CHECKSUM; i++)
        checksum = (uint8_t)(checksum - data[i] - 1);
    c->header_checksum_ok = checksum == data[HDR_CHECKSUM];

    return GB_CART_OK;
}

void gb_cart_free(gb_cart *c)
{
    free(c->rom);
    free(c->ram);
    memset(c, 0, sizeof *c);
}

/* ---------------------------------------------------------- battery save */

#define RTC_BLOCK_SIZE 48u

void gb_cart_mbc3_advance(gb_cart *c, uint64_t seconds); /* mbc3.c */

static bool cart_has_rtc(const gb_cart *c)
{
    return c->ops == &gb_cart_ops_mbc3 && c->m.mbc3.has_rtc;
}

static void put_le(uint8_t *p, uint64_t v, unsigned bytes)
{
    unsigned i;
    for (i = 0; i < bytes; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

static uint64_t get_le(const uint8_t *p, unsigned bytes)
{
    uint64_t v = 0;
    unsigned i;
    for (i = 0; i < bytes; i++)
        v |= (uint64_t)p[i] << (8 * i);
    return v;
}

size_t gb_cart_save_size(const gb_cart *c)
{
    if (!c->has_battery)
        return 0;
    return c->ram_size + (cart_has_rtc(c) ? RTC_BLOCK_SIZE : 0);
}

size_t gb_cart_save_export(gb_cart *c, uint8_t *buf, size_t cap, uint64_t unix_time)
{
    const size_t size = gb_cart_save_size(c);

    if (size == 0 || cap < size)
        return 0;
    if (c->ram_size)
        memcpy(buf, c->ram, c->ram_size);
    if (cart_has_rtc(c)) {
        uint8_t *p = buf + c->ram_size;
        unsigned i;
        for (i = 0; i < 5; i++) {
            put_le(p + 4 * i, c->m.mbc3.rtc[i], 4);
            put_le(p + 20 + 4 * i, c->m.mbc3.latched[i], 4);
        }
        put_le(p + 40, unix_time, 8);
    }
    c->save_dirty = false;
    return size;
}

bool gb_cart_save_import(gb_cart *c, const uint8_t *buf, size_t len, uint64_t unix_time)
{
    if (!c->has_battery)
        return false;
    /* Lenient on size: a short file fills what it can, extra bytes are ignored. */
    if (c->ram_size)
        memcpy(c->ram, buf, len < c->ram_size ? len : c->ram_size);

    /* The clock block is optional; some emulators write a 32-bit timestamp. */
    if (cart_has_rtc(c) && len >= c->ram_size + RTC_BLOCK_SIZE - 4) {
        const uint8_t *p = buf + c->ram_size;
        const bool wide = len >= c->ram_size + RTC_BLOCK_SIZE;
        const uint64_t saved_at = get_le(p + 40, wide ? 8 : 4);
        unsigned i;

        for (i = 0; i < 5; i++) {
            c->m.mbc3.rtc[i] = (uint8_t)get_le(p + 4 * i, 4);
            c->m.mbc3.latched[i] = (uint8_t)get_le(p + 20 + 4 * i, 4);
        }
        c->m.mbc3.subsecond = 0;
        if (unix_time > saved_at)
            gb_cart_mbc3_advance(c, unix_time - saved_at);
    }
    c->save_dirty = false;
    return true;
}

const char *gb_cart_strerror(gb_cart_status status)
{
    switch (status) {
    case GB_CART_OK: return "ok";
    case GB_CART_ERR_TOO_SMALL: return "file too small to hold a cartridge header";
    case GB_CART_ERR_BAD_HEADER: return "invalid cartridge header";
    case GB_CART_ERR_UNSUPPORTED_MAPPER: return "unsupported mapper (supported: ROM, MBC1, MBC3, MBC5)";
    case GB_CART_ERR_NO_MEMORY: return "out of memory";
    }
    return "unknown error";
}
