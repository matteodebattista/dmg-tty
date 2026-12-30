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

/* Up to two keys per button (e.g. an arrow and a letter); 0 = unused. */
typedef struct input_keymap {
    int keys[INPUT_BUTTONS][2];
} input_keymap;

/* Arrows/WASD d-pad, X = A, Z = B, Enter = Start, Backspace = Select. */
void input_keymap_default(input_keymap *map);

/*
 * Applies one "BUTTON=KEY" binding, replacing every key of that button.
 * BUTTON: up down left right a b start select. KEY: a single character or
 * one of up down left right enter backspace space. Keys listed in
 * `reserved` (the frontend's command keys) are refused. Returns false and
 * leaves the map untouched if the spec is invalid.
 */
bool input_keymap_bind(input_keymap *map, const char *spec, const char *reserved);

/* Button bit index (0 = right .. 7 = start) bound to `key`, or -1. */
int input_keymap_lookup(const input_keymap *map, int key);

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
