#ifndef DMG_CORE_TIMER_H
#define DMG_CORE_TIMER_H

/*
 * DIV / TIMA / TMA / TAC (0xFF04-0xFF07).
 *
 * Modelled the way the hardware works: a free-running 16-bit counter whose
 * upper byte is DIV, and TIMA incrementing on the FALLING EDGE of one bit of
 * that counter ANDed with the TAC enable bit. All the well known quirks
 * (DIV write or TAC write bumping TIMA, 1 M-cycle reload delay) fall out of
 * this model instead of being special-cased.
 */

#include <stdbool.h>
#include <stdint.h>

typedef struct gb_timer {
    uint16_t div; /* internal counter, incremented every T-cycle */
    uint8_t tima, tma, tac;
    bool overflow_pending; /* TIMA wrapped: reads 0x00 for one M-cycle */
    bool reloading;        /* TMA was copied into TIMA during this M-cycle */
} gb_timer;

/* Post-boot-ROM state. */
void gb_timer_reset(gb_timer *t);

/* Advances one M-cycle (4 T-cycles). Returns IRQ bits to raise. */
uint8_t gb_timer_tick(gb_timer *t);

uint8_t gb_timer_read(const gb_timer *t, uint16_t addr);
void gb_timer_write(gb_timer *t, uint16_t addr, uint8_t value);

#endif
