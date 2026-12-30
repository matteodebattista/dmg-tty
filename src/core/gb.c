#include "core/gb.h"

#include <string.h>

#include "core/irq.h"

/*
 * OAM DMA: copies 0xXX00-0xXX9F to OAM, one byte per M-cycle. It writes OAM
 * directly, bypassing the PPU mode lock.
 *
 * Timing, with the write to 0xFF46 in M-cycle X:
 *   X+1          start-up delay, OAM still accessible
 *   X+2..X+161   160 bytes transferred, CPU sees 0xFF in OAM
 * A write while a transfer is running restarts it with the same delay, the
 * old transfer keeps going (and blocking) during that cycle.
 *
 * Simplification: only OAM is hidden from the CPU. On hardware the other
 * buses conflict too, which is why games run their DMA routine from HRAM.
 */
static void dma_tick(gb *g)
{
    g->dma_blocking = false;
    if (g->dma_active) {
        /* Sources above 0xDFFF read the WRAM mirror. */
        uint16_t src = (uint16_t)(g->dma_source << 8 | g->dma_index);
        if (src >= 0xE000)
            src = (uint16_t)(src - 0x2000);
        g->ppu.oam[g->dma_index] =
            src >= 0x8000 && src < 0xA000 ? g->ppu.vram[src - 0x8000] : gb_bus_read(g, src);
        g->dma_blocking = true;
        if (++g->dma_index == 0xA0)
            g->dma_active = false;
    }
    if (g->dma_starting) {
        g->dma_starting = false;
        g->dma_active = true;
        g->dma_source = g->dma;
        g->dma_index = 0;
    }
}

/* Advances everything but the CPU by one M-cycle. */
static void gb_tick(gb *g)
{
    g->cycles += 4;
    g->iflag |= gb_timer_tick(&g->timer);
    g->iflag |= gb_serial_tick(&g->serial, 4);
    g->iflag |= gb_ppu_tick(&g->ppu, 4);
    dma_tick(g);
    if (g->cart->ops->tick)
        g->cart->ops->tick(g->cart, 4);
}

/*
 * CPU bus glue. Hardware state is advanced BEFORE the access, i.e. the
 * access is modelled at the end of its M-cycle. Timer/PPU edge cases depend
 * on this order being the same everywhere.
 */
static uint8_t cpu_read(void *ctx, uint16_t addr)
{
    gb *g = ctx;
    gb_tick(g);
    return gb_bus_read(g, addr);
}

static void cpu_write(void *ctx, uint16_t addr, uint8_t value)
{
    gb *g = ctx;
    gb_tick(g);
    gb_bus_write(g, addr, value);
}

static void cpu_idle(void *ctx)
{
    gb_tick(ctx);
}

static uint8_t cpu_irq_pending(void *ctx)
{
    const gb *g = ctx;
    return g->ie & g->iflag & IRQ_MASK;
}

static void cpu_irq_ack(void *ctx, unsigned bit)
{
    gb *g = ctx;
    g->iflag &= (uint8_t)~(1u << bit);
}

static void cpu_stop(void *ctx)
{
    gb *g = ctx;
    gb_timer_write(&g->timer, 0xFF04, 0);
}

/* Sound registers NR10-NR52 (0xFF10-0xFF26) as the boot ROM leaves them. */
static const uint8_t apu_boot[0x17] = {
    0x80, 0xBF, 0xF3, 0xFF, 0xBF, 0xFF, 0x3F, 0x00, 0xFF, 0xBF, 0x7F, 0xFF,
    0x9F, 0xFF, 0xBF, 0xFF, 0xFF, 0x00, 0x00, 0xBF, 0x77, 0xF3, 0xF1
};

void gb_init(gb *g, gb_cart *cart)
{
    memset(g, 0, sizeof *g); /* also detaches any serial sink */
    g->cart = cart;

    g->cpu.bus.ctx = g;
    g->cpu.bus.read = cpu_read;
    g->cpu.bus.write = cpu_write;
    g->cpu.bus.idle = cpu_idle;
    g->cpu.bus.irq_pending = cpu_irq_pending;
    g->cpu.bus.irq_ack = cpu_irq_ack;
    g->cpu.bus.stop = cpu_stop;
    sm83_reset(&g->cpu);

    gb_timer_reset(&g->timer);
    gb_serial_reset(&g->serial);
    gb_ppu_reset(&g->ppu);

    g->iflag = IRQ_VBLANK; /* left pending by the boot ROM */
    g->ie = 0x00;
    g->joyp = 0x00; /* both button groups selected: reads 0xCF */
    g->dma = 0xFF;
    memcpy(&g->io[0x10], apu_boot, sizeof apu_boot);
}

void gb_step(gb *g)
{
    sm83_step(&g->cpu);
}

void gb_run(gb *g, uint64_t tcycles)
{
    const uint64_t target = g->cycles + tcycles;
    while (g->cycles < target)
        sm83_step(&g->cpu);
}

void gb_set_serial_sink(gb *g, gb_serial_sink sink, void *user)
{
    g->serial.sink = sink;
    g->serial.sink_user = user;
}

/* Low nibble of JOYP: 0 = pressed, for the button groups currently selected. */
static uint8_t joyp_lines(const gb *g)
{
    uint8_t lines = 0x0F;

    if (!(g->joyp & 0x10))
        lines &= (uint8_t)~(g->buttons & 0x0F);
    if (!(g->joyp & 0x20))
        lines &= (uint8_t)~(g->buttons >> 4);
    return lines;
}

uint8_t gb_joyp_read(const gb *g)
{
    return (uint8_t)(0xC0 | (g->joyp & 0x30) | joyp_lines(g));
}

/* The joypad interrupt fires when any selected line goes from high to low. */
void gb_joyp_update(gb *g, uint8_t select, uint8_t buttons)
{
    const uint8_t before = joyp_lines(g);

    g->joyp = select & 0x30;
    g->buttons = buttons;
    if (before & (uint8_t)~joyp_lines(g))
        g->iflag |= IRQ_JOYPAD;
}

void gb_set_buttons(gb *g, uint8_t buttons)
{
    gb_joyp_update(g, g->joyp, buttons);
}

const uint8_t *gb_framebuffer(const gb *g)
{
    return g->ppu.fb;
}
