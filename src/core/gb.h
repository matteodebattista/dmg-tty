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

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/cart.h"
#include "core/ppu.h"
#include "core/serial.h"
#include "core/sm83.h"
#include "core/timer.h"

#define GB_CLOCK_HZ 4194304u
#define GB_TCYCLES_PER_FRAME 70224u /* 456 * 154 -> ~59.73 Hz */

/* Button bits for gb_set_buttons(): low nibble d-pad, high nibble actions. */
enum {
    GB_BTN_RIGHT  = 0x01,
    GB_BTN_LEFT   = 0x02,
    GB_BTN_UP     = 0x04,
    GB_BTN_DOWN   = 0x08,
    GB_BTN_A      = 0x10,
    GB_BTN_B      = 0x20,
    GB_BTN_SELECT = 0x40,
    GB_BTN_START  = 0x80
};

typedef struct gb {
    sm83 cpu;
    gb_cart *cart; /* borrowed, must outlive the gb */
    gb_timer timer;
    gb_serial serial;
    gb_ppu ppu;

    uint8_t wram[0x2000];
    uint8_t hram[0x7F];
    uint8_t io[0x80]; /* raw storage for registers with no model yet (APU) */

    uint8_t ie;    /* 0xFFFF */
    uint8_t iflag; /* 0xFF0F */
    uint8_t joyp;  /* 0xFF00 select bits */
    uint8_t buttons; /* GB_BTN_* mask, 1 = pressed */

    /* OAM DMA (0xFF46): one byte per M-cycle, 160 bytes. */
    uint8_t dma;        /* last value written */
    uint8_t dma_source; /* high byte of the running transfer's source */
    uint8_t dma_index;  /* next byte to copy */
    bool dma_active;
    bool dma_starting;  /* requested: the transfer (re)starts after one M-cycle */
    bool dma_blocking;  /* a byte was transferred this M-cycle: OAM is hidden */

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

/* Sets the full pad state (GB_BTN_* mask). Raises the joypad interrupt. */
void gb_set_buttons(gb *g, uint8_t buttons);

/* 160x144 shades (0 lightest .. 3 darkest), valid at any time. */
const uint8_t *gb_framebuffer(const gb *g);

/*
 * Save states: a snapshot of the machine, the mapper registers and the
 * cartridge RAM (not the ROM). The format is tied to this build (struct
 * layout, endianness): fine for save/load while playing, not an interchange
 * format. Loading requires the same ROM to be inserted.
 */
size_t gb_state_size(const gb *g);
size_t gb_state_save(const gb *g, uint8_t *buf, size_t cap); /* 0 on failure */
bool gb_state_load(gb *g, const uint8_t *buf, size_t len);

/*
 * Memory map access WITHOUT advancing the clock. Used by the CPU glue, and
 * directly by debuggers/tests to peek and poke.
 */
uint8_t gb_bus_read(const gb *g, uint16_t addr);
void gb_bus_write(gb *g, uint16_t addr, uint8_t value);

#endif
