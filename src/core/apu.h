#ifndef DMG_CORE_APU_H
#define DMG_CORE_APU_H

/*
 * DMG APU: two square channels (the first with frequency sweep), a wave
 * channel and a noise channel, driven by a 512 Hz frame sequencer (length
 * counters, volume envelopes, sweep).
 *
 * The APU also resamples its own output: it averages the mixed signal over
 * each output sample period (box filter) and applies the DC-blocking
 * high-pass of the real hardware. Samples are queued in a small ring buffer
 * that the frontend drains; with a sample rate of 0 no samples are produced
 * and only the register behaviour is emulated.
 *
 * Simplification: the frame sequencer runs on its own 8192 T-cycle counter
 * instead of being clocked by bit 12 of DIV, so writing DIV does not disturb
 * it as it would on hardware.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GB_APU_BUFFER_FRAMES 2048u /* power of two */

typedef struct gb_apu_channel {
    bool enabled;       /* NR52 status bit */
    bool dac;           /* DAC powered: a channel cannot be enabled without it */
    bool length_enable; /* NRx4 bit 6 */
    uint16_t length;    /* remaining length, counts down to 0 */
    uint16_t freq;      /* 11-bit frequency (channels 1-3) */
    int32_t timer;      /* T-cycles until the next waveform step */
    uint8_t pos;        /* duty step (0-7) or wave nibble position (0-31) */
    uint8_t volume;     /* current envelope volume, 0-15 */
    uint8_t env_timer;
} gb_apu_channel;

typedef struct gb_apu {
    uint8_t reg[0x30]; /* raw 0xFF10-0xFF3F, wave RAM included */
    bool power;        /* NR52 bit 7 */
    uint8_t fs_step;   /* NEXT frame sequencer step, 0-7 */
    uint16_t fs_counter;
    gb_apu_channel ch[4];

    /* Channel 1 sweep unit. */
    uint16_t sweep_shadow;
    uint8_t sweep_timer;
    bool sweep_enabled;
    bool sweep_negate_used; /* a subtraction was computed since the trigger */

    uint16_t lfsr;        /* channel 4 */
    uint8_t wave_sample;  /* channel 3: last byte fetched from wave RAM */
    bool wave_just_read;  /* ...on the last T-cycle of the current M-cycle */

    /* Resampler. */
    uint32_t sample_rate; /* Hz, 0 = off */
    uint32_t sample_acc;
    int32_t sum_l, sum_r;
    uint32_t sum_n;
    float hp_charge;      /* high-pass capacitor factor per output sample */
    float cap_l, cap_r;
    int16_t buf[GB_APU_BUFFER_FRAMES * 2]; /* interleaved L, R */
    uint32_t buf_read, buf_write;          /* free-running frame counters */
} gb_apu;

/* Post-boot-ROM state. Keeps the configured sample rate. */
void gb_apu_reset(gb_apu *a);

/* Output sample rate in Hz (0 disables sample generation). Fractional
 * changes are fine at any time: frontends use them to track the sound card. */
void gb_apu_set_sample_rate(gb_apu *a, uint32_t hz);

/* Advances one M-cycle (4 T-cycles). */
void gb_apu_tick(gb_apu *a);

/* Registers 0xFF10-0xFF3F. */
uint8_t gb_apu_read(const gb_apu *a, uint16_t addr);
void gb_apu_write(gb_apu *a, uint16_t addr, uint8_t value);

/* Moves up to `max_frames` stereo frames into `out` (interleaved L, R). */
size_t gb_apu_read_samples(gb_apu *a, int16_t *out, size_t max_frames);

#endif
