#ifndef DMG_TTY_INPUT_H
#define DMG_TTY_INPUT_H

/*
 * Turns key events into a Game Boy button mask. Pure logic with an injected
 * clock, so it is unit-testable without a terminal.
 */

#include <stdbool.h>
#include <stdint.h>

#include "frontend/tty/term.h"

#define INPUT_BUTTONS 8

typedef struct input_state {
    bool held[INPUT_BUTTONS];          /* from TERM_PRESS / TERM_RELEASE */
    uint64_t tap_until[INPUT_BUTTONS]; /* from TERM_TAP: pressed until then */
    uint64_t tap_hold_ns;
} input_state;

/*
 * `tap_hold_ns`: how long a button stays down after a TERM_TAP. It must be
 * longer than the terminal's key-repeat interval (typically 25-40 ms) so a
 * held key does not flicker, and short enough that a quick tap is not felt
 * as a long press. 100 ms is a good default.
 */
void input_init(input_state *in, uint64_t tap_hold_ns);

/* `button` is a bit index into the GB_BTN_* mask (0 = right .. 7 = start). */
void input_event(input_state *in, int button, term_action action, uint64_t now_ns);

/* GB_BTN_* mask at time `now_ns`. Opposite d-pad directions cancel out. */
uint8_t input_buttons(const input_state *in, uint64_t now_ns);

#endif
