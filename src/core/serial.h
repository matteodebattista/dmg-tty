#ifndef DMG_CORE_SERIAL_H
#define DMG_CORE_SERIAL_H

/*
 * Serial port SB/SC (0xFF01-0xFF02) with no link partner attached.
 *
 * The `sink` hook is the test-ROM channel: Blargg's ROMs print their report
 * by shifting characters out with the internal clock.
 */

#include <stdbool.h>
#include <stdint.h>

typedef void (*gb_serial_sink)(void *user, uint8_t byte);

typedef struct gb_serial {
    uint8_t sb, sc;
    unsigned remaining; /* T-cycles left in the running transfer, 0 = idle */
    gb_serial_sink sink;
    void *sink_user;
} gb_serial;

/* Post-boot-ROM state. Leaves the sink untouched. */
void gb_serial_reset(gb_serial *s);

/* Advances `tcycles` T-cycles. Returns IRQ bits to raise. */
uint8_t gb_serial_tick(gb_serial *s, unsigned tcycles);

uint8_t gb_serial_read(const gb_serial *s, uint16_t addr);
void gb_serial_write(gb_serial *s, uint16_t addr, uint8_t value);

#endif
