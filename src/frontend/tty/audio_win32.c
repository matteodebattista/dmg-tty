#include "frontend/tty/audio.h"

#include <string.h>

#include <windows.h>
#include <mmsystem.h>

/*
 * waveOut backend: the oldest Windows audio API, but it needs no COM, no
 * extra thread and no dependency beyond winmm, which is all a 4-channel
 * chiptune source requires.
 *
 * A fixed pool of small buffers is cycled: the device sets WHDR_DONE on a
 * buffer when it has finished playing it, which is both our "free" flag and
 * how we measure how much audio is still queued.
 */

#define BUFFER_COUNT 32
#define BUFFER_FRAMES 480 /* 10 ms at 48 kHz */

static HWAVEOUT device;
static WAVEHDR headers[BUFFER_COUNT];
static int16_t samples[BUFFER_COUNT][BUFFER_FRAMES * 2];
static unsigned current; /* buffer being filled */
static unsigned fill;    /* frames already in it */
static bool is_open;

bool audio_init(unsigned sample_rate)
{
    WAVEFORMATEX fmt;
    unsigned i;

    memset(&fmt, 0, sizeof fmt);
    fmt.wFormatTag = WAVE_FORMAT_PCM;
    fmt.nChannels = 2;
    fmt.nSamplesPerSec = sample_rate;
    fmt.wBitsPerSample = 16;
    fmt.nBlockAlign = 4;
    fmt.nAvgBytesPerSec = sample_rate * 4;
    if (waveOutOpen(&device, WAVE_MAPPER, &fmt, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR)
        return false;

    memset(headers, 0, sizeof headers);
    for (i = 0; i < BUFFER_COUNT; i++) {
        headers[i].lpData = (LPSTR)samples[i];
        headers[i].dwBufferLength = sizeof samples[i];
        waveOutPrepareHeader(device, &headers[i], sizeof headers[i]);
        headers[i].dwFlags |= WHDR_DONE; /* never queued yet: free */
    }
    current = fill = 0;
    is_open = true;
    return true;
}

void audio_shutdown(void)
{
    unsigned i;

    if (!is_open)
        return;
    is_open = false;
    waveOutReset(device); /* returns every queued buffer immediately */
    for (i = 0; i < BUFFER_COUNT; i++)
        waveOutUnprepareHeader(device, &headers[i], sizeof headers[i]);
    waveOutClose(device);
}

void audio_write(const int16_t *frames, size_t count)
{
    if (!is_open)
        return;
    while (count > 0) {
        size_t n = BUFFER_FRAMES - fill;

        /* The next buffer is still playing: the queue is full, drop the rest. */
        if (!(headers[current].dwFlags & WHDR_DONE))
            return;
        if (n > count)
            n = count;
        memcpy(&samples[current][fill * 2], frames, n * 2 * sizeof(int16_t));
        frames += n * 2;
        count -= n;
        fill += (unsigned)n;
        if (fill == BUFFER_FRAMES) {
            headers[current].dwFlags &= ~(DWORD)WHDR_DONE;
            waveOutWrite(device, &headers[current], sizeof headers[current]);
            current = (current + 1) % BUFFER_COUNT;
            fill = 0;
        }
    }
}

size_t audio_queued_frames(void)
{
    /*
     * Only buffers the device actually holds count. Frames still being
     * collected in the current buffer are NOT playing: counting them would
     * hide a starved device behind a non-zero number.
     */
    size_t queued = 0;
    unsigned i;

    if (!is_open)
        return 0;
    for (i = 0; i < BUFFER_COUNT; i++)
        if (!(headers[i].dwFlags & WHDR_DONE))
            queued += BUFFER_FRAMES;
    return queued;
}
