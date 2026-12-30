#include "frontend/tty/audio.h"

/*
 * Silent backend for platforms without an audio implementation yet. POSIX
 * has no portable sound API (ALSA, PulseAudio/PipeWire, CoreAudio... all
 * differ), so each one needs its own file next to this one.
 */

bool audio_init(unsigned sample_rate)
{
    (void)sample_rate;
    return false;
}

void audio_shutdown(void)
{
}

void audio_write(const int16_t *frames, size_t count)
{
    (void)frames;
    (void)count;
}

size_t audio_queued_frames(void)
{
    return 0;
}
