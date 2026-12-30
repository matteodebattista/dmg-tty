#ifndef DMG_TTY_TERM_H
#define DMG_TTY_TERM_H

/*
 * Platform layer of the terminal frontend. Everything OS-specific lives
 * behind this header (term_win32.c / term_posix.c); the rest of the
 * frontend is portable C that produces and consumes plain bytes.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Keys: printable ASCII is reported as its lowercase character. */
enum {
    TERM_KEY_UP = 256,
    TERM_KEY_DOWN,
    TERM_KEY_LEFT,
    TERM_KEY_RIGHT,
    TERM_KEY_ENTER,
    TERM_KEY_BACKSPACE,
    TERM_KEY_QUIT /* Ctrl+C or a termination request */
};

typedef enum term_action {
    TERM_PRESS,   /* key went down (the platform will also report the release) */
    TERM_RELEASE, /* key went up */
    /*
     * A character arrived and that is all we know: classic terminals report
     * no key-up at all, and a held key is just the OS key-repeat stream.
     * The consumer has to synthesise the release (see input.c).
     */
    TERM_TAP
} term_action;

typedef struct term_event {
    int key;
    term_action action;
} term_event;

/*
 * Enters raw mode and the alternate screen, hides the cursor. Returns false
 * when stdin is not an interactive terminal: output still works, input does
 * not (useful for redirected/test runs).
 */
bool term_init(void);

/* Restores everything term_init changed. Safe to call more than once. */
void term_shutdown(void);

/* Current size in character cells (a sane default if it cannot be known). */
void term_size(int *cols, int *rows);

/* Colour depth the terminal is believed to support: 24, 8 or 4 bits. */
int term_color_bits(void);

/* Non-blocking: returns the number of events stored in `events`. */
int term_poll(term_event *events, int cap);

/* Writes the whole buffer with as few system calls as possible. */
void term_write(const char *buf, size_t len);

/* Monotonic clock and sleep. */
uint64_t term_now_ns(void);
void term_sleep_ns(uint64_t ns);

#endif
