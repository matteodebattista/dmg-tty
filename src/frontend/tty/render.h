#ifndef DMG_TTY_RENDER_H
#define DMG_TTY_RENDER_H

/*
 * Framebuffer -> ANSI escape stream.
 *
 * Each character cell shows two vertically stacked pixels using U+2580
 * (upper half block): the foreground colour paints the top pixel and the
 * background colour the bottom one, so 144 lines need only 72 rows.
 *
 * The renderer never touches the terminal: it appends to an in-memory
 * buffer that the caller sends with ONE write per frame, which is what
 * prevents tearing and flicker.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum render_color {
    RENDER_TRUECOLOR, /* 24-bit SGR 38;2 / 48;2 */
    RENDER_256,       /* xterm palette, SGR 38;5 / 48;5 */
    RENDER_16         /* the four greys of the basic ANSI palette */
} render_color;

typedef struct renderer {
    render_color color;
    int cols, rows;       /* terminal size in cells */
    int out_w, out_h;     /* image size in pixels (out_h is even) */
    int off_x, off_y;     /* top-left cell of the image */
    uint8_t *prev;        /* last drawn cells, out_w * (out_h / 2) */
    uint8_t *row;         /* scratch row */
    bool full;            /* next frame must clear and redraw everything */
    char status[160];
    bool status_dirty;
    char *buf;
    size_t len, cap;
} renderer;

void render_init(renderer *r, render_color color);
void render_free(renderer *r);

/* Recomputes the layout. Call at start-up and whenever the terminal size changes. */
void render_resize(renderer *r, int cols, int rows);

/* Starts a new output buffer. */
void render_begin(renderer *r);

/* Appends the cells that changed since the previous frame. */
void render_frame(renderer *r, const uint8_t *fb);

/* One line of text on the last row; only emitted when it changes. */
void render_status(renderer *r, const char *text);

/* Draws text lines over the top-left corner (debug overlay). */
void render_overlay(renderer *r, const char *const *lines, int count);

/* Forces a clear + full redraw on the next frame. */
void render_invalidate(renderer *r);

#endif
