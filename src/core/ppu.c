#include "core/ppu.h"

#include "core/irq.h"

#define LCDC_ENABLE 0x80

void gb_ppu_reset(gb_ppu *p)
{
    p->lcdc = 0x91;
    p->stat = 0x00;
    p->scy = p->scx = 0x00;
    p->ly = 0x00;
    p->lyc = 0x00;
    p->dma = 0xFF;
    p->bgp = 0xFC;
    p->obp0 = p->obp1 = 0xFF;
    p->wy = p->wx = 0x00;
    p->dot = 0;
    p->frames = 0;
}

uint8_t gb_ppu_tick(gb_ppu *p, unsigned tcycles)
{
    uint8_t irq = 0;

    if (!(p->lcdc & LCDC_ENABLE))
        return 0;

    p->dot = (uint16_t)(p->dot + tcycles);
    while (p->dot >= GB_PPU_DOTS_PER_LINE) {
        p->dot = (uint16_t)(p->dot - GB_PPU_DOTS_PER_LINE);
        p->ly = (uint8_t)((p->ly + 1) % GB_PPU_LINES);
        if (p->ly == GB_PPU_VBLANK_LINE) {
            p->frames++;
            irq |= IRQ_VBLANK;
        }
    }
    return irq;
}

/* Fixed-length approximation of the mode sequence (real mode 3 varies). */
static uint8_t ppu_mode(const gb_ppu *p)
{
    if (!(p->lcdc & LCDC_ENABLE))
        return 0;
    if (p->ly >= GB_PPU_VBLANK_LINE)
        return 1;
    if (p->dot < 80)
        return 2;
    return p->dot < 80 + 172 ? 3 : 0;
}

uint8_t gb_ppu_read(const gb_ppu *p, uint16_t addr)
{
    switch (addr) {
    case 0xFF40: return p->lcdc;
    case 0xFF41:
        return (uint8_t)(0x80 | (p->stat & 0x78) | (p->ly == p->lyc ? 0x04 : 0) | ppu_mode(p));
    case 0xFF42: return p->scy;
    case 0xFF43: return p->scx;
    case 0xFF44: return p->ly;
    case 0xFF45: return p->lyc;
    case 0xFF46: return p->dma;
    case 0xFF47: return p->bgp;
    case 0xFF48: return p->obp0;
    case 0xFF49: return p->obp1;
    case 0xFF4A: return p->wy;
    default: return p->wx;
    }
}

void gb_ppu_write(gb_ppu *p, uint16_t addr, uint8_t value)
{
    switch (addr) {
    case 0xFF40:
        /* Switching the LCD off resets the line counter. */
        if ((p->lcdc & LCDC_ENABLE) && !(value & LCDC_ENABLE)) {
            p->ly = 0;
            p->dot = 0;
        }
        p->lcdc = value;
        break;
    case 0xFF41: p->stat = value & 0x78; break;
    case 0xFF42: p->scy = value; break;
    case 0xFF43: p->scx = value; break;
    case 0xFF44: break; /* LY is read-only */
    case 0xFF45: p->lyc = value; break;
    case 0xFF46: p->dma = value; break; /* OAM DMA transfer: milestone 3 */
    case 0xFF47: p->bgp = value; break;
    case 0xFF48: p->obp0 = value; break;
    case 0xFF49: p->obp1 = value; break;
    case 0xFF4A: p->wy = value; break;
    default: p->wx = value; break;
    }
}
