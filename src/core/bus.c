#include "core/gb.h"

#include "core/irq.h"

/*
 * Memory map (DMG):
 *
 *   0000-7FFF  cartridge ROM (banked by the mapper)
 *   8000-9FFF  VRAM
 *   A000-BFFF  cartridge RAM (banked/gated by the mapper)
 *   C000-DFFF  WRAM
 *   E000-FDFF  Echo RAM: mirror of C000-DDFF
 *   FE00-FE9F  OAM
 *   FEA0-FEFF  unusable: reads 0x00, writes ignored
 *   FF00-FF7F  I/O registers
 *   FF80-FFFE  HRAM
 *   FFFF       IE
 *
 * Not modelled yet (milestone 3): VRAM/OAM being inaccessible to the CPU
 * during PPU modes 3 / 2-3, and bus conflicts during OAM DMA.
 */

static uint8_t io_read(const gb *g, uint16_t addr)
{
    switch (addr) {
    case 0xFF00: /* JOYP: no buttons pressed until milestone 4 */
        return (uint8_t)(0xC0 | (g->joyp & 0x30) | 0x0F);
    case 0xFF01: case 0xFF02:
        return gb_serial_read(&g->serial, addr);
    case 0xFF04: case 0xFF05: case 0xFF06: case 0xFF07:
        return gb_timer_read(&g->timer, addr);
    case 0xFF0F: /* unused bits read as 1 */
        return (uint8_t)(g->iflag | 0xE0);
    default:
        break;
    }
    if (addr >= 0xFF10 && addr <= 0xFF3F) /* APU: storage only for now */
        return g->io[addr - 0xFF00];
    if (addr >= 0xFF40 && addr <= 0xFF4B)
        return gb_ppu_read(&g->ppu, addr);
    return 0xFF; /* unmapped */
}

static void io_write(gb *g, uint16_t addr, uint8_t value)
{
    switch (addr) {
    case 0xFF00:
        g->joyp = value & 0x30;
        return;
    case 0xFF01: case 0xFF02:
        gb_serial_write(&g->serial, addr, value);
        return;
    case 0xFF04: case 0xFF05: case 0xFF06: case 0xFF07:
        gb_timer_write(&g->timer, addr, value);
        return;
    case 0xFF0F:
        g->iflag = value & IRQ_MASK;
        return;
    default:
        break;
    }
    if (addr >= 0xFF10 && addr <= 0xFF3F)
        g->io[addr - 0xFF00] = value;
    else if (addr >= 0xFF40 && addr <= 0xFF4B)
        gb_ppu_write(&g->ppu, addr, value);
}

uint8_t gb_bus_read(const gb *g, uint16_t addr)
{
    if (addr < 0x8000)
        return g->cart->ops->read_rom(g->cart, addr);
    if (addr < 0xA000)
        return g->vram[addr - 0x8000];
    if (addr < 0xC000)
        return g->cart->ops->read_ram(g->cart, addr);
    if (addr < 0xFE00) /* WRAM and its echo share the low 13 address bits */
        return g->wram[addr & 0x1FFF];
    if (addr < 0xFEA0)
        return g->oam[addr - 0xFE00];
    if (addr < 0xFF00)
        return 0x00;
    if (addr < 0xFF80)
        return io_read(g, addr);
    if (addr < 0xFFFF)
        return g->hram[addr - 0xFF80];
    return g->ie;
}

void gb_bus_write(gb *g, uint16_t addr, uint8_t value)
{
    if (addr < 0x8000)
        g->cart->ops->write_rom(g->cart, addr, value);
    else if (addr < 0xA000)
        g->vram[addr - 0x8000] = value;
    else if (addr < 0xC000)
        g->cart->ops->write_ram(g->cart, addr, value);
    else if (addr < 0xFE00)
        g->wram[addr & 0x1FFF] = value;
    else if (addr < 0xFEA0)
        g->oam[addr - 0xFE00] = value;
    else if (addr < 0xFF00)
        ; /* unusable */
    else if (addr < 0xFF80)
        io_write(g, addr, value);
    else if (addr < 0xFFFF)
        g->hram[addr - 0xFF80] = value;
    else
        g->ie = value; /* all 8 bits are readable/writable */
}
