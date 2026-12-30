#ifndef DMG_CORE_PPU_H
#define DMG_CORE_PPU_H

/*
 * PPU -- MILESTONE 1 PLACEHOLDER.
 *
 * Only what test ROMs need before a real PPU exists: the LCD registers as
 * plain storage, a correctly timed LY counter (456 dots x 154 lines) and the
 * VBlank interrupt. No rendering, no STAT interrupts, no VRAM/OAM locking.
 * Milestone 3 replaces the implementation; this interface is meant to stay.
 */

#include <stdbool.h>
#include <stdint.h>

#define GB_PPU_DOTS_PER_LINE 456u
#define GB_PPU_LINES 154u
#define GB_PPU_VBLANK_LINE 144u

typedef struct gb_ppu {
    uint8_t lcdc, stat, scy, scx, ly, lyc, dma, bgp, obp0, obp1, wy, wx;
    uint16_t dot;     /* position inside the current line, 0..455 */
    uint64_t frames;  /* incremented when VBlank starts */
} gb_ppu;

/* Post-boot-ROM state. */
void gb_ppu_reset(gb_ppu *p);

/* Advances `tcycles` T-cycles (dots). Returns IRQ bits to raise. */
uint8_t gb_ppu_tick(gb_ppu *p, unsigned tcycles);

/* Registers 0xFF40-0xFF4B. */
uint8_t gb_ppu_read(const gb_ppu *p, uint16_t addr);
void gb_ppu_write(gb_ppu *p, uint16_t addr, uint8_t value);

#endif
