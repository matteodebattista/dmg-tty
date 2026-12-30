/*
 * dmg-headless: runs a ROM with no video/input and reports a test verdict.
 *
 * Verdict sources, in order of arrival:
 *   1. serial text ending in "Passed" / "Failed"   (Blargg, older ROMs)
 *   2. Blargg's memory protocol at 0xA000          (newer ROMs)
 *        A000 = status (0x80 running, 0x00 pass, else fail code)
 *        A001-A003 = signature DE B0 61, A004.. = zero-terminated text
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
            "  --quiet           do not echo serial output\n");
    return 3;
}

int main(int argc, char **argv)
{
    static gb g;
    static runner r;
    gb_cart cart;
    gb_cart_status status;
    const char *rom_path = NULL;
    unsigned max_seconds = 120;
    bool trace = false, quiet = false;
    uint64_t limit, stop_at = 0;
    uint8_t *data;
    size_t size = 0;
    int i;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--max-seconds") == 0 && i + 1 < argc)
            max_seconds = (unsigned)strtoul(argv[++i], NULL, 10);
        else if (strcmp(argv[i], "--trace") == 0)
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

    limit = (uint64_t)max_seconds * GB_CLOCK_HZ;
    while (g.cycles < limit && !g.cpu.locked) {
        const uint64_t frame_end = g.cycles + GB_TCYCLES_PER_FRAME;
        while (g.cycles < frame_end) {
            if (trace)
                trace_line(&g);
            gb_step(&g);
        }
        if (poll_memory_protocol(&g, &r))
            break;
        if (r.verdict != VERDICT_NONE) {
            /* Let the ROM finish printing the line (e.g. "Failed #3"). */
            if (stop_at == 0)
                stop_at = g.cycles + GB_CLOCK_HZ / 4;
            else if (g.cycles >= stop_at)
                break;
        }
    }

    fflush(stdout);
    fprintf(stderr, "\n[dmg-headless] %s: %s after %.2f emulated seconds (%s)\n", rom_path,
            r.verdict == VERDICT_PASS   ? "PASS"
            : r.verdict == VERDICT_FAIL ? "FAIL"
            : g.cpu.locked              ? "CPU LOCKED (illegal opcode)"
                                        : "NO VERDICT (timeout)",
            (double)g.cycles / GB_CLOCK_HZ, cart.ops->name);

    gb_cart_free(&cart);
    return r.verdict == VERDICT_NONE ? 2 : r.verdict;
}
