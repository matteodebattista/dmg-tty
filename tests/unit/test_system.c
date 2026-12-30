/* Timer, memory map, MBC1 and serial hook tests (no CPU execution needed). */

#include <stdlib.h>
#include <string.h>

#include "core/gb.h"
#include "core/irq.h"
#include "test.h"

/* --------------------------------------------------------------- timer */

static gb_timer timer_at_zero(uint8_t tac)
{
    gb_timer t;
    gb_timer_reset(&t);
    gb_timer_write(&t, 0xFF04, 0); /* DIV = 0 */
    gb_timer_write(&t, 0xFF07, tac);
    return t;
}

static void test_timer_rates(void)
{
    gb_timer t = timer_at_zero(0x05); /* 262144 Hz: one tick every 4 M-cycles */
    int i;

    for (i = 0; i < 3; i++)
        gb_timer_tick(&t);
    CHECK_EQ(t.tima, 0);
    gb_timer_tick(&t);
    CHECK_EQ(t.tima, 1);

    t = timer_at_zero(0x04); /* 4096 Hz: every 256 M-cycles */
    for (i = 0; i < 255; i++)
        gb_timer_tick(&t);
    CHECK_EQ(t.tima, 0);
    gb_timer_tick(&t);
    CHECK_EQ(t.tima, 1);

    t = timer_at_zero(0x01); /* disabled */
    for (i = 0; i < 64; i++)
        gb_timer_tick(&t);
    CHECK_EQ(t.tima, 0);
    CHECK_EQ(gb_timer_read(&t, 0xFF04), 1); /* DIV still runs: 256 T-cycles */
}

static void test_timer_overflow_delay(void)
{
    gb_timer t = timer_at_zero(0x05);
    uint8_t irq = 0;
    int i;

    gb_timer_write(&t, 0xFF06, 0x23);
    gb_timer_write(&t, 0xFF05, 0xFF);
    for (i = 0; i < 4; i++)
        irq |= gb_timer_tick(&t);
    CHECK_EQ(t.tima, 0x00); /* wrapped, TMA not loaded yet */
    CHECK_EQ(irq, 0);
    irq = gb_timer_tick(&t);
    CHECK_EQ(t.tima, 0x23);
    CHECK_EQ(irq, IRQ_TIMER);

    /* A TIMA write during the reload cycle is ignored... */
    gb_timer_write(&t, 0xFF05, 0x99);
    CHECK_EQ(t.tima, 0x23);
    /* ...but a TMA write in that cycle reaches TIMA as well. */
    gb_timer_write(&t, 0xFF06, 0x55);
    CHECK_EQ(t.tima, 0x55);

    /* A TIMA write in the cycle of the overflow cancels reload and IRQ. */
    t = timer_at_zero(0x05);
    gb_timer_write(&t, 0xFF05, 0xFF);
    for (i = 0; i < 4; i++)
        gb_timer_tick(&t);
    gb_timer_write(&t, 0xFF05, 0x10);
    CHECK_EQ(gb_timer_tick(&t), 0);
    CHECK_EQ(t.tima, 0x10);
}

static void test_timer_glitches(void)
{
    gb_timer t = timer_at_zero(0x05);

    /* Selected bit (3) high, then DIV reset: falling edge, TIMA ticks. */
    gb_timer_tick(&t);
    gb_timer_tick(&t);
    CHECK_EQ(t.tima, 0);
    gb_timer_write(&t, 0xFF04, 0x00);
    CHECK_EQ(t.tima, 1);

    /* Same with disabling the timer while the selected bit is high. */
    gb_timer_tick(&t);
    gb_timer_tick(&t);
    gb_timer_write(&t, 0xFF07, 0x01);
    CHECK_EQ(t.tima, 2);
    CHECK_EQ(gb_timer_read(&t, 0xFF07), 0xF9);
}

/* ---------------------------------------------------------- memory map */

/* Builds a ROM whose every bank is filled with its own bank number. */
static uint8_t *make_rom(uint8_t type, uint8_t rom_code, uint8_t ram_code, size_t *size)
{
    const size_t banks = (size_t)2 << rom_code;
    uint8_t *rom = malloc(banks * 0x4000);
    size_t b;

    for (b = 0; b < banks; b++)
        memset(rom + b * 0x4000, (int)b, 0x4000);
    rom[0x147] = type;
    rom[0x148] = rom_code;
    rom[0x149] = ram_code;
    *size = banks * 0x4000;
    return rom;
}

static gb g;

static void test_memory_map(void)
{
    gb_cart cart;
    size_t size;
    uint8_t *rom = make_rom(0x00, 0, 0, &size);

    CHECK_EQ(gb_cart_init(&cart, rom, size), GB_CART_OK);
    gb_init(&g, &cart);

    gb_bus_write(&g, 0xC123, 0xAB); /* echo RAM mirrors WRAM both ways */
    CHECK_EQ(gb_bus_read(&g, 0xE123), 0xAB);
    gb_bus_write(&g, 0xFDFF, 0xCD);
    CHECK_EQ(gb_bus_read(&g, 0xDDFF), 0xCD);

    gb_bus_write(&g, 0xFEA0, 0x77); /* unusable area */
    CHECK_EQ(gb_bus_read(&g, 0xFEA0), 0x00);

    gb_bus_write(&g, 0x0000, 0x12); /* ROM is read-only */
    CHECK_EQ(gb_bus_read(&g, 0x0000), 0x00);
    CHECK_EQ(gb_bus_read(&g, 0x4000), 0x01);
    CHECK_EQ(gb_bus_read(&g, 0xA000), 0xFF); /* no cartridge RAM */

    gb_bus_write(&g, 0xFF40, 0x00); /* LCD off: VRAM and OAM are unlocked */
    gb_bus_write(&g, 0x8000, 0x11);
    gb_bus_write(&g, 0xFE00, 0x22);
    gb_bus_write(&g, 0xFF80, 0x33);
    gb_bus_write(&g, 0xFFFE, 0x44);
    CHECK_EQ(gb_bus_read(&g, 0x8000), 0x11);
    CHECK_EQ(gb_bus_read(&g, 0xFE00), 0x22);
    CHECK_EQ(gb_bus_read(&g, 0xFF80), 0x33);
    CHECK_EQ(gb_bus_read(&g, 0xFFFE), 0x44);

    gb_bus_write(&g, 0xFF0F, 0xFF); /* IF: 5 bits, the rest read as 1 */
    CHECK_EQ(g.iflag, 0x1F);
    gb_bus_write(&g, 0xFF0F, 0x00);
    CHECK_EQ(gb_bus_read(&g, 0xFF0F), 0xE0);
    gb_bus_write(&g, 0xFFFF, 0xFF); /* IE: all 8 bits stored */
    CHECK_EQ(gb_bus_read(&g, 0xFFFF), 0xFF);

    CHECK_EQ(gb_bus_read(&g, 0xFF00), 0xCF); /* JOYP idle, both groups selected */
    CHECK_EQ(gb_bus_read(&g, 0xFF7F), 0xFF); /* unmapped I/O */

    gb_cart_free(&cart);
    free(rom);
}

static void test_mbc1(void)
{
    gb_cart cart;
    size_t size;
    uint8_t *rom = make_rom(0x03, 5, 3, &size); /* 1 MiB ROM, 32 KiB RAM */

    CHECK_EQ(gb_cart_init(&cart, rom, size), GB_CART_OK);
    CHECK_EQ(cart.rom_banks, 64);
    CHECK(cart.has_battery);
    gb_init(&g, &cart);

    CHECK_EQ(gb_bus_read(&g, 0x4000), 1);
    gb_bus_write(&g, 0x2000, 0x00); /* bank 0 is remapped to 1 */
    CHECK_EQ(gb_bus_read(&g, 0x4000), 1);
    gb_bus_write(&g, 0x2000, 0x1F);
    CHECK_EQ(gb_bus_read(&g, 0x4000), 0x1F);
    gb_bus_write(&g, 0x4000, 0x01); /* upper bits */
    CHECK_EQ(gb_bus_read(&g, 0x4000), 0x3F);
    gb_bus_write(&g, 0x2000, 0x20); /* only 5 bits: 0x20 -> 0 -> 1 */
    CHECK_EQ(gb_bus_read(&g, 0x4000), 0x21);
    CHECK_EQ(gb_bus_read(&g, 0x0000), 0x00);
    gb_bus_write(&g, 0x6000, 0x01); /* mode 1 also banks 0x0000-0x3FFF */
    CHECK_EQ(gb_bus_read(&g, 0x0000), 0x20);

    gb_bus_write(&g, 0xA000, 0x55); /* RAM disabled by default */
    CHECK_EQ(gb_bus_read(&g, 0xA000), 0xFF);
    gb_bus_write(&g, 0x0000, 0x0A);
    gb_bus_write(&g, 0xA000, 0x55); /* mode 1: RAM bank 1 */
    CHECK_EQ(gb_bus_read(&g, 0xA000), 0x55);
    gb_bus_write(&g, 0x4000, 0x00);
    CHECK_EQ(gb_bus_read(&g, 0xA000), 0x00);
    gb_bus_write(&g, 0x4000, 0x01);
    CHECK_EQ(gb_bus_read(&g, 0xA000), 0x55);

    gb_cart_free(&cart);
    free(rom);
}

static void test_cart_errors(void)
{
    gb_cart cart;
    size_t size;
    uint8_t *rom = make_rom(0x22, 0, 0, &size); /* MBC7: unsupported */

    CHECK_EQ(gb_cart_init(&cart, rom, 0x100), GB_CART_ERR_TOO_SMALL);
    CHECK_EQ(gb_cart_init(&cart, rom, size), GB_CART_ERR_UNSUPPORTED_MAPPER);
    free(rom);
}

/* -------------------------------------------------------------- serial */

static void collect(void *user, uint8_t byte)
{
    char *buf = user;
    buf[strlen(buf)] = (char)byte;
}

static void test_serial_hook(void)
{
    gb_cart cart;
    size_t size;
    uint8_t *rom = make_rom(0x00, 0, 0, &size); /* all NOPs in bank 0 */
    char out[8] = { 0 };

    CHECK_EQ(gb_cart_init(&cart, rom, size), GB_CART_OK);
    gb_init(&g, &cart);
    gb_set_serial_sink(&g, collect, out);
    g.iflag = 0;

    gb_bus_write(&g, 0xFF01, 'O');
    gb_bus_write(&g, 0xFF02, 0x81);
    CHECK(strcmp(out, "O") == 0);
    CHECK_EQ(gb_bus_read(&g, 0xFF02), 0xFF); /* transfer in progress */

    gb_run(&g, 4092);
    CHECK_EQ(g.iflag & IRQ_SERIAL, 0);
    gb_run(&g, 4);
    CHECK_EQ(g.iflag & IRQ_SERIAL, IRQ_SERIAL);
    CHECK_EQ(gb_bus_read(&g, 0xFF02), 0x7F);
    CHECK_EQ(gb_bus_read(&g, 0xFF01), 0xFF);

    gb_bus_write(&g, 0xFF01, 'K');
    gb_bus_write(&g, 0xFF02, 0x80); /* external clock: nothing is sent */
    CHECK(strcmp(out, "O") == 0);

    gb_cart_free(&cart);
    free(rom);
}

static void test_clock(void)
{
    gb_cart cart;
    size_t size;
    uint8_t *rom = make_rom(0x00, 0, 0, &size);

    CHECK_EQ(gb_cart_init(&cart, rom, size), GB_CART_OK);
    gb_init(&g, &cart);
    g.iflag = 0;

    gb_step(&g); /* NOP */
    CHECK_EQ(g.cycles, 4);
    CHECK_EQ(g.cpu.pc, 0x0101);

    /* One frame of NOPs: LY wraps once and VBlank is requested once. */
    gb_run(&g, GB_TCYCLES_PER_FRAME - 4);
    CHECK_EQ(g.cycles, GB_TCYCLES_PER_FRAME);
    CHECK_EQ(g.ppu.frames, 1);
    CHECK_EQ(gb_bus_read(&g, 0xFF44), 0);
    CHECK_EQ(g.iflag & IRQ_VBLANK, IRQ_VBLANK);

    gb_cart_free(&cart);
    free(rom);
}

int main(void)
{
    RUN(test_timer_rates);
    RUN(test_timer_overflow_delay);
    RUN(test_timer_glitches);
    RUN(test_memory_map);
    RUN(test_mbc1);
    RUN(test_cart_errors);
    RUN(test_serial_hook);
    RUN(test_clock);
    return TEST_SUMMARY();
}
