#ifndef DMG_CORE_PPU_H
#define DMG_CORE_PPU_H

/*
 * DMG PPU: mode state machine, STAT/VBlank interrupts and a scanline
 * renderer (background, window, 8x8 and 8x16 sprites).
 *
 * Timing is dot-accurate for mode boundaries with one stated simplification:
 * mode 3 (pixel transfer) has a FIXED length of 172 dots, its hardware
 * minimum, and the whole line is drawn at the start of it. Mid-scanline
 * register changes therefore take effect on the next line. This is the
 * level needed by the vast majority of DMG games; a pixel FIFO would be a
 * drop-in replacement behind this same interface.
 */

#include <stdbool.h>
#include <stdint.h>

#define GB_LCD_WIDTH 160
#define GB_LCD_HEIGHT 144

#define GB_PPU_DOTS_PER_LINE 456u
#define GB_PPU_LINES 154u
#define GB_PPU_VBLANK_LINE 144u

enum { GB_PPU_MODE_HBLANK = 0, GB_PPU_MODE_VBLANK = 1, GB_PPU_MODE_OAM = 2, GB_PPU_MODE_DRAW = 3 };

typedef struct gb_ppu {
    uint8_t lcdc, stat, scy, scx, ly, lyc, bgp, obp0, obp1, wy, wx;

    uint8_t mode;
    uint16_t dot;        /* position inside the current line, 0..455 */
    bool stat_line;      /* OR of all enabled STAT sources (edge detector) */
    bool wy_latch;       /* WY == LY happened earlier in this frame */
    uint8_t window_line; /* window's own line counter */
    uint8_t pending_irq; /* raised by register writes, delivered on next tick */
    uint64_t frames;     /* incremented when VBlank starts */

    uint8_t vram[0x2000];
    uint8_t oam[0xA0];

    /* One byte per pixel, shade 0 (lightest) .. 3 (darkest), palette applied. */
    uint8_t fb[GB_LCD_WIDTH * GB_LCD_HEIGHT];
} gb_ppu;

/* Post-boot-ROM state. */
void gb_ppu_reset(gb_ppu *p);

/* Advances `tcycles` T-cycles (dots). Returns IRQ bits to raise. */
uint8_t gb_ppu_tick(gb_ppu *p, unsigned tcycles);

/* Registers 0xFF40-0xFF4B (0xFF46/DMA is handled by the machine). */
uint8_t gb_ppu_read(const gb_ppu *p, uint16_t addr);
void gb_ppu_write(gb_ppu *p, uint16_t addr, uint8_t value);

/*
 * CPU-side access to video memory, with the mode-based locking of the real
 * hardware: VRAM is unreachable in mode 3, OAM in modes 2 and 3 (reads give
 * 0xFF, writes are dropped).
 */
uint8_t gb_ppu_read_vram(const gb_ppu *p, uint16_t addr);
void gb_ppu_write_vram(gb_ppu *p, uint16_t addr, uint8_t value);
uint8_t gb_ppu_read_oam(const gb_ppu *p, uint16_t addr);
void gb_ppu_write_oam(gb_ppu *p, uint16_t addr, uint8_t value);

#endif
