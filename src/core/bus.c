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
 * VRAM/OAM go through the PPU, which applies the mode-based locking.
 */

/* Defined in gb.c: joypad matrix. */
uint8_t gb_joyp_read(const gb *g);
void gb_joyp_update(gb *g, uint8_t select, uint8_t buttons);

/*
 * Bits of the sound registers that always read as 1 (write-only or unused).
 * There is no APU yet, but games and test ROMs do read these back.
 */
static const uint8_t apu_read_mask[0x30] = {
    0x80, 0x3F, 0x00, 0xFF, 0xBF, 0xFF, 0x3F, 0x00, 0xFF, 0xBF, 0x7F, 0xFF, /* FF10-FF1B */
    0x9F, 0xFF, 0xBF, 0xFF, 0xFF, 0x00, 0x00, 0xBF, 0x00, 0x00, 0x70,       /* FF1C-FF26 */
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,                   /* FF27-FF2F */
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0                          /* wave RAM */
};

static uint8_t io_read(const gb *g, uint16_t addr)
{
    switch (addr) {
    case 0xFF00:
        return gb_joyp_read(g);
    case 0xFF01: case 0xFF02:
        return gb_serial_read(&g->serial, addr);
    case 0xFF04: case 0xFF05: case 0xFF06: case 0xFF07:
        return gb_timer_read(&g->timer, addr);
    case 0xFF0F: /* unused bits read as 1 */
        return (uint8_t)(g->iflag | 0xE0);
    case 0xFF46:
        return g->dma;
    default:
        break;
    }
    if (addr >= 0xFF10 && addr <= 0xFF3F) /* APU: storage only, no sound yet */
        return (uint8_t)(g->io[addr - 0xFF00] | apu_read_mask[addr - 0xFF10]);
    if (addr >= 0xFF40 && addr <= 0xFF4B)
        return gb_ppu_read(&g->ppu, addr);
    return 0xFF; /* unmapped */
}

static void io_write(gb *g, uint16_t addr, uint8_t value)
{
    switch (addr) {
    case 0xFF00:
        gb_joyp_update(g, value, g->buttons);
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
    case 0xFF46:
        g->dma = value;
        g->dma_starting = true; /* a write during a running DMA restarts it */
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
        return gb_ppu_read_vram(&g->ppu, addr);
    if (addr < 0xC000)
        return g->cart->ops->read_ram(g->cart, addr);
    if (addr < 0xFE00) /* WRAM and its echo share the low 13 address bits */
        return g->wram[addr & 0x1FFF];
    if (addr < 0xFEA0)
        return g->dma_blocking ? 0xFF : gb_ppu_read_oam(&g->ppu, addr);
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
        gb_ppu_write_vram(&g->ppu, addr, value);
    else if (addr < 0xC000)
        g->cart->ops->write_ram(g->cart, addr, value);
    else if (addr < 0xFE00)
        g->wram[addr & 0x1FFF] = value;
    else if (addr < 0xFEA0) {
        if (!g->dma_blocking)
            gb_ppu_write_oam(&g->ppu, addr, value);
    }
    else if (addr < 0xFF00)
        ; /* unusable */
    else if (addr < 0xFF80)
        io_write(g, addr, value);
    else if (addr < 0xFFFF)
        g->hram[addr - 0xFF80] = value;
    else
        g->ie = value; /* all 8 bits are readable/writable */
}
