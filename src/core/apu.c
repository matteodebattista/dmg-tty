#include "core/apu.h"

#include <math.h>
#include <string.h>

#define GB_CLOCK_HZ 4194304u
#define FRAME_SEQUENCER_TCYCLES 8192u /* 512 Hz */

enum {
    NR10 = 0xFF10, NR11, NR12, NR13, NR14,
    NR21 = 0xFF16, NR22, NR23, NR24,
    NR30 = 0xFF1A, NR31, NR32, NR33, NR34,
    NR41 = 0xFF20, NR42, NR43, NR44,
    NR50 = 0xFF24, NR51, NR52,
    WAVE_RAM = 0xFF30
};

#define REG(addr) (a->reg[(addr) - 0xFF10])

/* Bits that always read as 1 (write-only or unused). */
static const uint8_t read_mask[0x30] = {
    0x80, 0x3F, 0x00, 0xFF, 0xBF, 0xFF, 0x3F, 0x00, 0xFF, 0xBF, 0x7F, 0xFF, /* FF10-FF1B */
    0x9F, 0xFF, 0xBF, 0xFF, 0xFF, 0x00, 0x00, 0xBF, 0x00, 0x00, 0x70,       /* FF1C-FF26 */
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,                   /* FF27-FF2F */
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0                          /* wave RAM */
};

/* NR10-NR52 as the boot ROM leaves them. */
static const uint8_t boot_regs[0x17] = {
    0x80, 0xBF, 0xF3, 0xFF, 0xBF, 0xFF, 0x3F, 0x00, 0xFF, 0xBF, 0x7F, 0xFF,
    0x9F, 0xFF, 0xBF, 0xFF, 0xFF, 0x00, 0x00, 0xBF, 0x77, 0xF3, 0xF1
};

/* Square duty patterns, one bit per step, step 0 in bit 0. */
static const uint8_t duty_pattern[4] = { 0x80, 0x81, 0xE1, 0x7E };

/* Envelope register (NRx2) of each channel; the wave channel has none. */
static const uint16_t env_reg[4] = { NR12, NR22, 0, NR42 };

/* ----------------------------------------------------------- waveforms */

static int32_t square_period(const gb_apu_channel *c)
{
    return (2048 - c->freq) * 4;
}

static int32_t wave_period(const gb_apu_channel *c)
{
    return (2048 - c->freq) * 2;
}

static int32_t noise_period(const gb_apu *a)
{
    static const uint8_t divisor[8] = { 8, 16, 32, 48, 64, 80, 96, 112 };
    return (int32_t)divisor[REG(NR43) & 7] << (REG(NR43) >> 4);
}

static void noise_step(gb_apu *a)
{
    /* 15-bit LFSR, taps at bits 0 and 1; "short mode" also feeds bit 6. */
    const uint16_t bit = (uint16_t)((a->lfsr ^ (a->lfsr >> 1)) & 1);

    a->lfsr = (uint16_t)((a->lfsr >> 1) | (bit << 14));
    if (REG(NR43) & 0x08)
        a->lfsr = (uint16_t)((a->lfsr & ~0x40u) | (bit << 6));
}

/* Current 4-bit DAC input of channel `i` (0 while the channel is off). */
static int digital_out(const gb_apu *a, unsigned i)
{
    const gb_apu_channel *c = &a->ch[i];

    if (!c->enabled)
        return 0;
    switch (i) {
    case 0:
        return (duty_pattern[REG(NR11) >> 6] >> c->pos) & 1 ? c->volume : 0;
    case 1:
        return (duty_pattern[REG(NR21) >> 6] >> c->pos) & 1 ? c->volume : 0;
    case 2: {
        /* NR32 volume code: 0 = mute, 1 = 100%, 2 = 50%, 3 = 25%. */
        static const uint8_t shift[4] = { 4, 0, 1, 2 };
        const int nibble = (c->pos & 1) ? a->wave_sample & 0x0F : a->wave_sample >> 4;
        return nibble >> shift[(REG(NR32) >> 5) & 3];
    }
    default:
        return (~a->lfsr & 1) ? c->volume : 0;
    }
}

/* ------------------------------------------------------ frame sequencer */

static void length_clock(gb_apu *a)
{
    unsigned i;
    for (i = 0; i < 4; i++) {
        gb_apu_channel *c = &a->ch[i];
        if (c->length_enable && c->length > 0 && --c->length == 0)
            c->enabled = false;
    }
}

static void envelope_clock(gb_apu *a)
{
    unsigned i;
    for (i = 0; i < 4; i++) {
        gb_apu_channel *c = &a->ch[i];
        uint8_t nrx2, period;

        if (i == 2)
            continue;
        nrx2 = REG(env_reg[i]);
        period = nrx2 & 7;
        if (period == 0 || --c->env_timer != 0)
            continue;
        c->env_timer = period;
        if ((nrx2 & 0x08) && c->volume < 15)
            c->volume++;
        else if (!(nrx2 & 0x08) && c->volume > 0)
            c->volume--;
    }
}

/*
 * Sweep frequency calculation. Besides producing the new frequency it is
 * also the overflow check: a result above 2047 silences channel 1, and the
 * check runs even when the result is then thrown away.
 */
static unsigned sweep_calc(gb_apu *a)
{
    const unsigned delta = a->sweep_shadow >> (REG(NR10) & 7);
    unsigned freq;

    if (REG(NR10) & 0x08) {
        freq = a->sweep_shadow - delta;
        a->sweep_negate_used = true;
    } else {
        freq = a->sweep_shadow + delta;
    }
    if (freq > 2047)
        a->ch[0].enabled = false;
    return freq;
}

static void sweep_clock(gb_apu *a)
{
    const uint8_t period = (REG(NR10) >> 4) & 7;

    if (--a->sweep_timer != 0)
        return;
    a->sweep_timer = period ? period : 8; /* period 0 behaves as 8 */
    if (a->sweep_enabled && period) {
        const unsigned freq = sweep_calc(a);
        if (freq <= 2047 && (REG(NR10) & 7)) {
            a->sweep_shadow = (uint16_t)freq;
            a->ch[0].freq = (uint16_t)freq;
            sweep_calc(a); /* second overflow check with the new value */
        }
    }
}

/* Steps: 0 len, 2 len+sweep, 4 len, 6 len+sweep, 7 envelope. */
static void frame_sequencer_clock(gb_apu *a)
{
    const uint8_t step = a->fs_step;

    a->fs_step = (step + 1) & 7;
    if (!(step & 1))
        length_clock(a);
    if (step == 2 || step == 6)
        sweep_clock(a);
    if (step == 7)
        envelope_clock(a);
}

/*
 * True when the NEXT sequencer step will not clock the length counters,
 * i.e. we are in the first half of a length period. Several NRx4 quirks
 * depend on it.
 */
static bool length_first_half(const gb_apu *a)
{
    return (a->fs_step & 1) != 0;
}

/* ------------------------------------------------------------ registers */

static uint16_t length_max(unsigned i)
{
    return i == 2 ? 256 : 64;
}

static void trigger(gb_apu *a, unsigned i)
{
    gb_apu_channel *c = &a->ch[i];
    const bool was_on = c->enabled;

    c->enabled = true;
    if (c->length == 0) {
        c->length = length_max(i);
        /* A fresh full length is clocked at once if the timing is "late". */
        if (c->length_enable && length_first_half(a))
            c->length--;
    }
    if (i != 2) {
        const uint8_t nrx2 = REG(env_reg[i]);
        c->volume = nrx2 >> 4;
        c->env_timer = (nrx2 & 7) ? (nrx2 & 7) : 8;
    }
    switch (i) {
    case 0: {
        const uint8_t period = (REG(NR10) >> 4) & 7, shift = REG(NR10) & 7;
        c->timer = square_period(c);
        a->sweep_shadow = c->freq;
        a->sweep_timer = period ? period : 8;
        a->sweep_enabled = period != 0 || shift != 0;
        a->sweep_negate_used = false;
        if (shift)
            sweep_calc(a); /* overflow check right at trigger time */
        break;
    }
    case 1:
        c->timer = square_period(c);
        break;
    case 2:
        /*
         * DMG quirk: retriggering while the channel is 2 T-cycles away from
         * fetching its next byte corrupts the start of wave RAM with the
         * byte (or the aligned 4-byte block) it was about to read.
         */
        if (was_on && c->timer == 2) {
            const unsigned next = ((c->pos + 1u) & 31) >> 1;
            if (next < 4)
                REG(WAVE_RAM) = REG(WAVE_RAM + next);
            else
                memcpy(&REG(WAVE_RAM), &REG(WAVE_RAM + (next & ~3u)), 4);
        }
        c->pos = 0;
        c->timer = wave_period(c) + 6; /* first sample is slightly delayed */
        break;
    default:
        c->timer = noise_period(a);
        a->lfsr = 0x7FFF;
        break;
    }
    if (!c->dac)
        c->enabled = false;
}

/* NRx4: length enable, frequency high bits (channels 1-3), trigger. */
static void write_nrx4(gb_apu *a, unsigned i, uint8_t value)
{
    gb_apu_channel *c = &a->ch[i];
    const bool was_enabled = c->length_enable;

    c->length_enable = (value & 0x40) != 0;
    /*
     * Quirk: enabling the length counter in the first half of a length
     * period clocks it once immediately, and that can switch the channel
     * off right there (unless this same write retriggers it).
     */
    if (!was_enabled && c->length_enable && length_first_half(a) && c->length > 0 &&
        --c->length == 0 && !(value & 0x80))
        c->enabled = false;

    if (i != 3)
        c->freq = (uint16_t)((c->freq & 0x0FF) | ((value & 7u) << 8));
    if (value & 0x80)
        trigger(a, i);
}

static void set_dac(gb_apu *a, unsigned i, bool on)
{
    a->ch[i].dac = on;
    if (!on)
        a->ch[i].enabled = false;
}

static void power_off(gb_apu *a)
{
    unsigned i;

    memset(a->reg, 0, NR52 - 0xFF10); /* NR10-NR51; wave RAM survives */
    for (i = 0; i < 4; i++) {
        gb_apu_channel *c = &a->ch[i];
        const uint16_t length = c->length; /* DMG: length counters survive */
        memset(c, 0, sizeof *c);
        c->length = length;
    }
    a->sweep_enabled = false;
    a->power = false;
}

static void power_on(gb_apu *a)
{
    a->power = true;
    a->fs_step = 0;
    a->fs_counter = 0;
    a->wave_sample = 0;
}

void gb_apu_write(gb_apu *a, uint16_t addr, uint8_t value)
{
    if (addr >= WAVE_RAM) {
        /* While channel 3 plays, the CPU can only reach the byte the
         * channel itself is reading, and only at that very moment. */
        if (!a->ch[2].enabled)
            REG(addr) = value;
        else if (a->wave_just_read)
            REG(WAVE_RAM + (a->ch[2].pos >> 1)) = value;
        return;
    }
    if (addr == NR52) {
        if (a->power && !(value & 0x80))
            power_off(a);
        else if (!a->power && (value & 0x80))
            power_on(a);
        return;
    }
    if (addr > NR52)
        return;

    if (!a->power) {
        /* DMG: with the APU off only the length counters can be written. */
        switch (addr) {
        case NR11: a->ch[0].length = (uint16_t)(64 - (value & 0x3F)); break;
        case NR21: a->ch[1].length = (uint16_t)(64 - (value & 0x3F)); break;
        case NR31: a->ch[2].length = (uint16_t)(256 - value); break;
        case NR41: a->ch[3].length = (uint16_t)(64 - (value & 0x3F)); break;
        default: break;
        }
        return;
    }

    switch (addr) {
    case NR10:
        /* Leaving negate mode after it has been used kills the channel. */
        if ((REG(NR10) & 0x08) && !(value & 0x08) && a->sweep_negate_used)
            a->ch[0].enabled = false;
        break;
    case NR11: a->ch[0].length = (uint16_t)(64 - (value & 0x3F)); break;
    case NR21: a->ch[1].length = (uint16_t)(64 - (value & 0x3F)); break;
    case NR31: a->ch[2].length = (uint16_t)(256 - value); break;
    case NR41: a->ch[3].length = (uint16_t)(64 - (value & 0x3F)); break;
    case NR12: set_dac(a, 0, (value & 0xF8) != 0); break;
    case NR22: set_dac(a, 1, (value & 0xF8) != 0); break;
    case NR42: set_dac(a, 3, (value & 0xF8) != 0); break;
    case NR30: set_dac(a, 2, (value & 0x80) != 0); break;
    case NR13: a->ch[0].freq = (uint16_t)((a->ch[0].freq & 0x700) | value); break;
    case NR23: a->ch[1].freq = (uint16_t)((a->ch[1].freq & 0x700) | value); break;
    case NR33: a->ch[2].freq = (uint16_t)((a->ch[2].freq & 0x700) | value); break;
    default: break;
    }
    REG(addr) = value;

    /* After the store: the trigger reads the other registers of the channel. */
    switch (addr) {
    case NR14: write_nrx4(a, 0, value); break;
    case NR24: write_nrx4(a, 1, value); break;
    case NR34: write_nrx4(a, 2, value); break;
    case NR44: write_nrx4(a, 3, value); break;
    default: break;
    }
}

uint8_t gb_apu_read(const gb_apu *a, uint16_t addr)
{
    if (addr == NR52) {
        uint8_t status = a->power ? 0xF0 : 0x70;
        unsigned i;
        for (i = 0; i < 4; i++)
            if (a->ch[i].enabled)
                status |= (uint8_t)(1u << i);
        return status;
    }
    if (addr >= WAVE_RAM && a->ch[2].enabled)
        return a->wave_just_read ? REG(WAVE_RAM + (a->ch[2].pos >> 1)) : 0xFF;
    return (uint8_t)(REG(addr) | read_mask[addr - 0xFF10]);
}

/* --------------------------------------------------------------- output */

static void emit_sample(gb_apu *a)
{
    /* Full scale: 4 channels x +-15 x master volume 8. */
    const float scale = 1.0f / (480.0f * (float)a->sum_n);
    const float in_l = (float)a->sum_l * scale, in_r = (float)a->sum_r * scale;
    /*
     * DC-blocking high-pass, as done by the output capacitors of the
     * console. Without it, switching a DAC on or off would leave a constant
     * offset in the signal.
     */
    const float out_l = in_l - a->cap_l, out_r = in_r - a->cap_r;

    a->cap_l = in_l - out_l * a->hp_charge;
    a->cap_r = in_r - out_r * a->hp_charge;
    a->sum_l = a->sum_r = 0;
    a->sum_n = 0;

    if (a->buf_write - a->buf_read < GB_APU_BUFFER_FRAMES) { /* else: dropped */
        const uint32_t at = (a->buf_write++ & (GB_APU_BUFFER_FRAMES - 1)) * 2;
        /* 0.5 headroom: all four channels at full volume must not clip. */
        a->buf[at] = (int16_t)(out_l * 16000.0f);
        a->buf[at + 1] = (int16_t)(out_r * 16000.0f);
    }
}

static void mix(gb_apu *a)
{
    const uint8_t pan = REG(NR51);
    int32_t left = 0, right = 0;
    unsigned i;

    for (i = 0; i < 4; i++) {
        /* DAC: digital 0..15 -> analogue -15..+15; a powered-down DAC gives 0. */
        const int32_t v = a->ch[i].dac ? 2 * digital_out(a, i) - 15 : 0;
        if (pan & (0x10u << i))
            left += v;
        if (pan & (0x01u << i))
            right += v;
    }
    a->sum_l += left * (((REG(NR50) >> 4) & 7) + 1);
    a->sum_r += right * ((REG(NR50) & 7) + 1);
    a->sum_n++;

    a->sample_acc += a->sample_rate * 4;
    if (a->sample_acc >= GB_CLOCK_HZ) {
        a->sample_acc -= GB_CLOCK_HZ;
        emit_sample(a);
    }
}

void gb_apu_tick(gb_apu *a)
{
    gb_apu_channel *c;

    a->wave_just_read = false;
    if (a->power) {
        a->fs_counter += 4;
        if (a->fs_counter >= FRAME_SEQUENCER_TCYCLES) {
            a->fs_counter = 0;
            frame_sequencer_clock(a);
        }

        /* Waveform timers. They may expire more than once per M-cycle. */
        for (c = &a->ch[0]; c <= &a->ch[1]; c++) {
            if (!c->enabled)
                continue;
            for (c->timer -= 4; c->timer <= 0; c->timer += square_period(c))
                c->pos = (c->pos + 1) & 7;
        }
        c = &a->ch[2];
        if (c->enabled) {
            for (c->timer -= 4; c->timer <= 0; c->timer += wave_period(c)) {
                c->pos = (c->pos + 1) & 31;
                a->wave_sample = REG(WAVE_RAM + (c->pos >> 1));
                /* The CPU access happens at the end of the M-cycle: it only
                 * coincides with the fetch when the timer expired right there. */
                a->wave_just_read = c->timer == 0;
            }
        }
        c = &a->ch[3];
        if (c->enabled) {
            for (c->timer -= 4; c->timer <= 0; c->timer += noise_period(a))
                if ((REG(NR43) >> 4) < 14) /* shifts 14 and 15 stop the clock */
                    noise_step(a);
        }
    }
    if (a->sample_rate)
        mix(a);
}

void gb_apu_set_sample_rate(gb_apu *a, uint32_t hz)
{
    a->sample_rate = hz;
    /* The capacitor loses 0.0042% of its charge per T-cycle on a DMG. */
    a->hp_charge = hz ? (float)pow(0.999958, (double)GB_CLOCK_HZ / (double)hz) : 0.0f;
}

void gb_apu_reset(gb_apu *a)
{
    const uint32_t rate = a->sample_rate;

    memset(a, 0, sizeof *a);
    memcpy(a->reg, boot_regs, sizeof boot_regs);
    a->power = true;
    a->lfsr = 0x7FFF;
    /* Channel 1 is still "on" after the boot chime, silent at volume 0. */
    a->ch[0].enabled = a->ch[0].dac = true;
    a->ch[0].freq = 0x7FF;
    a->ch[0].timer = square_period(&a->ch[0]);
    gb_apu_set_sample_rate(a, rate);
}

size_t gb_apu_read_samples(gb_apu *a, int16_t *out, size_t max_frames)
{
    size_t n = 0;

    while (n < max_frames && a->buf_read != a->buf_write) {
        const uint32_t at = (a->buf_read++ & (GB_APU_BUFFER_FRAMES - 1)) * 2;
        out[n * 2] = a->buf[at];
        out[n * 2 + 1] = a->buf[at + 1];
        n++;
    }
    return n;
}
