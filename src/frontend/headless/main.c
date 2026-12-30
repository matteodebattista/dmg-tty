/*
 * dmg-headless: runs a ROM with no video/input and reports a test verdict.
 *
 * Verdict sources, in order of arrival:
 *   1. serial text ending in "Passed" / "Failed"   (Blargg, older ROMs)
 *   2. Blargg's memory protocol at 0xA000          (newer ROMs)
 *        A000 = status (0x80 running, 0x00 pass, else fail code)
 *        A001-A003 = signature DE B0 61, A004.. = zero-terminated text
 *   3. Mooneye protocol: the ROM executes LD B,B (0x40) with
 *        B,C,D,E,H,L = 3,5,8,13,21,34 on success, all 0x42 on failure
 *
 *   4. --expect-frame HASH: the final LCD picture (for visual tests such as
 *        dmg-acid2, which cannot check themselves)
 *
 * Exit code: 0 pass, 1 fail, 2 no verdict (timeout / CPU locked), 3 usage.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/gb.h"

enum { VERDICT_NONE = -1, VERDICT_PASS = 0, VERDICT_FAIL = 1 };

typedef struct runner {
    char text[1 << 16];
    size_t len;
    bool echo;
    int verdict;
} runner;

static bool ends_with(const runner *r, const char *suffix)
{
    const size_t n = strlen(suffix);
    return r->len >= n && memcmp(r->text + r->len - n, suffix, n) == 0;
}

static void on_serial(void *user, uint8_t byte)
{
    runner *r = user;

    if (r->len + 1 < sizeof r->text)
        r->text[r->len++] = (char)byte;
    if (r->echo) {
        fputc(byte, stdout);
        fflush(stdout);
    }
    if (r->verdict == VERDICT_NONE) {
        if (ends_with(r, "Passed"))
            r->verdict = VERDICT_PASS;
        else if (ends_with(r, "Failed"))
            r->verdict = VERDICT_FAIL;
    }
}

/* Returns true once the ROM has published a final status at 0xA000. */
static bool poll_memory_protocol(const gb *g, runner *r)
{
    uint16_t addr;
    uint8_t status;

    if (gb_bus_read(g, 0xA001) != 0xDE || gb_bus_read(g, 0xA002) != 0xB0 ||
        gb_bus_read(g, 0xA003) != 0x61)
        return false;
    status = gb_bus_read(g, 0xA000);
    if (status == 0x80)
        return false;

    if (r->len == 0) { /* nothing came through serial: use the memory text */
        for (addr = 0xA004; addr < 0xC000 && r->len + 1 < sizeof r->text; addr++) {
            const uint8_t ch = gb_bus_read(g, addr);
            if (ch == 0)
                break;
            r->text[r->len++] = (char)ch;
        }
        if (r->echo)
            fwrite(r->text, 1, r->len, stdout);
    }
    r->verdict = status == 0 ? VERDICT_PASS : VERDICT_FAIL;
    return true;
}

/* Mooneye test ROMs signal completion with a `LD B,B` software breakpoint. */
static bool poll_mooneye(const gb *g, runner *r)
{
    const sm83 *c = &g->cpu;

    if (c->halted || gb_bus_read(g, c->pc) != 0x40)
        return false;
    if (c->b == 3 && c->c == 5 && c->d == 8 && c->e == 13 && c->h == 21 && c->l == 34)
        r->verdict = VERDICT_PASS;
    else if (c->b == 0x42 && c->c == 0x42 && c->d == 0x42 && c->e == 0x42 && c->h == 0x42 &&
             c->l == 0x42)
        r->verdict = VERDICT_FAIL;
    else
        return false; /* an ordinary LD B,B in some other program */
    return true;
}

/* Writes the LCD as a binary PGM (P5), shade 0 = white. */
static bool dump_frame(const gb *g, const char *path)
{
    static const uint8_t gray[4] = { 0xFF, 0xAA, 0x55, 0x00 };
    const uint8_t *fb = gb_framebuffer(g);
    FILE *f = fopen(path, "wb");
    int i;

    if (!f)
        return false;
    fprintf(f, "P5\n%d %d\n255\n", GB_LCD_WIDTH, GB_LCD_HEIGHT);
    for (i = 0; i < GB_LCD_WIDTH * GB_LCD_HEIGHT; i++)
        fputc(gray[fb[i] & 3], f);
    return fclose(f) == 0;
}

/* ----------------------------------------------------------- WAV output */

#define WAV_RATE 48000u

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

/* 44-byte canonical header for 16-bit stereo PCM; rewritten once sizes are known. */
static void wav_write_header(FILE *f, uint32_t frames)
{
    uint8_t h[44] = "RIFF....WAVEfmt ";

    put_u32(h + 4, 36 + frames * 4);
    put_u32(h + 16, 16);          /* fmt chunk size */
    h[20] = 1; h[21] = 0;         /* PCM */
    h[22] = 2; h[23] = 0;         /* channels */
    put_u32(h + 24, WAV_RATE);
    put_u32(h + 28, WAV_RATE * 4); /* bytes per second */
    h[32] = 4; h[33] = 0;         /* block align */
    h[34] = 16; h[35] = 0;        /* bits per sample */
    memcpy(h + 36, "data", 4);
    put_u32(h + 40, frames * 4);
    fseek(f, 0, SEEK_SET);
    fwrite(h, 1, sizeof h, f);
}

static uint32_t wav_drain(FILE *f, gb *g)
{
    static int16_t pcm[GB_APU_BUFFER_FRAMES * 2];
    const size_t n = gb_apu_read_samples(&g->apu, pcm, GB_APU_BUFFER_FRAMES);
    size_t i;

    for (i = 0; i < n * 2; i++) { /* explicit little-endian, whatever the host */
        fputc(pcm[i] & 0xFF, f);
        fputc((pcm[i] >> 8) & 0xFF, f);
    }
    return (uint32_t)n;
}

/* FNV-1a of the 160x144 shade buffer: a compact "expected picture". */
static uint32_t frame_hash(const gb *g)
{
    const uint8_t *fb = gb_framebuffer(g);
    uint32_t h = 2166136261u;
    int i;

    for (i = 0; i < GB_LCD_WIDTH * GB_LCD_HEIGHT; i++)
        h = (h ^ fb[i]) * 16777619u;
    return h;
}

/* Same line format as Gameboy Doctor, so logs can be diffed directly. */
static void trace_line(const gb *g)
{
    const sm83 *c = &g->cpu;
    printf("A:%02X F:%02X B:%02X C:%02X D:%02X E:%02X H:%02X L:%02X SP:%04X PC:%04X "
           "PCMEM:%02X,%02X,%02X,%02X\n",
           c->a, c->f, c->b, c->c, c->d, c->e, c->h, c->l, c->sp, c->pc,
           gb_bus_read(g, c->pc), gb_bus_read(g, (uint16_t)(c->pc + 1)),
           gb_bus_read(g, (uint16_t)(c->pc + 2)), gb_bus_read(g, (uint16_t)(c->pc + 3)));
}

static uint8_t *read_file(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    uint8_t *data = NULL;
    long len;

    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) == 0 && (len = ftell(f)) > 0 && fseek(f, 0, SEEK_SET) == 0) {
        data = malloc((size_t)len);
        if (data && fread(data, 1, (size_t)len, f) != (size_t)len) {
            free(data);
            data = NULL;
        }
        *size = (size_t)len;
    }
    fclose(f);
    return data;
}

static int usage(void)
{
    fprintf(stderr,
            "usage: dmg-headless [options] <rom.gb>\n"
            "  --max-seconds N   emulated-time budget before giving up (default 120)\n"
            "  --trace           print one CPU state line per instruction to stdout\n"
            "  --quiet           do not echo serial output\n"
            "  --dump-frame F    write the final LCD contents to F as a PGM image\n"
            "  --dump-audio F    record the sound output to F as a 48 kHz WAV file\n"
            "  --expect-frame H  verdict = final LCD hash equals H (hex, see output)\n");
    return 3;
}

int main(int argc, char **argv)
{
    static gb g;
    static runner r;
    gb_cart cart;
    gb_cart_status status;
    const char *rom_path = NULL, *dump_path = NULL, *wav_path = NULL;
    FILE *wav = NULL;
    uint32_t wav_frames = 0;
    unsigned max_seconds = 120;
    bool trace = false, quiet = false, done = false, have_expect = false;
    uint32_t expect_hash = 0;
    uint64_t limit, stop_at = 0;
    uint8_t *data;
    size_t size = 0;
    int i;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--max-seconds") == 0 && i + 1 < argc)
            max_seconds = (unsigned)strtoul(argv[++i], NULL, 10);
        else if (strcmp(argv[i], "--dump-frame") == 0 && i + 1 < argc)
            dump_path = argv[++i];
        else if (strcmp(argv[i], "--dump-audio") == 0 && i + 1 < argc)
            wav_path = argv[++i];
        else if (strcmp(argv[i], "--expect-frame") == 0 && i + 1 < argc) {
            expect_hash = (uint32_t)strtoul(argv[++i], NULL, 16);
            have_expect = true;
        } else if (strcmp(argv[i], "--trace") == 0)
            trace = true;
        else if (strcmp(argv[i], "--quiet") == 0)
            quiet = true;
        else if (argv[i][0] == '-' || rom_path)
            return usage();
        else
            rom_path = argv[i];
    }
    if (!rom_path || max_seconds == 0)
        return usage();

    data = read_file(rom_path, &size);
    if (!data) {
        fprintf(stderr, "dmg-headless: cannot read '%s'\n", rom_path);
        return 3;
    }
    status = gb_cart_init(&cart, data, size);
    free(data);
    if (status != GB_CART_OK) {
        fprintf(stderr, "dmg-headless: %s: %s\n", rom_path, gb_cart_strerror(status));
        return 3;
    }

    gb_init(&g, &cart);
    r.verdict = VERDICT_NONE;
    r.echo = !quiet && !trace; /* stdout carries either the trace or the serial text */
    gb_set_serial_sink(&g, on_serial, &r);
    if (wav_path && (wav = fopen(wav_path, "wb")) != NULL) {
        wav_write_header(wav, 0);
        gb_apu_set_sample_rate(&g.apu, WAV_RATE);
    } else if (wav_path) {
        fprintf(stderr, "dmg-headless: cannot write '%s'\n", wav_path);
    }

    limit = (uint64_t)max_seconds * GB_CLOCK_HZ;
    while (g.cycles < limit && !g.cpu.locked && !done) {
        const uint64_t frame_end = g.cycles + GB_TCYCLES_PER_FRAME;
        while (g.cycles < frame_end && !done) {
            if (trace)
                trace_line(&g);
            done = poll_mooneye(&g, &r);
            gb_step(&g);
        }
        if (wav)
            wav_frames += wav_drain(wav, &g);
        if (done || poll_memory_protocol(&g, &r))
            break;
        if (r.verdict != VERDICT_NONE) {
            /* Let the ROM finish printing the line (e.g. "Failed #3"). */
            if (stop_at == 0)
                stop_at = g.cycles + GB_CLOCK_HZ / 4;
            else if (g.cycles >= stop_at)
                break;
        }
    }

    /* Visual tests have no self-reported result: the picture is the verdict. */
    if (have_expect)
        r.verdict = frame_hash(&g) == expect_hash ? VERDICT_PASS : VERDICT_FAIL;

    fflush(stdout);
    fprintf(stderr, "\n[dmg-headless] %s: %s after %.2f emulated seconds (%s, frame %08X)\n",
            rom_path,
            r.verdict == VERDICT_PASS   ? "PASS"
            : r.verdict == VERDICT_FAIL ? "FAIL"
            : g.cpu.locked              ? "CPU LOCKED (illegal opcode)"
                                        : "NO VERDICT (timeout)",
            (double)g.cycles / GB_CLOCK_HZ, cart.ops->name, (unsigned)frame_hash(&g));

    if (wav) {
        wav_write_header(wav, wav_frames);
        fclose(wav);
    }
    if (dump_path && !dump_frame(&g, dump_path))
        fprintf(stderr, "dmg-headless: cannot write '%s'\n", dump_path);

    gb_cart_free(&cart);
    return r.verdict == VERDICT_NONE ? 2 : r.verdict;
}
