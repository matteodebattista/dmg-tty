#include "core/cart.h"

/*
 * MBC1: up to 2 MiB ROM / 32 KiB RAM.
 *
 *   0x0000-0x1FFF  RAM enable (low nibble == 0xA)
 *   0x2000-0x3FFF  ROM bank, low 5 bits (0 is remapped to 1)
 *   0x4000-0x5FFF  2 extra bits: ROM bank bits 5-6, or RAM bank in mode 1
 *   0x6000-0x7FFF  banking mode
 *
 * Quirk kept on purpose: the 0 -> 1 remap looks only at the 5-bit register,
 * so banks 0x20/0x40/0x60 are unreachable at 0x4000 (they give 0x21/0x41/0x61).
 */

static uint8_t mbc1_read_rom(const gb_cart *c, uint16_t addr)
{
    unsigned bank;

    if (addr < 0x4000)
        bank = c->m.mbc1.mode ? (unsigned)c->m.mbc1.bank_hi << 5 : 0;
    else
        bank = (unsigned)c->m.mbc1.bank_hi << 5 | c->m.mbc1.bank_lo;
    return c->rom[(size_t)(bank % c->rom_banks) * 0x4000 + (addr & 0x3FFF)];
}

static void mbc1_write_rom(gb_cart *c, uint16_t addr, uint8_t value)
{
    switch (addr >> 13) {
    case 0:
        c->m.mbc1.ram_enable = (value & 0x0F) == 0x0A;
        break;
    case 1:
        c->m.mbc1.bank_lo = value & 0x1F;
        if (c->m.mbc1.bank_lo == 0)
            c->m.mbc1.bank_lo = 1;
        break;
    case 2:
        c->m.mbc1.bank_hi = value & 0x03;
        break;
    default:
        c->m.mbc1.mode = (value & 0x01) != 0;
        break;
    }
}

static size_t mbc1_ram_offset(const gb_cart *c, uint16_t addr)
{
    const size_t bank = c->m.mbc1.mode ? c->m.mbc1.bank_hi : 0;
    return (bank * 0x2000 + (addr - 0xA000u)) % c->ram_size;
}

static uint8_t mbc1_read_ram(const gb_cart *c, uint16_t addr)
{
    if (!c->ram || !c->m.mbc1.ram_enable)
        return 0xFF;
    return c->ram[mbc1_ram_offset(c, addr)];
}

static void mbc1_write_ram(gb_cart *c, uint16_t addr, uint8_t value)
{
    if (c->ram && c->m.mbc1.ram_enable) {
        c->ram[mbc1_ram_offset(c, addr)] = value;
        c->save_dirty = true;
    }
}

const gb_cart_ops gb_cart_ops_mbc1 = {
    "MBC1", mbc1_read_rom, mbc1_write_rom, mbc1_read_ram, mbc1_write_ram, NULL
};
