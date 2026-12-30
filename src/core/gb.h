#ifndef DMG_CORE_GB_H
#define DMG_CORE_GB_H

/*
 * The machine: owns every component, the memory map and the clock.
 *
 * Clocking model ("CPU-driven catch-up at M-cycle granularity"): the CPU is
 * the only active component. Each of its bus callbacks first advances every
 * other component by 4 T-cycles (gb_tick), then performs the access. There
 * is no separate scheduler: a component takes part in the clock simply by
 * exposing `uint8_t xxx_tick(...)` that returns the IRQ bits it raises.
 *
 * The core is freestanding: no file I/O, no terminal, no global state.
 */

#include <stdint.h>

#include "core/cart.h"
#include "core/ppu.h"
#include "core/serial.h"
#include "core/sm83.h"
#include "core/timer.h"

#define GB_CLOCK_HZ 4194304u
#define GB_TCYCLES_PER_FRAME 70224u /* 456 * 154 -> ~59.73 Hz */

typedef struct gb {
    sm83 cpu;
    gb_cart *cart; /* borrowed, must outlive the gb */
    gb_timer timer;
    gb_serial serial;
    gb_ppu ppu;

    uint8_t vram[0x2000];
    uint8_t wram[0x2000];
    uint8_t oam[0xA0];
    uint8_t hram[0x7F];
    uint8_t io[0x80]; /* raw storage for registers with no model yet */

    uint8_t ie;    /* 0xFFFF */
    uint8_t iflag; /* 0xFF0F */
    uint8_t joyp;  /* 0xFF00 select bits */

    uint64_t cycles; /* T-cycles since power-on */
} gb;

/*
 * Powers on into the post-boot-ROM state. `g` keeps a pointer to itself
 * (CPU bus context): do not copy or move the struct afterwards.
 */
void gb_init(gb *g, gb_cart *cart);

/* One CPU step: an instruction, an interrupt dispatch or one idle M-cycle. */
void gb_step(gb *g);

/* Steps until at least `tcycles` more T-cycles have elapsed. */
void gb_run(gb *g, uint64_t tcycles);

void gb_set_serial_sink(gb *g, gb_serial_sink sink, void *user);

/*
 * Memory map access WITHOUT advancing the clock. Used by the CPU glue, and
 * directly by debuggers/tests to peek and poke.
 */
uint8_t gb_bus_read(const gb *g, uint16_t addr);
void gb_bus_write(gb *g, uint16_t addr, uint8_t value);

#endif
