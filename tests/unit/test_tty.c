/* Terminal frontend logic that needs no terminal: renderer and input. */

#include <string.h>

#include "frontend/tty/input.h"
#include "frontend/tty/render.h"
#include "test.h"

#define MS 1000000ull

static uint8_t fb[160 * 144];

static bool contains(const renderer *r, const char *needle)
{
    const size_t n = strlen(needle);
    size_t i;

    for (i = 0; i + n <= r->len; i++)
        if (memcmp(r->buf + i, needle, n) == 0)
            return true;
    return false;
}

static size_t count(const renderer *r, const char *needle)
{
    const size_t n = strlen(needle);
    size_t i, hits = 0;

    for (i = 0; i + n <= r->len; i++)
        if (memcmp(r->buf + i, needle, n) == 0)
            hits++;
    return hits;
}

static void draw(renderer *r)
{
    render_begin(r);
    render_frame(r, fb);
}

static void test_render_layout(void)
{
    renderer r;

    render_init(&r, RENDER_TRUECOLOR);
    render_resize(&r, 160, 73); /* exact fit: 72 rows of image + status */
    CHECK_EQ(r.out_w, 160);
    CHECK_EQ(r.out_h, 144);
    CHECK_EQ(r.off_x, 0);
    CHECK_EQ(r.off_y, 0);

    render_resize(&r, 400, 200); /* integer upscale, centred */
    CHECK_EQ(r.out_w, 320);
    CHECK_EQ(r.out_h, 288);
    CHECK_EQ(r.off_x, 40);

    render_resize(&r, 80, 60); /* width-limited downscale keeps 10:9 */
    CHECK_EQ(r.out_w, 80);
    CHECK_EQ(r.out_h, 72);

    render_resize(&r, 200, 25); /* height-limited */
    CHECK_EQ(r.out_h, 48);
    CHECK_EQ(r.out_w, 53);

    render_resize(&r, 1, 1); /* nothing fits: must not crash */
    CHECK_EQ(r.out_w, 0);
    draw(&r);
    render_free(&r);
}

static void test_render_diff(void)
{
    renderer r;

    memset(fb, 0, sizeof fb);
    render_init(&r, RENDER_TRUECOLOR);
    render_resize(&r, 160, 73);

    draw(&r); /* first frame: clear + every row */
    CHECK(contains(&r, "\x1b[2J"));
    CHECK_EQ(count(&r, "H"), 72);
    /* A blank screen is 72 rows of spaces with one colour change each. */
    CHECK_EQ(count(&r, "\x1b[48;2;224;248;208m"), 72);
    CHECK_EQ(count(&r, "\xE2\x96\x80"), 0);

    draw(&r); /* identical frame: nothing to send */
    CHECK_EQ(r.len, 0);

    fb[5 * 160 + 3] = 3; /* one dark pixel on an odd line: bottom half of row 3 */
    draw(&r);
    CHECK(contains(&r, "\x1b[3;1H"));
    CHECK_EQ(count(&r, "H"), 1);
    CHECK_EQ(count(&r, "\xE2\x96\x80"), 1);
    CHECK(contains(&r, "\x1b[38;2;224;248;208;48;2;8;24;32m\xE2\x96\x80"));
    CHECK(!contains(&r, "\x1b[2J"));

    render_invalidate(&r);
    draw(&r);
    CHECK(contains(&r, "\x1b[2J"));
    CHECK_EQ(count(&r, "H"), 72);
    render_free(&r);
}

static void test_render_colors_and_status(void)
{
    renderer r;
    const char *lines[1] = { "overlay" };

    memset(fb, 0, sizeof fb);
    fb[0] = 2;
    render_init(&r, RENDER_256);
    render_resize(&r, 160, 73);
    draw(&r);
    CHECK(contains(&r, "\x1b[38;5;23;48;5;194m"));
    render_free(&r);

    render_init(&r, RENDER_16);
    render_resize(&r, 160, 73);
    draw(&r);
    CHECK(contains(&r, "\x1b[90;107m"));

    render_status(&r, "hello");
    CHECK(contains(&r, "\x1b[73;1H\x1b[0mhello\x1b[K"));
    render_begin(&r);
    render_status(&r, "hello"); /* unchanged: not re-sent */
    CHECK_EQ(r.len, 0);
    render_status(&r, "bye");
    CHECK(contains(&r, "bye"));

    /* The overlay forces the rows it covers to be repainted. */
    draw(&r);
    render_overlay(&r, lines, 1);
    CHECK(contains(&r, "overlay"));
    draw(&r);
    CHECK(contains(&r, "\x1b[1;1H"));
    CHECK_EQ(count(&r, "H"), 1);
    render_free(&r);
}

static void test_input_press_release(void)
{
    input_state in;

    input_init(&in, 100 * MS);
    input_event(&in, 4, TERM_PRESS, 0);
    input_event(&in, 4, TERM_PRESS, 30 * MS); /* auto-repeat */
    CHECK_EQ(input_buttons(&in, 10000 * MS), 0x10); /* held with no timeout */
    input_event(&in, 4, TERM_RELEASE, 10000 * MS);
    CHECK_EQ(input_buttons(&in, 10000 * MS), 0x00);
    input_event(&in, 99, TERM_PRESS, 0); /* out of range: ignored */
    CHECK_EQ(input_buttons(&in, 0), 0x00);
}

static void test_input_tap(void)
{
    input_state in;
    uint64_t t;

    input_init(&in, 100 * MS);
    input_event(&in, 0, TERM_TAP, 1000 * MS);
    CHECK_EQ(input_buttons(&in, 1050 * MS), 0x01);
    CHECK_EQ(input_buttons(&in, 1100 * MS), 0x00); /* released after the hold */

    /* A 33 ms repeat stream keeps the button down without flicker. */
    for (t = 2000 * MS; t < 3000 * MS; t += 33 * MS) {
        input_event(&in, 0, TERM_TAP, t);
        CHECK_EQ(input_buttons(&in, t + 32 * MS), 0x01);
    }
    CHECK_EQ(input_buttons(&in, t + 100 * MS), 0x00);
}

static void test_input_opposites(void)
{
    input_state in;

    input_init(&in, 100 * MS);
    input_event(&in, 0, TERM_PRESS, 0); /* right */
    input_event(&in, 1, TERM_PRESS, 0); /* left */
    input_event(&in, 2, TERM_PRESS, 0); /* up */
    CHECK_EQ(input_buttons(&in, 0), 0x04);
    input_event(&in, 3, TERM_PRESS, 0); /* down */
    CHECK_EQ(input_buttons(&in, 0), 0x00);
}

int main(void)
{
    RUN(test_render_layout);
    RUN(test_render_diff);
    RUN(test_render_colors_and_status);
    RUN(test_input_press_release);
    RUN(test_input_tap);
    RUN(test_input_opposites);
    return TEST_SUMMARY();
}
