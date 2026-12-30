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

/* ------------------------------------------------------------- key map */

static const char *const button_names[INPUT_BUTTONS] = {
    "right", "left", "up", "down", "a", "b", "select", "start"
};

void input_keymap_default(input_keymap *map)
{
    static const input_keymap defaults = { {
        { 'd', TERM_KEY_RIGHT }, { 'a', TERM_KEY_LEFT }, { 'w', TERM_KEY_UP },
        { 's', TERM_KEY_DOWN }, { 'x', 0 }, { 'z', 0 },
        { TERM_KEY_BACKSPACE, 0 }, { TERM_KEY_ENTER, 0 }
    } };
    *map = defaults;
}

static int parse_key(const char *name)
{
    static const struct { const char *name; int key; } named[] = {
        { "up", TERM_KEY_UP }, { "down", TERM_KEY_DOWN }, { "left", TERM_KEY_LEFT },
        { "right", TERM_KEY_RIGHT }, { "enter", TERM_KEY_ENTER },
        { "backspace", TERM_KEY_BACKSPACE }, { "space", ' ' }
    };
    size_t i;

    for (i = 0; i < sizeof named / sizeof named[0]; i++)
        if (strcmp(name, named[i].name) == 0)
            return named[i].key;
    if (name[0] > 0x20 && name[0] < 0x7F && name[1] == '\0')
        return name[0] >= 'A' && name[0] <= 'Z' ? name[0] - 'A' + 'a' : name[0];
    return 0;
}

bool input_keymap_bind(input_keymap *map, const char *spec, const char *reserved)
{
    const char *eq = strchr(spec, '=');
    int button, key, b, k;

    if (!eq)
        return false;
    for (button = 0; button < INPUT_BUTTONS; button++)
        if (strlen(button_names[button]) == (size_t)(eq - spec) &&
            strncmp(spec, button_names[button], (size_t)(eq - spec)) == 0)
            break;
    key = parse_key(eq + 1);
    if (button == INPUT_BUTTONS || key == 0)
        return false;
    if (key < 256 && reserved && strchr(reserved, key))
        return false;

    /* A key drives one button only: take it away from whoever had it. */
    for (b = 0; b < INPUT_BUTTONS; b++)
        for (k = 0; k < 2; k++)
            if (map->keys[b][k] == key)
                map->keys[b][k] = 0;
    map->keys[button][0] = key;
    map->keys[button][1] = 0;
    return true;
}

int input_keymap_lookup(const input_keymap *map, int key)
{
    int b;

    if (key == 0)
        return -1;
    for (b = 0; b < INPUT_BUTTONS; b++)
        if (map->keys[b][0] == key || map->keys[b][1] == key)
            return b;
    return -1;
}

/* ------------------------------------------------------- button state */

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
