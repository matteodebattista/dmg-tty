/* PPU, joypad, OAM DMA, MBC3/MBC5 and save-state tests. */

#include <stdlib.h>
#include <string.h>

#include "core/gb.h"
#include "core/irq.h"
#include "test.h"

static gb g;
static gb_cart cart;

/* ROM whose banks are filled with their bank number; entry point spins. */
static void boot(uint8_t type, uint8_t rom_code, uint8_t ram_code)
{
    const size_t size = ((size_t)2 << rom_code) * 0x4000;
    uint8_t *rom = malloc(size);
    size_t b;

    for (b = 0; b < size / 0x4000; b++)
        memset(rom + b * 0x4000, (int)b, 0x4000);
    rom[0x100] = 0x18; /* JR -2 */
    rom[0x101] = 0xFE;
    rom[0x147] = type;
    rom[0x148] = rom_code;
    rom[0x149] = ram_code;
    CHECK_EQ(gb_cart_init(&cart, rom, size), GB_CART_OK);
    free(rom);
    gb_init(&g, &cart);
    g.iflag = 0;
}

static void fill_tile(unsigned tile, uint8_t lo, uint8_t hi)
{
    unsigned row;
    for (row = 0; row < 8; row++) {
        g.ppu.vram[tile * 16 + row * 2] = lo;
        g.ppu.vram[tile * 16 + row * 2 + 1] = hi;
    }
}

static uint8_t pixel(int x, int y)
{
    return gb_framebuffer(&g)[y * GB_LCD_WIDTH + x];
}

static void run_frames(unsigned n)
{
    gb_run(&g, (uint64_t)n * GB_TCYCLES_PER_FRAME);
}

static void test_background_and_scroll(void)
{
    boot(0x00, 0, 0);
    fill_tile(1, 0xFF, 0xFF);  /* colour 3 */
    g.ppu.vram[0x1800] = 1;    /* top-left tile of map 0x9800 */
    gb_bus_write(&g, 0xFF47, 0xE4); /* identity palette */
    run_frames(2);
    CHECK_EQ(pixel(0, 0), 3);
    CHECK_EQ(pixel(7, 7), 3);
    CHECK_EQ(pixel(8, 0), 0);
    CHECK_EQ(pixel(0, 8), 0);

    gb_bus_write(&g, 0xFF47, 0x1B); /* inverted palette: 3 -> 0, 0 -> 3 */
    gb_bus_write(&g, 0xFF43, 4);    /* SCX */
    gb_bus_write(&g, 0xFF42, 2);    /* SCY */
    run_frames(2);
    CHECK_EQ(pixel(3, 5), 0);
    CHECK_EQ(pixel(4, 5), 3);
    CHECK_EQ(pixel(0, 6), 3);
    CHECK_EQ(pixel(159, 0), 3); /* wraps around the 256-pixel map: column 163 */

    gb_bus_write(&g, 0xFF40, 0x90); /* LCDC.0 = 0: background blanked to colour 0 */
    run_frames(2);
    CHECK_EQ(pixel(0, 0), 3);
    gb_cart_free(&cart);
}

static void test_signed_tile_addressing(void)
{
    boot(0x00, 0, 0);
    fill_tile(0x80, 0xFF, 0x00);  /* 0x8800: tile 128 in BOTH addressing modes */
    fill_tile(0x100, 0x00, 0xFF); /* 0x9000: tile 0 only when LCDC.4 = 0 */
    g.ppu.vram[0x1800] = 0x80;
    gb_bus_write(&g, 0xFF47, 0xE4);
    gb_bus_write(&g, 0xFF40, 0x81); /* LCDC.4 = 0 */
    run_frames(2);
    CHECK_EQ(pixel(0, 0), 1);
    CHECK_EQ(pixel(8, 0), 2); /* map entry 0 -> tile at 0x9000 */
    gb_cart_free(&cart);
}

static void test_window(void)
{
    boot(0x00, 0, 0);
    fill_tile(1, 0xFF, 0xFF);
    memset(&g.ppu.vram[0x1C00], 1, 0x400); /* window map 0x9C00: all tile 1 */
    gb_bus_write(&g, 0xFF47, 0xE4);
    gb_bus_write(&g, 0xFF4A, 8);        /* WY */
    gb_bus_write(&g, 0xFF4B, 7 + 80);   /* WX: window starts at x = 80 */
    gb_bus_write(&g, 0xFF40, 0xF1);     /* window on, window map 0x9C00 */
    run_frames(2);
    CHECK_EQ(pixel(80, 7), 0);
    CHECK_EQ(pixel(79, 8), 0);
    CHECK_EQ(pixel(80, 8), 3);
    CHECK_EQ(pixel(159, 143), 3);
    gb_cart_free(&cart);
}

static void set_sprite(unsigned i, uint8_t y, uint8_t x, uint8_t tile, uint8_t attr)
{
    g.ppu.oam[i * 4] = y;
    g.ppu.oam[i * 4 + 1] = x;
    g.ppu.oam[i * 4 + 2] = tile;
    g.ppu.oam[i * 4 + 3] = attr;
}

static void test_sprites(void)
{
    boot(0x00, 0, 0);
    fill_tile(1, 0xFF, 0xFF); /* BG colour 3 */
    fill_tile(2, 0xFF, 0x00); /* sprite colour 1 */
    g.ppu.vram[2 * 16] = 0x80; /* ...but only the leftmost pixel on row 0 */
    g.ppu.vram[0x1800] = 1;    /* BG tile at (0,0) is solid, (8,0) is blank */
    gb_bus_write(&g, 0xFF47, 0xE4);
    gb_bus_write(&g, 0xFF48, 0xE4); /* OBP0: colour 1 -> shade 1 */
    gb_bus_write(&g, 0xFF49, 0x08); /* OBP1: colour 1 -> shade 2 */
    gb_bus_write(&g, 0xFF40, 0x93); /* sprites on, 8x8 */

    set_sprite(0, 16, 8 + 8, 2, 0x00); /* over blank BG at x = 8..15 */
    run_frames(2);
    CHECK_EQ(pixel(8, 0), 1);
    CHECK_EQ(pixel(9, 0), 0); /* colour 0 is transparent */
    CHECK_EQ(pixel(9, 1), 1);

    set_sprite(0, 16, 8 + 8, 2, 0x20); /* X flip */
    run_frames(2);
    CHECK_EQ(pixel(15, 0), 1);
    CHECK_EQ(pixel(8, 0), 0);

    set_sprite(0, 16, 8 + 8, 2, 0x40); /* Y flip: row 0 shows tile row 7 */
    run_frames(2);
    CHECK_EQ(pixel(9, 0), 1);
    CHECK_EQ(pixel(9, 7), 0);

    set_sprite(0, 16, 8, 2, 0x80); /* behind BG: hidden by BG colours 1-3 */
    run_frames(2);
    CHECK_EQ(pixel(1, 1), 3);
    set_sprite(0, 16, 8, 2, 0x00);
    run_frames(2);
    CHECK_EQ(pixel(1, 1), 1);

    /* Priority: the smaller X wins even from a later OAM slot. */
    set_sprite(0, 16, 8 + 12, 2, 0x00); /* x = 12..19, shade 1 */
    set_sprite(1, 16, 8 + 8, 2, 0x10);  /* x = 8..15,  shade 2 */
    run_frames(2);
    CHECK_EQ(pixel(13, 1), 2);
    CHECK_EQ(pixel(17, 1), 1);
    /* Same X: the earlier OAM entry wins. */
    set_sprite(1, 16, 8 + 12, 2, 0x10);
    run_frames(2);
    CHECK_EQ(pixel(13, 1), 1);

    /* 8x16: tile bit 0 is ignored, rows 8-15 come from the next tile. */
    fill_tile(3, 0x00, 0xFF); /* colour 2 -> shade 2 with OBP0 */
    set_sprite(0, 16, 8 + 8, 3, 0x00);
    set_sprite(1, 0, 0, 0, 0);
    gb_bus_write(&g, 0xFF40, 0x97);
    run_frames(2);
    CHECK_EQ(pixel(9, 1), 1);
    CHECK_EQ(pixel(9, 9), 2);

    /* At most 10 sprites per line: the 11th in OAM order is dropped. */
    {
        unsigned i;
        gb_bus_write(&g, 0xFF40, 0x93);
        for (i = 0; i < 11; i++)
            set_sprite(i, 16 + 40, (uint8_t)(8 + 8 + i * 8), 2, 0x00);
        run_frames(2);
        CHECK_EQ(pixel(8 + 9 * 8 + 1, 41), 1);
        CHECK_EQ(pixel(8 + 10 * 8 + 1, 41), 0);
    }
    gb_cart_free(&cart);
}

static void test_modes_and_stat(void)
{
    boot(0x00, 0, 0);
    gb_bus_write(&g, 0xFF40, 0x00); /* restart the LCD from a known point */
    g.ppu.vram[0] = 0x5A;
    g.ppu.oam[0] = 0xA5;
    CHECK_EQ(gb_bus_read(&g, 0x8000), 0x5A);
    CHECK_EQ(gb_bus_read(&g, 0xFE00), 0xA5);
    gb_bus_write(&g, 0xFF45, 2);    /* LYC */
    gb_bus_write(&g, 0xFF41, 0x40); /* LYC interrupt source */
    gb_bus_write(&g, 0xFF40, 0x91);
    g.iflag = 0;

    while (g.ppu.ly != 1 || g.ppu.mode != GB_PPU_MODE_OAM)
        gb_step(&g);
    CHECK_EQ(gb_bus_read(&g, 0xFF41) & 3, 2);
    CHECK_EQ(gb_bus_read(&g, 0xFE00), 0xFF); /* OAM locked */
    CHECK_EQ(gb_bus_read(&g, 0x8000), 0x5A); /* VRAM still readable */
    while (g.ppu.mode != GB_PPU_MODE_DRAW)
        gb_step(&g);
    CHECK_EQ(gb_bus_read(&g, 0x8000), 0xFF); /* VRAM locked */
    gb_bus_write(&g, 0x8000, 0x00);
    CHECK_EQ(g.ppu.vram[0], 0x5A);           /* write dropped */
    while (g.ppu.mode != GB_PPU_MODE_HBLANK)
        gb_step(&g);
    CHECK_EQ(gb_bus_read(&g, 0xFE00), 0xA5);
    CHECK_EQ(g.iflag & IRQ_STAT, 0);

    while (g.ppu.ly != 2)
        gb_step(&g);
    gb_step(&g);
    CHECK_EQ(g.iflag & IRQ_STAT, IRQ_STAT);
    CHECK_EQ(gb_bus_read(&g, 0xFF41) & 0x04, 0x04);

    g.iflag = 0;
    while (g.ppu.ly != 144)
        gb_step(&g);
    gb_step(&g);
    CHECK_EQ(g.iflag & IRQ_VBLANK, IRQ_VBLANK);
    CHECK_EQ(g.iflag & IRQ_STAT, 0); /* LYC line fell long ago, no new edge */
    CHECK_EQ(gb_bus_read(&g, 0xFF41) & 3, 1);
    gb_cart_free(&cart);
}

static void test_joypad(void)
{
    boot(0x00, 0, 0);
    gb_bus_write(&g, 0xFF00, 0x20); /* select the d-pad (bit 4 low) */
    g.iflag = 0;
    gb_set_buttons(&g, GB_BTN_RIGHT | GB_BTN_A);
    CHECK_EQ(gb_bus_read(&g, 0xFF00), 0xEE);
    CHECK_EQ(g.iflag & IRQ_JOYPAD, IRQ_JOYPAD);

    gb_bus_write(&g, 0xFF00, 0x10); /* select the action buttons */
    CHECK_EQ(gb_bus_read(&g, 0xFF00), 0xDE);
    gb_bus_write(&g, 0xFF00, 0x30); /* nothing selected */
    CHECK_EQ(gb_bus_read(&g, 0xFF00), 0xFF);

    g.iflag = 0;
    gb_set_buttons(&g, GB_BTN_START); /* not selected: no interrupt */
    CHECK_EQ(g.iflag & IRQ_JOYPAD, 0);
    gb_cart_free(&cart);
}

static void test_oam_dma(void)
{
    unsigned i;

    boot(0x00, 0, 0);
    gb_bus_write(&g, 0xFF40, 0x00);
    for (i = 0; i < 0xA0; i++)
        g.wram[0x0100 + i] = (uint8_t)(i ^ 0x5A);
    gb_bus_write(&g, 0xFF46, 0xC1);
    CHECK_EQ(gb_bus_read(&g, 0xFF46), 0xC1);
    gb_step(&g); /* JR: 3 M-cycles. Delay + 2 bytes copied. */
    CHECK_EQ(gb_bus_read(&g, 0xFE00), 0xFF); /* OAM hidden while DMA runs */
    gb_run(&g, 160 * 4);
    CHECK(!g.dma_active);
    for (i = 0; i < 0xA0; i++)
        if (g.ppu.oam[i] != (uint8_t)(i ^ 0x5A))
            break;
    CHECK_EQ(i, 0xA0);
    CHECK_EQ(gb_bus_read(&g, 0xFE01), 0x01 ^ 0x5A);
    gb_cart_free(&cart);
}

static void test_mbc3(void)
{
    unsigned i;

    boot(0x10, 5, 3); /* MBC3 + timer + RAM + battery, 1 MiB, 32 KiB */
    CHECK(cart.has_battery);
    CHECK_EQ(gb_bus_read(&g, 0x4000), 1);
    gb_bus_write(&g, 0x2000, 0x00);
    CHECK_EQ(gb_bus_read(&g, 0x4000), 1);
    gb_bus_write(&g, 0x2000, 0x3F); /* 7-bit register: no MBC1-style holes */
    CHECK_EQ(gb_bus_read(&g, 0x4000), 0x3F);
    gb_bus_write(&g, 0x2000, 0x20);
    CHECK_EQ(gb_bus_read(&g, 0x4000), 0x20);

    gb_bus_write(&g, 0x0000, 0x0A);
    gb_bus_write(&g, 0x4000, 0x02);
    gb_bus_write(&g, 0xA000, 0x77);
    gb_bus_write(&g, 0x4000, 0x00);
    CHECK_EQ(gb_bus_read(&g, 0xA000), 0x00);
    gb_bus_write(&g, 0x4000, 0x02);
    CHECK_EQ(gb_bus_read(&g, 0xA000), 0x77);

    /* RTC: 59 s + 2 emulated seconds, read through the latch. */
    gb_bus_write(&g, 0x4000, 0x08);
    gb_bus_write(&g, 0xA000, 59);
    for (i = 0; i < 2; i++)
        cart.ops->tick(&cart, GB_CLOCK_HZ);
    CHECK_EQ(gb_bus_read(&g, 0xA000), 0); /* nothing latched yet */
    gb_bus_write(&g, 0x6000, 0x00);
    gb_bus_write(&g, 0x6000, 0x01);
    CHECK_EQ(gb_bus_read(&g, 0xA000), 1);
    gb_bus_write(&g, 0x4000, 0x09);
    CHECK_EQ(gb_bus_read(&g, 0xA000), 1); /* minutes */

    gb_bus_write(&g, 0x4000, 0x0C);
    gb_bus_write(&g, 0xA000, 0x40); /* halt */
    cart.ops->tick(&cart, GB_CLOCK_HZ);
    gb_bus_write(&g, 0x6000, 0x00);
    gb_bus_write(&g, 0x6000, 0x01);
    gb_bus_write(&g, 0x4000, 0x08);
    CHECK_EQ(gb_bus_read(&g, 0xA000), 1);
    gb_cart_free(&cart);
}

static void test_mbc5(void)
{
    boot(0x1B, 6, 3); /* MBC5 + RAM + battery, 2 MiB (128 banks) */
    CHECK_EQ(gb_bus_read(&g, 0x4000), 1);
    gb_bus_write(&g, 0x2000, 0x00); /* bank 0 really is bank 0 */
    CHECK_EQ(gb_bus_read(&g, 0x4000), 0);
    gb_bus_write(&g, 0x2000, 0x45);
    CHECK_EQ(gb_bus_read(&g, 0x4000), 0x45);
    gb_bus_write(&g, 0x3000, 0x01); /* bit 8: 0x145 wraps to 0x45 on 128 banks */
    CHECK_EQ(cart.m.mbc5.rom_bank, 0x145);
    CHECK_EQ(gb_bus_read(&g, 0x4000), 0x45);
    CHECK_EQ(gb_bus_read(&g, 0x0000), 0x00);

    gb_bus_write(&g, 0x0000, 0x0A);
    gb_bus_write(&g, 0x4000, 0x03);
    gb_bus_write(&g, 0xBFFF, 0x99);
    gb_bus_write(&g, 0x4000, 0x00);
    CHECK_EQ(gb_bus_read(&g, 0xBFFF), 0x00);
    gb_bus_write(&g, 0x4000, 0x03);
    CHECK_EQ(gb_bus_read(&g, 0xBFFF), 0x99);
    gb_bus_write(&g, 0x0000, 0x00);
    CHECK_EQ(gb_bus_read(&g, 0xBFFF), 0xFF);
    gb_cart_free(&cart);
}

static void test_battery_save(void)
{
    uint8_t buf[0x8000 + 48];
    size_t size;

    /* No battery: nothing to save, RAM writes do not mark anything. */
    boot(0x02, 1, 2);
    CHECK_EQ(gb_cart_save_size(&cart), 0);
    gb_cart_free(&cart);

    boot(0x1B, 1, 3); /* MBC5 + RAM + battery */
    CHECK(!cart.save_dirty);
    gb_bus_write(&g, 0xA000, 0x11); /* RAM disabled: dropped, still clean */
    CHECK(!cart.save_dirty);
    gb_bus_write(&g, 0x0000, 0x0A);
    gb_bus_write(&g, 0xA000, 0x11);
    CHECK(cart.save_dirty);
    size = gb_cart_save_size(&cart);
    CHECK_EQ(size, 0x8000);
    CHECK_EQ(gb_cart_save_export(&cart, buf, size - 1, 0), 0);
    CHECK_EQ(gb_cart_save_export(&cart, buf, sizeof buf, 0), size);
    CHECK(!cart.save_dirty);
    CHECK_EQ(buf[0], 0x11);
    gb_cart_free(&cart);

    /* MBC3 + RTC: clock block appended, catches up with wall-clock time. */
    boot(0x10, 1, 2);
    gb_bus_write(&g, 0x0000, 0x0A);
    gb_bus_write(&g, 0xA123, 0x77);
    gb_bus_write(&g, 0x4000, 0x08);
    gb_bus_write(&g, 0xA000, 50); /* 00:00:50, day 0 */
    size = gb_cart_save_size(&cart);
    CHECK_EQ(size, 0x2000 + 48);
    CHECK_EQ(gb_cart_save_export(&cart, buf, sizeof buf, 1000000), size);
    CHECK_EQ(buf[0x2000], 50);
    CHECK_EQ(buf[0x2000 + 40], 0x40); /* 1000000 = 0x0F4240, little-endian */
    gb_cart_free(&cart);

    boot(0x10, 1, 2);
    /* Reloaded 1 day, 1 hour, 1 minute and 15 seconds later. */
    CHECK(gb_cart_save_import(&cart, buf, size, 1000000 + 86400 + 3600 + 60 + 15));
    CHECK(!cart.save_dirty);
    CHECK_EQ(cart.ram[0x123], 0x77);
    CHECK_EQ(cart.m.mbc3.rtc[0], 5);
    CHECK_EQ(cart.m.mbc3.rtc[1], 2);
    CHECK_EQ(cart.m.mbc3.rtc[2], 1);
    CHECK_EQ(cart.m.mbc3.rtc[3], 1);

    /* A host clock that went backwards must not rewind or corrupt the RTC. */
    CHECK(gb_cart_save_import(&cart, buf, size, 5));
    CHECK_EQ(cart.m.mbc3.rtc[0], 50);
    /* 600 days later: day counter wraps at 512 and sets the carry bit. */
    CHECK(gb_cart_save_import(&cart, buf, size, 1000000 + 600ull * 86400));
    CHECK_EQ(cart.m.mbc3.rtc[3], 600 - 512);
    CHECK_EQ(cart.m.mbc3.rtc[4] & 0x81, 0x80);
    /* RAM-only file from another emulator: accepted, clock left alone. */
    cart.m.mbc3.rtc[0] = 7;
    CHECK(gb_cart_save_import(&cart, buf, 0x2000, 99));
    CHECK_EQ(cart.m.mbc3.rtc[0], 7);
    gb_cart_free(&cart);
}

static uint32_t machine_hash(void)
{
    uint32_t h = 2166136261u;
    const uint8_t *fb = gb_framebuffer(&g);
    size_t i;

    for (i = 0; i < GB_LCD_WIDTH * GB_LCD_HEIGHT; i++)
        h = (h ^ fb[i]) * 16777619u;
    for (i = 0; i < sizeof g.wram; i++)
        h = (h ^ g.wram[i]) * 16777619u;
    h = (h ^ g.cpu.pc) * 16777619u;
    h = (h ^ g.timer.div) * 16777619u;
    h = (h ^ (uint32_t)g.cycles) * 16777619u;
    return h;
}

static void test_save_state(void)
{
    uint8_t *state;
    size_t size, len;
    uint32_t expected;
    gb_serial_sink sink;

    boot(0x03, 1, 2); /* MBC1 + RAM + battery */
    fill_tile(1, 0xFF, 0xFF);
    g.ppu.vram[0x1800] = 1;
    gb_bus_write(&g, 0xFF07, 0x05);
    gb_bus_write(&g, 0x0000, 0x0A);
    gb_bus_write(&g, 0xA000, 0x42);
    gb_bus_write(&g, 0x2000, 0x03);
    run_frames(3);

    size = gb_state_size(&g);
    state = malloc(size);
    CHECK_EQ(gb_state_save(&g, state, size - 1), 0); /* buffer too small */
    len = gb_state_save(&g, state, size);
    CHECK_EQ(len, size);

    run_frames(5);
    expected = machine_hash();

    /* Wreck the machine, then restore: it must replay identically. */
    memset(g.wram, 0xEE, sizeof g.wram);
    gb_bus_write(&g, 0xA000, 0x00);
    gb_bus_write(&g, 0x2000, 0x01);
    sink = g.serial.sink;
    CHECK(gb_state_load(&g, state, len));
    CHECK_EQ(gb_bus_read(&g, 0xA000), 0x42);
    CHECK_EQ(gb_bus_read(&g, 0x4000), 3);
    CHECK(g.cart == &cart);
    CHECK(g.cpu.bus.ctx == &g);
    CHECK(g.serial.sink == sink);
    CHECK(cart.save_dirty);
    run_frames(5);
    CHECK_EQ(machine_hash(), expected);

    state[0] ^= 0xFF; /* corrupt magic */
    CHECK(!gb_state_load(&g, state, len));
    state[0] ^= 0xFF;
    CHECK(!gb_state_load(&g, state, len - 1));
    free(state);
    gb_cart_free(&cart);
}

int main(void)
{
    RUN(test_background_and_scroll);
    RUN(test_signed_tile_addressing);
    RUN(test_window);
    RUN(test_sprites);
    RUN(test_modes_and_stat);
    RUN(test_joypad);
    RUN(test_oam_dma);
    RUN(test_mbc3);
    RUN(test_mbc5);
    RUN(test_battery_save);
    RUN(test_save_state);
    return TEST_SUMMARY();
}
