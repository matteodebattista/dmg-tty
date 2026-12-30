#ifndef DMG_TTY_AUDIO_H
#define DMG_TTY_AUDIO_H

/*
 * Audio output device: 16-bit stereo PCM, push model. Platform-specific
 * (audio_win32.c) with a silent fallback (audio_null.c).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Opens the default output device. Returns false if there is none. */
bool audio_init(unsigned sample_rate);
void audio_shutdown(void);

/* Queues interleaved L/R frames. Frames that do not fit are dropped. */
void audio_write(const int16_t *frames, size_t count);

/*
 * Frames handed to the device and not played yet: the output latency.
 * Zero means the device has run dry and is producing a gap right now.
 */
size_t audio_queued_frames(void);

#endif
