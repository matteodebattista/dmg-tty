#include "core/cart.h"

/*
 * MBC3: up to 2 MiB ROM / 32 KiB RAM, optional real-time clock.
 *
 *   0x0000-0x1FFF  RAM + RTC enable (low nibble == 0xA)
 *   0x2000-0x3FFF  ROM bank, 7 bits (0 is remapped to 1)
 *   0x4000-0x5FFF  0x00-0x03: RAM bank, 0x08-0x0C: RTC register at 0xA000
 *   0x6000-0x7FFF  writing 0 then 1 latches the clock into the readable copy
 *
 * While the machine runs, the RTC is clocked by EMULATED time (gb_tick), so
 * it stays deterministic and pauses with the emulator. The time spent with
 * the emulator closed is added when a save file is imported, from the
 * timestamp stored in it (see gb_cart_save_import).
 */

#define GB_TCYCLES_PER_SECOND 4194304u

enum { RTC_S, RTC_M, RTC_H, RTC_DL, RTC_DH };
#define RTC_DH_HALT 0x40
#define RTC_DH_CARRY 0x80

static uint8_t mbc3_read_rom(const gb_cart *c, uint16_t addr)
{
    const unsigned bank = addr < 0x4000 ? 0 : c->m.mbc3.rom_bank;
    return c->rom[(size_t)(bank % c->rom_banks) * 0x4000 + (addr & 0x3FFF)];
}

static void mbc3_write_rom(gb_cart *c, uint16_t addr, uint8_t value)
{
    switch (addr >> 13) {
    case 0:
        c->m.mbc3.ram_enable = (value & 0x0F) == 0x0A;
        break;
    case 1:
        c->m.mbc3.rom_bank = value & 0x7F;
        if (c->m.mbc3.rom_bank == 0)
            c->m.mbc3.rom_bank = 1;
        break;
    case 2:
        c->m.mbc3.select = value & 0x0F;
        break;
    default:
        if (c->m.mbc3.latch_prev == 0x00 && value == 0x01) {
            int i;
            for (i = 0; i < 5; i++)
                c->m.mbc3.latched[i] = c->m.mbc3.rtc[i];
        }
        c->m.mbc3.latch_prev = value;
        break;
    }
}

static bool mbc3_rtc_selected(const gb_cart *c)
{
    return c->m.mbc3.has_rtc && c->m.mbc3.select >= 0x08 && c->m.mbc3.select <= 0x0C;
}

static uint8_t mbc3_read_ram(const gb_cart *c, uint16_t addr)
{
    if (!c->m.mbc3.ram_enable)
        return 0xFF;
    if (mbc3_rtc_selected(c))
        return c->m.mbc3.latched[c->m.mbc3.select - 0x08];
    if (!c->ram || c->m.mbc3.select > 0x03)
        return 0xFF;
    return c->ram[((size_t)c->m.mbc3.select * 0x2000 + (addr - 0xA000u)) % c->ram_size];
}

static void mbc3_write_ram(gb_cart *c, uint16_t addr, uint8_t value)
{
    static const uint8_t rtc_mask[5] = { 0x3F, 0x3F, 0x1F, 0xFF, 0xC1 };

    if (!c->m.mbc3.ram_enable)
        return;
    if (mbc3_rtc_selected(c)) {
        const unsigned reg = c->m.mbc3.select - 0x08u;
        c->m.mbc3.rtc[reg] = value & rtc_mask[reg];
        c->save_dirty = true;
        if (reg == RTC_S)
            c->m.mbc3.subsecond = 0; /* writing seconds restarts the divider */
    } else if (c->ram && c->m.mbc3.select <= 0x03) {
        c->ram[((size_t)c->m.mbc3.select * 0x2000 + (addr - 0xA000u)) % c->ram_size] = value;
        c->save_dirty = true;
    }
}

static void mbc3_advance_second(uint8_t *rtc)
{
    unsigned days;

    /* Each field wraps at its natural limit only: an out-of-range value
     * written by the game keeps counting up to the register width first. */
    rtc[RTC_S] = (rtc[RTC_S] + 1) & 0x3F;
    if (rtc[RTC_S] != 60)
        return;
    rtc[RTC_S] = 0;
    rtc[RTC_M] = (rtc[RTC_M] + 1) & 0x3F;
    if (rtc[RTC_M] != 60)
        return;
    rtc[RTC_M] = 0;
    rtc[RTC_H] = (rtc[RTC_H] + 1) & 0x1F;
    if (rtc[RTC_H] != 24)
        return;
    rtc[RTC_H] = 0;
    days = (((unsigned)rtc[RTC_DH] & 1u) << 8 | rtc[RTC_DL]) + 1;
    if (days == 512) {
        days = 0;
        rtc[RTC_DH] |= RTC_DH_CARRY; /* sticky until the game clears it */
    }
    rtc[RTC_DL] = (uint8_t)days;
    rtc[RTC_DH] = (uint8_t)((rtc[RTC_DH] & 0xFE) | (days >> 8));
}

static void mbc3_tick(gb_cart *c, unsigned tcycles)
{
    if (!c->m.mbc3.has_rtc || (c->m.mbc3.rtc[RTC_DH] & RTC_DH_HALT))
        return;
    c->m.mbc3.subsecond += tcycles;
    while (c->m.mbc3.subsecond >= GB_TCYCLES_PER_SECOND) {
        c->m.mbc3.subsecond -= GB_TCYCLES_PER_SECOND;
        mbc3_advance_second(c->m.mbc3.rtc);
    }
}

/* Adds wall-clock time that passed while the cartridge was "in a drawer". */
void gb_cart_mbc3_advance(gb_cart *c, uint64_t seconds)
{
    uint8_t *rtc = c->m.mbc3.rtc;
    uint64_t total, days;

    if (!c->m.mbc3.has_rtc || (rtc[RTC_DH] & RTC_DH_HALT) || seconds == 0)
        return;
    total = (uint64_t)rtc[RTC_S] + 60u * rtc[RTC_M] + 3600u * rtc[RTC_H] +
            86400u * (uint64_t)(((unsigned)rtc[RTC_DH] & 1u) << 8 | rtc[RTC_DL]) + seconds;
    days = total / 86400u;
    rtc[RTC_S] = (uint8_t)(total % 60u);
    rtc[RTC_M] = (uint8_t)(total / 60u % 60u);
    rtc[RTC_H] = (uint8_t)(total / 3600u % 24u);
    if (days > 511)
        rtc[RTC_DH] |= RTC_DH_CARRY;
    days %= 512u;
    rtc[RTC_DL] = (uint8_t)days;
    rtc[RTC_DH] = (uint8_t)((rtc[RTC_DH] & 0xFE) | (days >> 8));
}

const gb_cart_ops gb_cart_ops_mbc3 = {
    "MBC3", mbc3_read_rom, mbc3_write_rom, mbc3_read_ram, mbc3_write_ram, mbc3_tick
};
