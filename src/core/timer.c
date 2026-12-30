#include "core/timer.h"

#include "core/irq.h"

/* Output of the "TAC multiplexer AND enable" circuit. */
static bool timer_signal(uint16_t div, uint8_t tac)
{
    /* TAC clock select: 00 = 4096 Hz, 01 = 262144 Hz, 10 = 65536, 11 = 16384 */
    static const uint16_t bit_mask[4] = { 1u << 9, 1u << 3, 1u << 5, 1u << 7 };
    return (tac & 0x04) && (div & bit_mask[tac & 0x03]);
}

/*
 * Every change of DIV or TAC goes through here so that a falling edge of the
 * signal always increments TIMA, whatever caused it.
 */
static void timer_update(gb_timer *t, uint16_t new_div, uint8_t new_tac)
{
    const bool before = timer_signal(t->div, t->tac);
    const bool after = timer_signal(new_div, new_tac);

    t->div = new_div;
    t->tac = new_tac;
    if (before && !after && ++t->tima == 0)
        t->overflow_pending = true;
}

void gb_timer_reset(gb_timer *t)
{
    /*
     * Hardware has 0xABCC here when the first cartridge opcode is fetched.
     * Our clock ticks before each bus access, so we start one M-cycle short
     * (checked against Mooneye's boot_div-dmgABCmgb).
     */
    t->div = 0xABCC - 4;
    t->tima = 0x00;
    t->tma = 0x00;
    t->tac = 0x00;
    t->overflow_pending = false;
    t->reloading = false;
}

uint8_t gb_timer_tick(gb_timer *t)
{
    uint8_t irq = 0;

    /*
     * Overflow is delayed by one M-cycle: TIMA reads 0x00 during the cycle
     * it wraps, then TMA is loaded and the interrupt is requested.
     */
    t->reloading = false;
    if (t->overflow_pending) {
        t->overflow_pending = false;
        t->tima = t->tma;
        t->reloading = true;
        irq = IRQ_TIMER;
    }

    /*
     * +4 in one go is exact: the lowest selectable bit is bit 3, which can
     * change at most once per M-cycle.
     */
    timer_update(t, (uint16_t)(t->div + 4), t->tac);
    return irq;
}

uint8_t gb_timer_read(const gb_timer *t, uint16_t addr)
{
    switch (addr) {
    case 0xFF04: return (uint8_t)(t->div >> 8);
    case 0xFF05: return t->tima;
    case 0xFF06: return t->tma;
    default: return (uint8_t)(t->tac | 0xF8);
    }
}

void gb_timer_write(gb_timer *t, uint16_t addr, uint8_t value)
{
    switch (addr) {
    case 0xFF04: /* any write resets the whole counter */
        timer_update(t, 0, t->tac);
        break;
    case 0xFF05:
        /* Ignored during the reload cycle; cancels a pending reload. */
        if (!t->reloading) {
            t->tima = value;
            t->overflow_pending = false;
        }
        break;
    case 0xFF06:
        t->tma = value;
        if (t->reloading)
            t->tima = value;
        break;
    default:
        timer_update(t, t->div, (uint8_t)(value & 0x07));
        break;
    }
}
