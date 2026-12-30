#define _POSIX_C_SOURCE 200809L

#include "frontend/tty/term.h"

#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

/*
 * POSIX terminal backend (termios raw mode, byte stream input).
 *
 * A classic terminal only delivers characters, never key releases, so every
 * key is reported as TERM_TAP and input.c turns the OS key-repeat stream
 * into "held" state with a timeout.
 */

static struct termios saved_termios;
static bool have_in, active;
static volatile sig_atomic_t quit_requested;

static const char enter_seq[] = "\x1b[?1049h\x1b[?25l\x1b[2J";
static const char leave_seq[] = "\x1b[0m\x1b[?25h\x1b[?1049l";

static void on_signal(int sig)
{
    (void)sig;
    quit_requested = 1;
}

bool term_init(void)
{
    struct sigaction sa;

    have_in = isatty(STDIN_FILENO) && tcgetattr(STDIN_FILENO, &saved_termios) == 0;
    if (have_in) {
        struct termios raw = saved_termios;
        raw.c_iflag &= (tcflag_t) ~(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
        raw.c_lflag &= (tcflag_t) ~(ECHO | ICANON | IEXTEN | ISIG);
        raw.c_cflag |= CS8;
        raw.c_cc[VMIN] = 0; /* read() returns immediately, even with no data */
        raw.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
    }

    /* Leave the terminal usable if we are killed from outside. */
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);

    active = true;
    term_write(enter_seq, sizeof enter_seq - 1);
    return have_in;
}

void term_shutdown(void)
{
    if (!active)
        return;
    active = false;
    term_write(leave_seq, sizeof leave_seq - 1);
    if (have_in)
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &saved_termios);
}

void term_size(int *cols, int *rows)
{
    struct winsize ws;

    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        *cols = ws.ws_col;
        *rows = ws.ws_row;
    } else {
        *cols = 160;
        *rows = 73;
    }
}

int term_color_bits(void)
{
    const char *colorterm = getenv("COLORTERM");
    const char *term = getenv("TERM");

    if (colorterm && (strstr(colorterm, "truecolor") || strstr(colorterm, "24bit")))
        return 24;
    if (term && (strstr(term, "256color") || strstr(term, "kitty") || strstr(term, "direct")))
        return 8;
    return 4;
}

int term_poll(term_event *events, int cap)
{
    unsigned char buf[64];
    ssize_t got, i;
    int n = 0;

    if (quit_requested && cap > 0) {
        events[n].key = TERM_KEY_QUIT;
        events[n++].action = TERM_TAP;
    }
    if (!have_in)
        return n;

    got = read(STDIN_FILENO, buf, sizeof buf);
    for (i = 0; i < got && n < cap; i++) {
        const unsigned char c = buf[i];
        int key = 0;

        if (c == 0x1B) {
            /* Arrow keys: ESC [ A..D (normal) or ESC O A..D (application). */
            if (i + 2 < got && (buf[i + 1] == '[' || buf[i + 1] == 'O')) {
                switch (buf[i + 2]) {
                case 'A': key = TERM_KEY_UP; break;
                case 'B': key = TERM_KEY_DOWN; break;
                case 'C': key = TERM_KEY_RIGHT; break;
                case 'D': key = TERM_KEY_LEFT; break;
                default: break;
                }
                i += 2;
            }
        } else if (c == 0x03) {
            key = TERM_KEY_QUIT;
        } else if (c == '\r' || c == '\n') {
            key = TERM_KEY_ENTER;
        } else if (c == 0x7F || c == 0x08) {
            key = TERM_KEY_BACKSPACE;
        } else if (c >= 'A' && c <= 'Z') {
            key = c - 'A' + 'a';
        } else if (c >= 0x20 && c < 0x7F) {
            key = c;
        }
        if (key) {
            events[n].key = key;
            events[n++].action = TERM_TAP;
        }
    }
    return n;
}

void term_write(const char *buf, size_t len)
{
    while (len > 0) {
        const ssize_t written = write(STDOUT_FILENO, buf, len);
        if (written < 0) {
            if (errno == EINTR || errno == EAGAIN)
                continue;
            return;
        }
        buf += written;
        len -= (size_t)written;
    }
}

uint64_t term_now_ns(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

void term_sleep_ns(uint64_t ns)
{
    struct timespec ts;

    ts.tv_sec = (time_t)(ns / 1000000000u);
    ts.tv_nsec = (long)(ns % 1000000000u);
    nanosleep(&ts, NULL);
}
