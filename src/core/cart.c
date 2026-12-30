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
    if (c->ram)
        c->ram[(addr - 0xA000u) % c->ram_size] = value;
}

const gb_cart_ops gb_cart_ops_rom = {
    "ROM", rom_read_rom, rom_write_rom, rom_read_ram, rom_write_ram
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
        break;
    default:
        return GB_CART_ERR_UNSUPPORTED_MAPPER;
    }
    c->has_battery = c->type == 0x03 || c->type == 0x09;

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
    if (c->ram_size == 0 && (c->type == 0x02 || c->type == 0x03 || c->type == 0x08 || c->type == 0x09))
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

    c->m.mbc1.bank_lo = 1;
    return GB_CART_OK;
}

void gb_cart_free(gb_cart *c)
{
    free(c->rom);
    free(c->ram);
    memset(c, 0, sizeof *c);
}

const char *gb_cart_strerror(gb_cart_status status)
{
    switch (status) {
    case GB_CART_OK: return "ok";
    case GB_CART_ERR_TOO_SMALL: return "file too small to hold a cartridge header";
    case GB_CART_ERR_BAD_HEADER: return "invalid cartridge header";
    case GB_CART_ERR_UNSUPPORTED_MAPPER: return "unsupported mapper (only ROM and MBC1 so far)";
    case GB_CART_ERR_NO_MEMORY: return "out of memory";
    }
    return "unknown error";
}
