#include "core/ppu.h"

#include <string.h>

#include "core/irq.h"

#define LCDC_BG_ENABLE 0x01
#define LCDC_OBJ_ENABLE 0x02
#define LCDC_OBJ_TALL 0x04
#define LCDC_BG_MAP 0x08
#define LCDC_TILE_DATA 0x10
#define LCDC_WIN_ENABLE 0x20
#define LCDC_WIN_MAP 0x40
#define LCDC_ENABLE 0x80

#define STAT_IRQ_HBLANK 0x08
#define STAT_IRQ_VBLANK 0x10
#define STAT_IRQ_OAM 0x20
#define STAT_IRQ_LYC 0x40

/*
 * Line layout in dots, measured from the LY increment / mode-2 interrupt:
 * drawing starts at 84 and lasts at least 172, so HBlank begins at 256
 * (values checked against Mooneye's intr_2_mode3/mode0_timing).
 */
#define OAM_START_DOT 4u /* mode bits (and the OAM lock) lag the interrupt */
#define DRAW_START_DOT 84u
#define HBLANK_START_DOT (DRAW_START_DOT + 172u)
/*
 * After LCDC.7 goes 0 -> 1 the first line is 4 dots short and has no OAM
 * scan phase: mode reads 0 until drawing starts (lcdon_timing).
 */
#define LCD_ON_START_DOT 4u
#define MAX_SPRITES_PER_LINE 10

/* --------------------------------------------------------------- render */

/* Colour index (0-3, before palette) of one pixel of a BG/window tile. */
static uint8_t tile_pixel(const gb_ppu *p, uint16_t map_base, unsigned px, unsigned py)
{
    const uint8_t tile = p->vram[map_base + (py >> 3) * 32 + (px >> 3)];
    /*
     * LCDC.4 selects the addressing mode: 0x8000 unsigned, or 0x9000 with a
     * SIGNED tile number (so tiles 128-255 live at 0x8800-0x8FFF).
     */
    const unsigned data = (p->lcdc & LCDC_TILE_DATA) ? tile * 16u
                                                     : (unsigned)(0x1000 + (int8_t)tile * 16);
    const uint8_t lo = p->vram[data + (py & 7) * 2];
    const uint8_t hi = p->vram[data + (py & 7) * 2 + 1];
    const unsigned bit = 7 - (px & 7);
    return (uint8_t)(((hi >> bit) & 1) << 1 | ((lo >> bit) & 1));
}

static void render_background(gb_ppu *p, uint8_t *index)
{
    const uint16_t bg_map = (p->lcdc & LCDC_BG_MAP) ? 0x1C00 : 0x1800;
    const unsigned py = (p->scy + p->ly) & 0xFF;
    unsigned x;

    for (x = 0; x < GB_LCD_WIDTH; x++)
        index[x] = tile_pixel(p, bg_map, (p->scx + x) & 0xFF, py);

    /*
     * Window: an overlay with its own line counter. It only advances on
     * lines where the window is actually drawn, which is why hiding it
     * mid-frame and showing it again resumes where it stopped.
     */
    if ((p->lcdc & LCDC_WIN_ENABLE) && p->wy_latch && p->wx <= 166) {
        const uint16_t win_map = (p->lcdc & LCDC_WIN_MAP) ? 0x1C00 : 0x1800;
        const int start = (int)p->wx - 7;
        for (x = start < 0 ? 0u : (unsigned)start; x < GB_LCD_WIDTH; x++)
            index[x] = tile_pixel(p, win_map, (unsigned)((int)x - start), p->window_line);
        p->window_line++;
    }
}

static void render_sprites(const gb_ppu *p, const uint8_t *bg_index, uint8_t *line)
{
    const int height = (p->lcdc & LCDC_OBJ_TALL) ? 16 : 8;
    int owner_x[GB_LCD_WIDTH]; /* X of the sprite owning each pixel */
    unsigned i, count = 0;
    int x;

    for (x = 0; x < GB_LCD_WIDTH; x++)
        owner_x[x] = 0x7FFF;

    /*
     * OAM scan: the first 10 sprites (in OAM order) overlapping this line
     * are selected, visible or not; the rest are dropped.
     */
    for (i = 0; i < 40 && count < MAX_SPRITES_PER_LINE; i++) {
        const uint8_t *s = &p->oam[i * 4];
        const int top = (int)s[0] - 16;
        const int left = (int)s[1] - 8;
        const uint8_t attr = s[3];
        const uint8_t pal = (attr & 0x10) ? p->obp1 : p->obp0;
        uint8_t tile = s[2];
        int row, col;
        uint8_t lo, hi;

        if ((int)p->ly < top || (int)p->ly >= top + height)
            continue;
        count++;

        row = (int)p->ly - top;
        if (attr & 0x40) /* Y flip */
            row = height - 1 - row;
        if (height == 16)
            tile &= 0xFE; /* 8x16: bit 0 ignored, top tile then bottom tile */
        lo = p->vram[tile * 16u + (unsigned)row * 2];
        hi = p->vram[tile * 16u + (unsigned)row * 2 + 1];

        for (col = 0; col < 8; col++) {
            const int bit = (attr & 0x20) ? col : 7 - col; /* X flip */
            const uint8_t idx = (uint8_t)(((hi >> bit) & 1) << 1 | ((lo >> bit) & 1));

            x = left + col;
            if (x < 0 || x >= GB_LCD_WIDTH || idx == 0) /* colour 0 is transparent */
                continue;
            /*
             * DMG priority: smaller X wins, ties go to the earlier OAM
             * entry. We visit in OAM order, so only a strictly smaller X
             * can take over a pixel.
             */
            if (owner_x[x] <= left)
                continue;
            owner_x[x] = left;
            /*
             * The winning sprite is decided BEFORE the BG-priority bit is
             * applied: a "behind BG" sprite still masks lower-priority
             * sprites, the background simply shows through it.
             */
            if ((attr & 0x80) && bg_index[x] != 0)
                line[x] = (uint8_t)((p->bgp >> (bg_index[x] * 2)) & 3);
            else
                line[x] = (uint8_t)((pal >> (idx * 2)) & 3);
        }
    }
}

static void render_line(gb_ppu *p)
{
    uint8_t bg_index[GB_LCD_WIDTH];
    uint8_t *line = &p->fb[p->ly * GB_LCD_WIDTH];
    unsigned x;

    if (p->ly == p->wy)
        p->wy_latch = true;

    /* On DMG, LCDC.0 = 0 blanks both background and window to colour 0. */
    if (p->lcdc & LCDC_BG_ENABLE)
        render_background(p, bg_index);
    else
        memset(bg_index, 0, sizeof bg_index);

    for (x = 0; x < GB_LCD_WIDTH; x++)
        line[x] = (uint8_t)((p->bgp >> (bg_index[x] * 2)) & 3);

    if (p->lcdc & LCDC_OBJ_ENABLE)
        render_sprites(p, bg_index, line);
}

/* --------------------------------------------------------------- timing */

/*
 * STAT interrupt: the four sources are ORed into a single line and the
 * interrupt fires on its RISING EDGE only ("STAT blocking"): a source that
 * becomes active while another one already holds the line high is lost.
 */
static uint8_t update_stat_line(gb_ppu *p)
{
    const bool line = (p->lcdc & LCDC_ENABLE) &&
                      (((p->stat & STAT_IRQ_LYC) && p->ly == p->lyc) ||
                       /* The HBlank source rises one M-cycle before the mode
                        * bits read 0 (Mooneye intr_2_0 vs intr_2_mode0). */
                       ((p->stat & STAT_IRQ_HBLANK) &&
                        (p->mode == GB_PPU_MODE_HBLANK ||
                         (p->mode == GB_PPU_MODE_DRAW && p->dot >= HBLANK_START_DOT - 4))) ||
                       ((p->stat & STAT_IRQ_VBLANK) && p->mode == GB_PPU_MODE_VBLANK) ||
                       /* Quirk: the OAM source also pulses when VBlank starts. */
                       ((p->stat & STAT_IRQ_OAM) &&
                        (p->mode == GB_PPU_MODE_OAM ||
                         (p->ly <= GB_PPU_VBLANK_LINE && p->dot < OAM_START_DOT))));
    const uint8_t irq = (line && !p->stat_line) ? IRQ_STAT : 0;

    p->stat_line = line;
    return irq;
}

static uint8_t step_dot(gb_ppu *p)
{
    uint8_t irq = 0;

    if (++p->dot == GB_PPU_DOTS_PER_LINE) {
        p->dot = 0;
        if (++p->ly == GB_PPU_LINES) {
            p->ly = 0;
            p->window_line = 0;
            p->wy_latch = false;
        }
        if (p->ly == GB_PPU_VBLANK_LINE) {
            p->mode = GB_PPU_MODE_VBLANK;
            p->frames++;
            irq |= IRQ_VBLANK;
        }
    } else if (p->ly < GB_PPU_VBLANK_LINE) {
        if (p->dot == OAM_START_DOT) {
            p->mode = GB_PPU_MODE_OAM;
        } else if (p->dot == DRAW_START_DOT) {
            p->mode = GB_PPU_MODE_DRAW;
            render_line(p);
        } else if (p->dot == HBLANK_START_DOT) {
            p->mode = GB_PPU_MODE_HBLANK;
        }
    }
    return irq | update_stat_line(p);
}

uint8_t gb_ppu_tick(gb_ppu *p, unsigned tcycles)
{
    uint8_t irq = p->pending_irq;

    p->pending_irq = 0;
    if (p->lcdc & LCDC_ENABLE)
        while (tcycles--)
            irq |= step_dot(p);
    return irq;
}

void gb_ppu_reset(gb_ppu *p)
{
    memset(p, 0, sizeof *p);
    p->lcdc = 0x91;
    p->bgp = 0xFC;
    p->obp0 = p->obp1 = 0xFF;
    p->mode = GB_PPU_MODE_OAM;
}

/* ------------------------------------------------------------ registers */

uint8_t gb_ppu_read(const gb_ppu *p, uint16_t addr)
{
    switch (addr) {
    case 0xFF40: return p->lcdc;
    case 0xFF41:
        return (uint8_t)(0x80 | (p->stat & 0x78) | (p->ly == p->lyc ? 0x04 : 0) | p->mode);
    case 0xFF42: return p->scy;
    case 0xFF43: return p->scx;
    case 0xFF44: return p->ly;
    case 0xFF45: return p->lyc;
    case 0xFF47: return p->bgp;
    case 0xFF48: return p->obp0;
    case 0xFF49: return p->obp1;
    case 0xFF4A: return p->wy;
    case 0xFF4B: return p->wx;
    default: return 0xFF;
    }
}

void gb_ppu_write(gb_ppu *p, uint16_t addr, uint8_t value)
{
    switch (addr) {
    case 0xFF40:
        if ((p->lcdc & LCDC_ENABLE) && !(value & LCDC_ENABLE)) {
            /* LCD off: counters reset, screen goes blank (lighter than white). */
            p->ly = 0;
            p->dot = 0;
            p->mode = GB_PPU_MODE_HBLANK;
            p->window_line = 0;
            p->wy_latch = false;
            memset(p->fb, 0, sizeof p->fb);
        } else if (!(p->lcdc & LCDC_ENABLE) && (value & LCDC_ENABLE)) {
            p->dot = LCD_ON_START_DOT;
        }
        p->lcdc = value;
        break;
    case 0xFF41: p->stat = value & 0x78; break;
    case 0xFF42: p->scy = value; break;
    case 0xFF43: p->scx = value; break;
    case 0xFF44: break; /* LY is read-only */
    case 0xFF45: p->lyc = value; break;
    case 0xFF47: p->bgp = value; break;
    case 0xFF48: p->obp0 = value; break;
    case 0xFF49: p->obp1 = value; break;
    case 0xFF4A: p->wy = value; break;
    case 0xFF4B: p->wx = value; break;
    default: break;
    }
    /* Changing LCDC/STAT/LYC can raise the STAT line right away. */
    p->pending_irq |= update_stat_line(p);
}

/* --------------------------------------------------------- video memory */

static bool vram_locked(const gb_ppu *p)
{
    return p->mode == GB_PPU_MODE_DRAW;
}

static bool oam_locked(const gb_ppu *p)
{
    return p->mode == GB_PPU_MODE_OAM || p->mode == GB_PPU_MODE_DRAW;
}

uint8_t gb_ppu_read_vram(const gb_ppu *p, uint16_t addr)
{
    return vram_locked(p) ? 0xFF : p->vram[addr & 0x1FFF];
}

void gb_ppu_write_vram(gb_ppu *p, uint16_t addr, uint8_t value)
{
    if (!vram_locked(p))
        p->vram[addr & 0x1FFF] = value;
}

uint8_t gb_ppu_read_oam(const gb_ppu *p, uint16_t addr)
{
    return oam_locked(p) ? 0xFF : p->oam[addr - 0xFE00];
}

void gb_ppu_write_oam(gb_ppu *p, uint16_t addr, uint8_t value)
{
    if (!oam_locked(p))
        p->oam[addr - 0xFE00] = value;
}
