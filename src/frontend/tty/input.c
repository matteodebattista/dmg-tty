#include "frontend/tty/input.h"

#include <string.h>

/*
 * The key-release problem.
 *
 * Where the platform reports key-up (Windows console), PRESS/RELEASE map
 * straight to the button state. A byte-stream terminal gives us only this
 * for a held key:
 *
 *     t=0      'd'            first character
 *     t=~400ms 'd'            OS repeat delay, nothing in between
 *     +30ms    'd' 'd' 'd'... repeat rate
 *
 * Each character extends the "pressed until" deadline by tap_hold_ns. Once
 * the repeat stream is flowing the button stays solidly down, and it is
 * released tap_hold_ns after the last character. The gap between the first
 * character and the start of the repeat cannot be closed without making
 * every tap last as long as the repeat delay; we choose short taps.
 */

void input_init(input_state *in, uint64_t tap_hold_ns)
{
    memset(in, 0, sizeof *in);
    in->tap_hold_ns = tap_hold_ns;
}

void input_event(input_state *in, int button, term_action action, uint64_t now_ns)
{
    if (button < 0 || button >= INPUT_BUTTONS)
        return;
    switch (action) {
    case TERM_PRESS: /* key repeat re-sends PRESS: harmless */
        in->held[button] = true;
        break;
    case TERM_RELEASE:
        in->held[button] = false;
        break;
    case TERM_TAP:
        in->tap_until[button] = now_ns + in->tap_hold_ns;
        break;
    }
}

uint8_t input_buttons(const input_state *in, uint64_t now_ns)
{
    uint8_t mask = 0;
    int i;

    for (i = 0; i < INPUT_BUTTONS; i++)
        if (in->held[i] || now_ns < in->tap_until[i])
            mask |= (uint8_t)(1u << i);

    /* A real d-pad cannot press both ends of an axis; some games misbehave. */
    if ((mask & 0x03) == 0x03)
        mask &= (uint8_t)~0x03;
    if ((mask & 0x0C) == 0x0C)
        mask &= (uint8_t)~0x0C;
    return mask;
}
