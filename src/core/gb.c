#include "core/gb.h"

#include <string.h>

#include "core/irq.h"

/* Advances everything but the CPU by one M-cycle. */
static void gb_tick(gb *g)
{
    g->cycles += 4;
    g->iflag |= gb_timer_tick(&g->timer);
    g->iflag |= gb_serial_tick(&g->serial, 4);
    g->iflag |= gb_ppu_tick(&g->ppu, 4);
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
    g->joyp = 0x30;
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
