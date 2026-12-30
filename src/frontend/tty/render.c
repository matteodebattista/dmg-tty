#include "frontend/tty/render.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FB_W 160
#define FB_H 144

/*
 * Shade palettes, lightest first. Each has 24-bit colours and hand-picked
 * xterm-256 equivalents (an automatic nearest match loses the tint).
 */
static const struct {
    const char *name;
    uint8_t rgb[4][3];
    uint8_t xterm[4];
} palettes[RENDER_PALETTES] = {
    { "green", { { 224, 248, 208 }, { 136, 192, 112 }, { 52, 104, 86 }, { 8, 24, 32 } },
      { 194, 107, 23, 16 } },
    { "gray", { { 255, 255, 255 }, { 170, 170, 170 }, { 85, 85, 85 }, { 0, 0, 0 } },
      { 231, 248, 240, 16 } },
    { "dmg", { { 155, 188, 15 }, { 139, 172, 15 }, { 48, 98, 48 }, { 15, 56, 15 } },
      { 142, 106, 22, 16 } },
    { "pocket", { { 196, 207, 161 }, { 139, 149, 109 }, { 77, 83, 60 }, { 31, 31, 31 } },
      { 187, 101, 239, 234 } }
};

/* ------------------------------------------------------------ buffer */

static void put(renderer *r, const char *data, size_t n)
{
    if (r->len + n > r->cap) {
        size_t cap = r->cap ? r->cap * 2 : 1u << 16;
        char *grown;
        while (cap < r->len + n)
            cap *= 2;
        grown = realloc(r->buf, cap);
        if (!grown)
            return; /* drop output rather than crash: next frame retries */
        r->buf = grown;
        r->cap = cap;
    }
    memcpy(r->buf + r->len, data, n);
    r->len += n;
}

static void puts_(renderer *r, const char *s)
{
    put(r, s, strlen(s));
}

/* Text is clipped to the row: a wrapped line would scroll the whole screen. */
static void put_clipped(renderer *r, const char *text)
{
    const size_t max = r->cols > 1 ? (size_t)r->cols - 1 : 0;
    size_t n = strlen(text);
    put(r, text, n < max ? n : max);
}

static void move_to(renderer *r, int row, int col)
{
    char seq[32];
    const int n = snprintf(seq, sizeof seq, "\x1b[%d;%dH", row, col);
    put(r, seq, (size_t)n);
}

/* ------------------------------------------------------------ layout */

const char *render_set_palette(renderer *r, int index)
{
    static const char *const ansi_fg[4] = { "97", "37", "90", "30" };
    static const char *const ansi_bg[4] = { "107", "47", "100", "40" };
    int i;

    r->palette = ((index % RENDER_PALETTES) + RENDER_PALETTES) % RENDER_PALETTES;
    for (i = 0; i < 4; i++) {
        const uint8_t *c = palettes[r->palette].rgb[i];
        const int x = palettes[r->palette].xterm[i];
        switch (r->color) {
        case RENDER_TRUECOLOR:
            snprintf(r->fg[i], sizeof r->fg[i], "38;2;%d;%d;%d", c[0], c[1], c[2]);
            snprintf(r->bg[i], sizeof r->bg[i], "48;2;%d;%d;%d", c[0], c[1], c[2]);
            break;
        case RENDER_256:
            snprintf(r->fg[i], sizeof r->fg[i], "38;5;%d", x);
            snprintf(r->bg[i], sizeof r->bg[i], "48;5;%d", x);
            break;
        default:
            snprintf(r->fg[i], sizeof r->fg[i], "%s", ansi_fg[i]);
            snprintf(r->bg[i], sizeof r->bg[i], "%s", ansi_bg[i]);
            break;
        }
    }
    r->full = true; /* every cell changes colour */
    return palettes[r->palette].name;
}

int render_palette_by_name(const char *name)
{
    int i;

    for (i = 0; i < RENDER_PALETTES; i++)
        if (strcmp(name, palettes[i].name) == 0)
            return i;
    return -1;
}

void render_init(renderer *r, render_color color)
{
    memset(r, 0, sizeof *r);
    r->color = color;
    render_set_palette(r, 0);
}

void render_free(renderer *r)
{
    free(r->prev);
    free(r->row);
    free(r->buf);
    memset(r, 0, sizeof *r);
}

void render_invalidate(renderer *r)
{
    r->full = true;
}

void render_resize(renderer *r, int cols, int rows)
{
    /* The last row is reserved for the status line. */
    const int avail_w = cols, avail_h = (rows - 1) * 2;
    int w, h;

    r->cols = cols;
    r->rows = rows;
    r->out_w = r->out_h = 0;
    free(r->prev);
    free(r->row);
    r->prev = r->row = NULL;
    r->full = true;
    if (avail_w < 2 || avail_h < 2)
        return;

    if (avail_w >= FB_W && avail_h >= FB_H) {
        /* Room to spare: integer scale keeps every pixel the same size. */
        int k = avail_w / FB_W;
        if (avail_h / FB_H < k)
            k = avail_h / FB_H;
        w = FB_W * k;
        h = FB_H * k;
    } else {
        /* Too small: shrink to fit, keeping the 10:9 aspect ratio. */
        w = avail_w;
        h = w * FB_H / FB_W;
        if (h > avail_h) {
            h = avail_h;
            w = h * FB_W / FB_H;
        }
        h &= ~1;
        if (w < 1 || h < 2)
            return;
    }
    r->out_w = w;
    r->out_h = h;
    r->off_x = (cols - w) / 2;
    r->off_y = (rows - 1 - h / 2) / 2;
    r->prev = malloc((size_t)w * (size_t)(h / 2));
    r->row = malloc((size_t)w);
    if (!r->prev || !r->row)
        r->out_w = r->out_h = 0;
}

/* ------------------------------------------------------------- frame */

void render_begin(renderer *r)
{
    r->len = 0;
    if (r->full) {
        puts_(r, "\x1b[0m\x1b[2J");
        r->status_dirty = true;
    }
}

void render_frame(renderer *r, const uint8_t *fb)
{
    int cy, cx;

    for (cy = 0; cy < r->out_h / 2; cy++) {
        /* Nearest-neighbour sampling: exact at integer scales. */
        const uint8_t *top = fb + (size_t)((2 * cy) * FB_H / r->out_h) * FB_W;
        const uint8_t *bot = fb + (size_t)((2 * cy + 1) * FB_H / r->out_h) * FB_W;
        uint8_t *prev = r->prev + (size_t)cy * (size_t)r->out_w;
        int cur_fg = -1, cur_bg = -1;

        for (cx = 0; cx < r->out_w; cx++) {
            const int sx = cx * FB_W / r->out_w;
            r->row[cx] = (uint8_t)((top[sx] & 3) << 2 | (bot[sx] & 3));
        }
        /* Row-level diff: unchanged rows cost zero bytes. */
        if (!r->full && memcmp(prev, r->row, (size_t)r->out_w) == 0)
            continue;
        memcpy(prev, r->row, (size_t)r->out_w);

        move_to(r, r->off_y + cy + 1, r->off_x + 1);
        for (cx = 0; cx < r->out_w; cx++) {
            const int t = r->row[cx] >> 2, b = r->row[cx] & 3;

            /* Colours are only re-sent when they change along the row. */
            if (t == b) {
                /* Solid cell: a space needs just the background colour. */
                if (cur_bg != b) {
                    puts_(r, "\x1b[");
                    puts_(r, r->bg[b]);
                    puts_(r, "m");
                    cur_bg = b;
                }
                put(r, " ", 1);
            } else {
                if (cur_fg != t || cur_bg != b) {
                    puts_(r, "\x1b[");
                    if (cur_fg != t) {
                        puts_(r, r->fg[t]);
                        if (cur_bg != b)
                            puts_(r, ";");
                    }
                    if (cur_bg != b)
                        puts_(r, r->bg[b]);
                    puts_(r, "m");
                    cur_fg = t;
                    cur_bg = b;
                }
                put(r, "\xE2\x96\x80", 3); /* U+2580 UPPER HALF BLOCK */
            }
        }
        puts_(r, "\x1b[0m");
    }
    r->full = false;
}

void render_status(renderer *r, const char *text)
{
    if (strncmp(r->status, text, sizeof r->status - 1) != 0) {
        snprintf(r->status, sizeof r->status, "%s", text);
        r->status_dirty = true;
    }
    if (!r->status_dirty || r->rows < 1)
        return;
    r->status_dirty = false;
    move_to(r, r->rows, 1);
    puts_(r, "\x1b[0m");
    put_clipped(r, r->status);
    puts_(r, "\x1b[K");
}

void render_overlay(renderer *r, const char *const *lines, int count)
{
    int i;

    for (i = 0; i < count && i < r->rows - 1; i++) {
        move_to(r, i + 1, 1);
        puts_(r, "\x1b[0;7m");
        put_clipped(r, lines[i]);
        puts_(r, "\x1b[0m");
        /* The image row underneath must be repainted on the next frame. */
        if (r->prev && i >= r->off_y && i < r->off_y + r->out_h / 2)
            r->prev[(size_t)(i - r->off_y) * (size_t)r->out_w] = 0xFF;
    }
}
