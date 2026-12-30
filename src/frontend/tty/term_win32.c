#include "frontend/tty/term.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

/*
 * Windows console backend.
 *
 * Input is read as INPUT_RECORDs, not as a character stream: the console
 * reports real key-down AND key-up events, so held buttons work exactly as
 * on a gamepad, with none of the key-repeat guesswork terminals need.
 */

static HANDLE h_in, h_out;
static DWORD saved_in_mode, saved_out_mode;
static UINT saved_out_cp;
static bool have_in, have_out, active;
static HANDLE sleep_timer;

static const char enter_seq[] = "\x1b[?1049h\x1b[?25l\x1b[2J";
static const char leave_seq[] = "\x1b[0m\x1b[?25h\x1b[?1049l";

bool term_init(void)
{
    h_in = GetStdHandle(STD_INPUT_HANDLE);
    h_out = GetStdHandle(STD_OUTPUT_HANDLE);

    have_out = GetConsoleMode(h_out, &saved_out_mode) != 0;
    if (have_out) {
        saved_out_cp = GetConsoleOutputCP();
        SetConsoleOutputCP(CP_UTF8);
        SetConsoleMode(h_out, saved_out_mode | ENABLE_PROCESSED_OUTPUT |
                                  ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }
    have_in = GetConsoleMode(h_in, &saved_in_mode) != 0;
    if (have_in) {
        /* No line editing, no echo, no Ctrl+C signal, no QuickEdit selection
         * (a stray click would freeze the output). */
        SetConsoleMode(h_in, ENABLE_WINDOW_INPUT | ENABLE_EXTENDED_FLAGS);
        FlushConsoleInputBuffer(h_in);
    }

    /* 100 ns resolution sleep (Windows 10 1803+); Sleep() is the fallback. */
    sleep_timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                         TIMER_ALL_ACCESS);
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
    if (have_out) {
        SetConsoleMode(h_out, saved_out_mode);
        SetConsoleOutputCP(saved_out_cp);
    }
    if (have_in)
        SetConsoleMode(h_in, saved_in_mode);
    if (sleep_timer)
        CloseHandle(sleep_timer);
    sleep_timer = NULL;
}

void term_size(int *cols, int *rows)
{
    CONSOLE_SCREEN_BUFFER_INFO info;

    if (have_out && GetConsoleScreenBufferInfo(h_out, &info)) {
        *cols = info.srWindow.Right - info.srWindow.Left + 1;
        *rows = info.srWindow.Bottom - info.srWindow.Top + 1;
    } else {
        *cols = 160;
        *rows = 73;
    }
}

int term_color_bits(void)
{
    /* Every console host that accepts VT sequences also does 24-bit colour. */
    return 24;
}

static int translate_key(const KEY_EVENT_RECORD *k)
{
    const WORD vk = k->wVirtualKeyCode;

    if (vk == 'C' && (k->dwControlKeyState & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)))
        return TERM_KEY_QUIT;
    switch (vk) {
    case VK_UP: return TERM_KEY_UP;
    case VK_DOWN: return TERM_KEY_DOWN;
    case VK_LEFT: return TERM_KEY_LEFT;
    case VK_RIGHT: return TERM_KEY_RIGHT;
    case VK_RETURN: return TERM_KEY_ENTER;
    case VK_BACK: return TERM_KEY_BACKSPACE;
    case VK_SPACE: return ' ';
    default: break;
    }
    /* Use the layout-independent virtual key for letters and digits: the
     * character field is not reliable on key-up records. */
    if (vk >= 'A' && vk <= 'Z')
        return vk - 'A' + 'a';
    if (vk >= '0' && vk <= '9')
        return vk;
    return 0;
}

int term_poll(term_event *events, int cap)
{
    INPUT_RECORD rec[32];
    DWORD pending = 0, got = 0, i;
    int n = 0;

    if (!have_in)
        return 0;
    while (n < cap && GetNumberOfConsoleInputEvents(h_in, &pending) && pending > 0) {
        DWORD want = (DWORD)(cap - n);
        if (want > 32)
            want = 32;
        if (!ReadConsoleInputW(h_in, rec, want, &got) || got == 0)
            break;
        for (i = 0; i < got; i++) {
            int key;
            if (rec[i].EventType != KEY_EVENT)
                continue;
            key = translate_key(&rec[i].Event.KeyEvent);
            if (key == 0)
                continue;
            events[n].key = key;
            events[n].action = rec[i].Event.KeyEvent.bKeyDown ? TERM_PRESS : TERM_RELEASE;
            n++;
        }
    }
    return n;
}

void term_write(const char *buf, size_t len)
{
    while (len > 0) {
        DWORD written = 0;
        if (!WriteFile(h_out, buf, (DWORD)len, &written, NULL) || written == 0)
            return;
        buf += written;
        len -= written;
    }
}

uint64_t term_now_ns(void)
{
    static LARGE_INTEGER freq;
    LARGE_INTEGER now;

    if (freq.QuadPart == 0)
        QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return (uint64_t)(now.QuadPart / freq.QuadPart) * 1000000000u +
           (uint64_t)(now.QuadPart % freq.QuadPart) * 1000000000u / (uint64_t)freq.QuadPart;
}

void term_sleep_ns(uint64_t ns)
{
    LARGE_INTEGER due;

    due.QuadPart = -(LONGLONG)(ns / 100); /* negative = relative, 100 ns units */
    if (sleep_timer && due.QuadPart < 0 && SetWaitableTimer(sleep_timer, &due, 0, NULL, NULL, FALSE))
        WaitForSingleObject(sleep_timer, INFINITE);
    else
        Sleep((DWORD)(ns / 1000000u));
}
