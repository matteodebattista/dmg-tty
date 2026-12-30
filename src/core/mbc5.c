#include "core/cart.h"

/*
 * MBC5: up to 8 MiB ROM / 128 KiB RAM.
 *
 *   0x0000-0x1FFF  RAM enable (low nibble == 0xA)
 *   0x2000-0x2FFF  ROM bank, low 8 bits
 *   0x3000-0x3FFF  ROM bank, bit 8
 *   0x4000-0x5FFF  RAM bank, 4 bits (bit 3 drives the motor on rumble carts)
 *
 * Unlike MBC1/MBC3 there is no 0 -> 1 remap: bank 0 can be mapped at 0x4000.
 */

static uint8_t mbc5_read_rom(const gb_cart *c, uint16_t addr)
{
    const unsigned bank = addr < 0x4000 ? 0 : c->m.mbc5.rom_bank;
    return c->rom[(size_t)(bank % c->rom_banks) * 0x4000 + (addr & 0x3FFF)];
}

static void mbc5_write_rom(gb_cart *c, uint16_t addr, uint8_t value)
{
    switch (addr >> 12) {
    case 0: case 1:
        c->m.mbc5.ram_enable = (value & 0x0F) == 0x0A;
        break;
    case 2:
        c->m.mbc5.rom_bank = (uint16_t)((c->m.mbc5.rom_bank & 0x100) | value);
        break;
    case 3:
        c->m.mbc5.rom_bank = (uint16_t)((c->m.mbc5.rom_bank & 0x0FF) | ((value & 1u) << 8));
        break;
    case 4: case 5:
        c->m.mbc5.ram_bank = value & 0x0F;
        break;
    default:
        break;
    }
}

static size_t mbc5_ram_offset(const gb_cart *c, uint16_t addr)
{
    return ((size_t)c->m.mbc5.ram_bank * 0x2000 + (addr - 0xA000u)) % c->ram_size;
}

static uint8_t mbc5_read_ram(const gb_cart *c, uint16_t addr)
{
    if (!c->ram || !c->m.mbc5.ram_enable)
        return 0xFF;
    return c->ram[mbc5_ram_offset(c, addr)];
}

static void mbc5_write_ram(gb_cart *c, uint16_t addr, uint8_t value)
{
    if (c->ram && c->m.mbc5.ram_enable) {
        c->ram[mbc5_ram_offset(c, addr)] = value;
        c->save_dirty = true;
    }
}

const gb_cart_ops gb_cart_ops_mbc5 = {
    "MBC5", mbc5_read_rom, mbc5_write_rom, mbc5_read_ram, mbc5_write_ram, NULL
};
