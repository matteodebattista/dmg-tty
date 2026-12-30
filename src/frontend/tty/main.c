/*
 * dmg-tty: plays a Game Boy ROM inside the terminal.
 *
 * Main loop, once per emulated frame (70224 T-cycles, ~59.73 Hz):
 *   poll keys -> set joypad -> run the core -> build ANSI frame -> one write
 *   -> sleep until the next frame deadline.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "core/gb.h"
#include "frontend/tty/audio.h"
#include "frontend/tty/input.h"
#include "frontend/tty/render.h"
#include "frontend/tty/term.h"

/* 70224 T-cycles at 4194304 Hz. */
#define FRAME_NS 16742706u
/* Ignore a toggle key (pause, overlay...) repeated faster than this. */
#define TOGGLE_DEBOUNCE_NS 250000000u
#define MAX_FRAME_SKIP 4
/* Battery saves are flushed at most this often while the game writes them. */
#define SAVE_FLUSH_NS 2000000000u

#define AUDIO_RATE 48000u
/*
 * Output latency we steer towards. It has to cover the longest stall of the
 * main loop: console writes and the scheduler occasionally cost 40 ms or
 * more (see --stats), so 60 ms proved too tight.
 */
#define AUDIO_TARGET_FRAMES (AUDIO_RATE * 80u / 1000u)
/* Largest resampling correction, in 1/1000: 0.5% is about 9 cents of pitch. */
#define AUDIO_MAX_ADJUST_PERMILLE 5

typedef struct options {
    const char *rom_path;
    render_color color;
    bool color_auto;
    unsigned hold_ms;
    unsigned long frames; /* 0 = run until quit */
    bool unthrottled;
    bool mute;
    bool stats;
    int palette;
    unsigned turbo; /* emulated frames per displayed frame while fast-forwarding */
    input_keymap keymap;
} options;

/* ---------------------------------------------------------------- files */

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

static bool write_file(const char *path, const uint8_t *data, size_t size)
{
    FILE *f = fopen(path, "wb");
    bool ok;

    if (!f)
        return false;
    ok = fwrite(data, 1, size, f) == size;
    return fclose(f) == 0 && ok;
}

/*
 * Writes to a temporary file first and then swaps it in, so an interrupted
 * write (crash, power loss) can never leave a truncated save behind.
 */
static bool write_file_atomic(const char *path, const uint8_t *data, size_t size)
{
    const size_t n = strlen(path);
    char *tmp = malloc(n + 5);
    bool ok = false;

    if (!tmp)
        return false;
    memcpy(tmp, path, n);
    memcpy(tmp + n, ".tmp", 5);
    if (write_file(tmp, data, size)) {
        remove(path); /* rename() does not replace an existing file on Windows */
        ok = rename(tmp, path) == 0;
    }
    if (!ok)
        remove(tmp);
    free(tmp);
    return ok;
}

/* Writes the battery save if there is one and it changed (or `force`). */
static bool flush_save(gb_cart *cart, const char *path, bool force)
{
    const size_t size = gb_cart_save_size(cart);
    uint8_t *buf;
    bool ok;

    if (size == 0 || !path || (!force && !cart->save_dirty))
        return true;
    buf = malloc(size);
    if (!buf)
        return false;
    ok = gb_cart_save_export(cart, buf, size, (uint64_t)time(NULL)) == size &&
         write_file_atomic(path, buf, size);
    free(buf);
    return ok;
}

/* "dir/game.gb" + ".sav" -> "dir/game.sav" (appends if there is no extension). */
static char *sibling_path(const char *rom_path, const char *ext)
{
    const size_t len = strlen(rom_path);
    size_t stem = len, i;
    char *out;

    for (i = len; i > 0; i--) {
        const char c = rom_path[i - 1];
        if (c == '/' || c == '\\')
            break;
        if (c == '.') {
            stem = i - 1;
            break;
        }
    }
    out = malloc(stem + strlen(ext) + 1);
    if (out) {
        memcpy(out, rom_path, stem);
        strcpy(out + stem, ext);
    }
    return out;
}

/* ---------------------------------------------------------------- input */

/* Keys with a fixed meaning: they cannot be bound to a pad button. */
#define COMMAND_KEYS "qpmklofc0123456789"

/*
 * Command keys act once per physical press. Both PRESS auto-repeat (Windows)
 * and TAP streams (terminals) look like a burst of events closer together
 * than the debounce window; every event refreshes the timestamp.
 */
static bool toggle_fired(uint64_t *last_ns, term_action action, uint64_t now)
{
    bool fire;

    if (action == TERM_RELEASE) {
        *last_ns = 0;
        return false;
    }
    fire = *last_ns == 0 || now - *last_ns > TOGGLE_DEBOUNCE_NS;
    *last_ns = now;
    return fire;
}

/* -------------------------------------------------------------- options */

static int usage(void)
{
    fprintf(stderr,
            "usage: dmg-tty [options] <rom.gb>\n"
            "  --color MODE     auto (default), truecolor, 256 or 16\n"
            "  --hold-ms N      how long a key stays pressed on terminals that\n"
            "                   cannot report key releases (default 100)\n"
            "  --frames N       quit after N frames\n"
            "  --unthrottled    do not sleep between frames (implies --mute)\n"
            "  --mute           start with sound off\n"
            "  --stats          print timing and audio statistics on exit\n"
            "  --palette NAME   green (default), gray, dmg or pocket\n"
            "  --turbo N        fast-forward speed, 2-16 (default 4)\n"
            "  --bind BTN=KEY   remap a button; repeatable. BTN: up down left right\n"
            "                   a b start select. KEY: a character, or up down left\n"
            "                   right enter backspace space\n"
            "\n"
            "keys: arrows/WASD d-pad, X = A, Z = B, Enter = Start, Backspace = Select\n"
            "      P pause, F fast-forward, M mute, C palette, O debug overlay, Q quit\n"
            "      0-9 select state slot, K save state, L load state\n");
    return 3;
}

static bool parse_options(int argc, char **argv, options *opt)
{
    int i;

    memset(opt, 0, sizeof *opt);
    opt->color_auto = true;
    opt->hold_ms = 100;
    opt->turbo = 4;
    input_keymap_default(&opt->keymap);
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--color") == 0 && i + 1 < argc) {
            const char *mode = argv[++i];
            opt->color_auto = false;
            if (strcmp(mode, "truecolor") == 0)
                opt->color = RENDER_TRUECOLOR;
            else if (strcmp(mode, "256") == 0)
                opt->color = RENDER_256;
            else if (strcmp(mode, "16") == 0)
                opt->color = RENDER_16;
            else if (strcmp(mode, "auto") == 0)
                opt->color_auto = true;
            else
                return false;
        } else if (strcmp(argv[i], "--hold-ms") == 0 && i + 1 < argc) {
            opt->hold_ms = (unsigned)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            opt->frames = strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--unthrottled") == 0) {
            opt->unthrottled = true;
        } else if (strcmp(argv[i], "--mute") == 0) {
            opt->mute = true;
        } else if (strcmp(argv[i], "--stats") == 0) {
            opt->stats = true;
        } else if (strcmp(argv[i], "--palette") == 0 && i + 1 < argc) {
            opt->palette = render_palette_by_name(argv[++i]);
            if (opt->palette < 0)
                return false;
        } else if (strcmp(argv[i], "--turbo") == 0 && i + 1 < argc) {
            opt->turbo = (unsigned)strtoul(argv[++i], NULL, 10);
            if (opt->turbo < 2 || opt->turbo > 16)
                return false;
        } else if (strcmp(argv[i], "--bind") == 0 && i + 1 < argc) {
            if (!input_keymap_bind(&opt->keymap, argv[++i], COMMAND_KEYS)) {
                fprintf(stderr, "dmg-tty: invalid binding '%s'\n", argv[i]);
                return false;
            }
        } else if (argv[i][0] == '-' || opt->rom_path) {
            return false;
        } else {
            opt->rom_path = argv[i];
        }
    }
    return opt->rom_path != NULL;
}

/* ---------------------------------------------------------------- audio */

/*
 * Sends this frame's samples to the sound card and keeps the two clocks
 * together.
 *
 * The emulator is paced by the system clock, the sound card plays at its
 * own crystal's idea of 48 kHz: they always drift apart, and a fixed rate
 * would end in periodic underruns (clicks) or ever-growing latency. So the
 * APU's output rate is nudged by a fraction of a percent, proportionally to
 * how far the device queue is from the target ("dynamic rate control").
 */
static unsigned audio_underruns; /* times the device ran dry while playing */

static void pump_audio(gb *machine, bool audible)
{
    static int16_t pcm[GB_APU_BUFFER_FRAMES * 2];
    static const int16_t silence[AUDIO_TARGET_FRAMES * 2];
    static bool was_audible;
    const size_t n = gb_apu_read_samples(&machine->apu, pcm, GB_APU_BUFFER_FRAMES);
    long queued, error;

    if (!audible) {
        was_audible = false;
        return; /* samples are discarded; the queue simply runs dry */
    }

    queued = (long)audio_queued_frames();
    if (queued == 0) {
        /*
         * The device is starved. Expected at start and after a pause; while
         * playing it is an underrun (an audible gap) and gets counted.
         * Either way rebuild the whole cushion at once: the rate control
         * below only corrects drift, it would need many seconds to refill.
         */
        if (was_audible)
            audio_underruns++;
        audio_write(silence, AUDIO_TARGET_FRAMES);
    }
    was_audible = true;
    audio_write(pcm, n);

    error = (long)AUDIO_TARGET_FRAMES - queued; /* > 0: queue too short, make more */
    if (error > (long)AUDIO_TARGET_FRAMES)
        error = (long)AUDIO_TARGET_FRAMES;
    if (error < -(long)AUDIO_TARGET_FRAMES)
        error = -(long)AUDIO_TARGET_FRAMES;
    gb_apu_set_sample_rate(&machine->apu,
                           (uint32_t)((long)AUDIO_RATE +
                                      (long)AUDIO_RATE * AUDIO_MAX_ADJUST_PERMILLE * error /
                                          (1000 * (long)AUDIO_TARGET_FRAMES)));
}

/* ----------------------------------------------------------------- main */

static gb g;

int main(int argc, char **argv)
{
    options opt;
    gb_cart cart;
    gb_cart_status status;
    renderer r;
    input_state in;
    uint8_t *data, *state = NULL;
    size_t size = 0, state_size, state_len = 0;
    char *sav_path, *state_path;
    char state_ext[] = ".state0"; /* last character is the slot digit */
    uint64_t last_turbo = 0, last_palette = 0;
    bool turbo = false;
    uint64_t loop_start, worst_loop_ns = 0;
    unsigned long late_loops = 0;
    char message[96] = "";
    uint64_t message_until = 0;
    uint64_t next_frame, fps_window_start, target_cycles;
    uint64_t last_pause = 0, last_overlay = 0, last_save = 0, last_load = 0, last_flush = 0;
    uint64_t last_mute = 0;
    bool have_audio, muted;
    unsigned long frame = 0;
    unsigned fps_frames = 0, skipped = 0;
    double fps = 0.0, emu_ms = 0.0, draw_ms = 0.0;
    size_t out_bytes = 0;
    bool paused = false, overlay = false, quit = false, interactive;
    int cols, rows;

    if (!parse_options(argc, argv, &opt))
        return usage();

    data = read_file(opt.rom_path, &size);
    if (!data) {
        fprintf(stderr, "dmg-tty: cannot read '%s'\n", opt.rom_path);
        return 3;
    }
    status = gb_cart_init(&cart, data, size);
    free(data);
    if (status != GB_CART_OK) {
        fprintf(stderr, "dmg-tty: %s: %s\n", opt.rom_path, gb_cart_strerror(status));
        return 3;
    }

    /* Battery-backed cartridge RAM lives next to the ROM as <name>.sav. */
    sav_path = sibling_path(opt.rom_path, ".sav");
    state_path = sibling_path(opt.rom_path, state_ext);
    if (gb_cart_save_size(&cart) && sav_path) {
        size_t sav_size = 0;
        uint8_t *sav = read_file(sav_path, &sav_size);
        if (sav) {
            gb_cart_save_import(&cart, sav, sav_size, (uint64_t)time(NULL));
            free(sav);
        }
    }

    gb_init(&g, &cart);
    state_size = gb_state_size(&g);
    state = malloc(state_size);

    /* No point in sound when running flat out: it would be noise at 20x speed. */
    muted = opt.mute;
    have_audio = !opt.unthrottled && audio_init(AUDIO_RATE);
    if (have_audio)
        gb_apu_set_sample_rate(&g.apu, AUDIO_RATE);

    interactive = term_init();
    atexit(term_shutdown);
    if (opt.color_auto) {
        const int bits = term_color_bits();
        opt.color = bits >= 24 ? RENDER_TRUECOLOR : bits >= 8 ? RENDER_256 : RENDER_16;
    }
    render_init(&r, opt.color);
    render_set_palette(&r, opt.palette);
    term_size(&cols, &rows);
    render_resize(&r, cols, rows);
    input_init(&in, (uint64_t)opt.hold_ms * 1000000u);

    next_frame = fps_window_start = term_now_ns();
    target_cycles = g.cycles;

    while (!quit && (opt.frames == 0 || frame < opt.frames)) {
        term_event events[64];
        uint64_t now = loop_start = term_now_ns(), t0, t1;
        int n = term_poll(events, 64), i, new_cols, new_rows;
        bool draw;

        for (i = 0; i < n; i++) {
            const int key = events[i].key;
            const term_action action = events[i].action;
            const int button = input_keymap_lookup(&opt.keymap, key);

            if (button >= 0) {
                input_event(&in, button, action, now);
            } else if (key == 'q' || key == TERM_KEY_QUIT) {
                quit = true;
            } else if (key == 'p' && toggle_fired(&last_pause, action, now)) {
                paused = !paused;
            } else if (key == 'f' && toggle_fired(&last_turbo, action, now)) {
                turbo = !turbo;
            } else if (key == 'c' && toggle_fired(&last_palette, action, now)) {
                snprintf(message, sizeof message, "palette: %s%s",
                         render_set_palette(&r, r.palette + 1),
                         r.color == RENDER_16 ? " (no effect in 16-colour mode)" : "");
                message_until = now + 2000000000u;
            } else if (key >= '0' && key <= '9' && action != TERM_RELEASE) {
                /* Selecting a slot only changes which file K and L use. */
                state_ext[sizeof state_ext - 2] = (char)key;
                free(state_path);
                state_path = sibling_path(opt.rom_path, state_ext);
                snprintf(message, sizeof message, "state slot %c", key);
                message_until = now + 2000000000u;
            } else if (key == 'm' && toggle_fired(&last_mute, action, now)) {
                muted = !muted;
                snprintf(message, sizeof message, "%s",
                         !have_audio ? "no audio device" : muted ? "sound off" : "sound on");
                message_until = now + 2000000000u;
            } else if (key == 'o' && toggle_fired(&last_overlay, action, now)) {
                overlay = !overlay;
                render_invalidate(&r);
            } else if (key == 'k' && toggle_fired(&last_save, action, now)) {
                state_len = state ? gb_state_save(&g, state, state_size) : 0;
                if (state_len && state_path && write_file(state_path, state, state_len))
                    snprintf(message, sizeof message, "state saved to slot %c",
                             state_ext[sizeof state_ext - 2]);
                else
                    snprintf(message, sizeof message, "state save FAILED");
                message_until = now + 2000000000u;
            } else if (key == 'l' && toggle_fired(&last_load, action, now)) {
                size_t len = 0;
                uint8_t *file = state_path ? read_file(state_path, &len) : NULL;
                if (file && gb_state_load(&g, file, len)) {
                    target_cycles = g.cycles;
                    /* The snapshot carries the rate it was taken with. */
                    gb_apu_set_sample_rate(&g.apu, have_audio ? AUDIO_RATE : 0);
                    snprintf(message, sizeof message, "state loaded from slot %c",
                             state_ext[sizeof state_ext - 2]);
                } else {
                    snprintf(message, sizeof message, "slot %c: no compatible state",
                             state_ext[sizeof state_ext - 2]);
                }
                free(file);
                message_until = now + 2000000000u;
            }
        }

        /* --- emulate one frame --- */
        t0 = term_now_ns();
        gb_set_buttons(&g, input_buttons(&in, now));
        if (!paused) {
            /*
             * An absolute target keeps instruction overshoot from piling up.
             * Fast-forward simply emulates several frames per displayed one:
             * the joypad is held for all of them and only the last is drawn.
             */
            target_cycles += (uint64_t)GB_TCYCLES_PER_FRAME * (turbo ? opt.turbo : 1);
            if (g.cycles < target_cycles)
                gb_run(&g, target_cycles - g.cycles);
        }
        if (have_audio)
            pump_audio(&g, !paused && !muted && !turbo); /* sped-up sound is just noise */
        t1 = term_now_ns();
        emu_ms = (double)(t1 - t0) / 1e6;

        /* --- draw --- */
        term_size(&new_cols, &new_rows);
        if (new_cols != cols || new_rows != rows) {
            cols = new_cols;
            rows = new_rows;
            render_resize(&r, cols, rows);
        }
        /* Running late: drop this frame's output, never emulation time. */
        draw = opt.unthrottled || t1 < next_frame + FRAME_NS || skipped >= MAX_FRAME_SKIP;
        if (draw) {
            char status_line[160];

            skipped = 0;
            render_begin(&r);
            render_frame(&r, gb_framebuffer(&g));
            if (overlay) {
                char l0[80], l1[80], l2[80], l3[80], l4[80];
                const char *lines[5];
                const sm83 *c = &g.cpu;

                snprintf(l0, sizeof l0, " PC:%04X SP:%04X IME:%d HALT:%d ", c->pc, c->sp, c->ime,
                         c->halted);
                snprintf(l1, sizeof l1, " AF:%02X%02X BC:%02X%02X DE:%02X%02X HL:%02X%02X ", c->a,
                         c->f, c->b, c->c, c->d, c->e, c->h, c->l);
                snprintf(l2, sizeof l2, " LCDC:%02X STAT:%02X LY:%3d IE:%02X IF:%02X ",
                         gb_bus_read(&g, 0xFF40), gb_bus_read(&g, 0xFF41), g.ppu.ly, g.ie,
                         g.iflag);
                snprintf(l3, sizeof l3, " DIV:%02X TIMA:%02X TAC:%02X PAD:%02X %s ",
                         gb_bus_read(&g, 0xFF04), g.timer.tima, g.timer.tac, g.buttons,
                         cart.ops->name);
                snprintf(l4, sizeof l4,
                         " %5.1f fps emu %.2fms draw %.2fms out %uB snd %ums@%u underruns %u ",
                         fps, emu_ms, draw_ms, (unsigned)out_bytes,
                         (unsigned)(audio_queued_frames() * 1000u / AUDIO_RATE),
                         (unsigned)g.apu.sample_rate, audio_underruns);
                lines[0] = l0; lines[1] = l1; lines[2] = l2; lines[3] = l3; lines[4] = l4;
                render_overlay(&r, lines, 5);
            }
            if (now < message_until)
                snprintf(status_line, sizeof status_line, " %s", message);
            else if (r.out_w == 0)
                snprintf(status_line, sizeof status_line, " terminal too small");
            else
                snprintf(status_line, sizeof status_line, " %s%s%s  %.0f fps  %dx%d%s",
                         cart.title[0] ? cart.title : "dmg-tty", paused ? "  [PAUSED]" : "",
                         turbo ? "  [FAST]" : "", fps,
                         r.out_w, r.out_h, interactive ? "" : "  (no keyboard: stdin is not a console)");
            render_status(&r, status_line);
            term_write(r.buf, r.len);
            out_bytes = r.len;
            draw_ms = (double)(term_now_ns() - t1) / 1e6;
        } else {
            skipped++;
        }

        /*
         * Battery save: written shortly after the game changes it instead of
         * only at exit, so a crash or a closed window costs seconds, not the
         * whole session. A failure is shown and retried on the next change.
         */
        if (cart.save_dirty && t1 - last_flush > SAVE_FLUSH_NS) {
            last_flush = t1;
            if (!flush_save(&cart, sav_path, false)) {
                snprintf(message, sizeof message, "cannot write save file");
                message_until = t1 + 2000000000u;
            }
        }

        /* --- pace --- */
        frame++;
        fps_frames++;
        now = term_now_ns();
        if (now - fps_window_start >= 1000000000u) {
            fps = (double)fps_frames * 1e9 / (double)(now - fps_window_start);
            fps_frames = 0;
            fps_window_start = now;
        }
        /* Work done this iteration, before sleeping: must fit in one frame. */
        if (now - loop_start > worst_loop_ns)
            worst_loop_ns = now - loop_start;
        if (now - loop_start > FRAME_NS)
            late_loops++;
        next_frame += FRAME_NS;
        if (opt.unthrottled || now > next_frame + 5u * FRAME_NS)
            next_frame = now; /* hopelessly late (or resumed): do not fast-forward */
        else if (now < next_frame)
            term_sleep_ns(next_frame - now);
    }

    term_shutdown();
    audio_shutdown();
    if (opt.stats)
        fprintf(stderr,
                "dmg-tty: %lu frames, %lu over budget (worst %.1f ms of %.1f), "
                "audio %s, %u underruns\n",
                frame, late_loops, (double)worst_loop_ns / 1e6, (double)FRAME_NS / 1e6,
                have_audio ? "on" : "off", audio_underruns);
    /* Always on exit: for RTC cartridges this also stamps the current time. */
    if (!flush_save(&cart, sav_path, true))
        fprintf(stderr, "dmg-tty: cannot write '%s'\n", sav_path);

    render_free(&r);
    free(state);
    free(sav_path);
    free(state_path);
    gb_cart_free(&cart);
    return 0;
}
