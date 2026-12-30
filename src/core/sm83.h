#ifndef DMG_CORE_SM83_H
#define DMG_CORE_SM83_H

/*
 * Sharp SM83 (a.k.a. LR35902) CPU core.
 *
 * The CPU knows nothing about the Game Boy: it only talks to an `sm83_bus`.
 * Every callback except irq_pending/irq_ack/stop represents exactly ONE
 * M-cycle (4 T-cycles) of machine time. The CPU never counts cycles itself:
 * the bus owner advances the rest of the hardware inside those callbacks, so
 * timing is correct *within* an instruction, not just at its boundaries.
 */

#include <stdbool.h>
#include <stdint.h>

enum {
    SM83_FLAG_Z = 0x80,
    SM83_FLAG_N = 0x40,
    SM83_FLAG_H = 0x20,
    SM83_FLAG_C = 0x10
};

typedef struct sm83_bus {
    void *ctx;
    /* One M-cycle with a memory read. */
    uint8_t (*read)(void *ctx, uint16_t addr);
    /* One M-cycle with a memory write. */
    void (*write)(void *ctx, uint16_t addr, uint8_t value);
    /* One internal M-cycle with no bus access. */
    void (*idle)(void *ctx);
    /* Returns IE & IF (bits 0-4). Takes no machine time. */
    uint8_t (*irq_pending)(void *ctx);
    /* Clears bit `bit` (0-4) of IF. Takes no machine time. */
    void (*irq_ack)(void *ctx, unsigned bit);
    /* Optional (may be NULL): STOP was executed (resets DIV on hardware). */
    void (*stop)(void *ctx);
} sm83_bus;

typedef struct sm83 {
    uint8_t a, f, b, c, d, e, h, l;
    uint16_t sp, pc;

    bool ime;           /* interrupt master enable */
    bool ime_scheduled; /* EI executed: IME rises after the next instruction */
    bool halted;
    bool halt_bug;      /* next opcode fetch does not increment PC */
    bool stopped;
    bool locked;        /* illegal opcode executed: CPU hangs until reset */

    sm83_bus bus;
} sm83;

/* Sets registers to the state the DMG boot ROM leaves behind (PC=0x0100). */
void sm83_reset(sm83 *cpu);

/*
 * Runs one "step": a full instruction, an interrupt dispatch (5 M-cycles),
 * or a single idle M-cycle while halted/stopped/locked.
 */
void sm83_step(sm83 *cpu);

#endif
