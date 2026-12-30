/* APU tests on the generated samples (register behaviour is covered by the
 * dmg_sound ROMs). */

#include <stdlib.h>
#include <string.h>

#include "core/gb.h"
#include "test.h"

#define RATE 48000u

static gb g;
static gb_cart cart;

static struct {
    size_t frames;
    unsigned rising_l; /* upward zero crossings on the left channel */
    int peak_l, peak_r;
    bool stereo_equal;
} out;

static void boot(void)
{
    uint8_t *rom = calloc(1, 0x8000);

    rom[0x100] = 0x18; /* JR -2 */
    rom[0x101] = 0xFE;
    CHECK_EQ(gb_cart_init(&cart, rom, 0x8000), GB_CART_OK);
    free(rom);
    gb_init(&g, &cart);
    gb_apu_set_sample_rate(&g.apu, RATE);
    gb_bus_write(&g, 0xFF26, 0x00); /* power-cycle: every register cleared */
    gb_bus_write(&g, 0xFF26, 0x80);
    gb_bus_write(&g, 0xFF24, 0x77); /* master volume max on both sides */
}

/* Runs `tcycles`, draining the sample queue once per frame like a frontend. */
static void run(uint64_t tcycles)
{
    static int16_t pcm[GB_APU_BUFFER_FRAMES * 2];
    const uint64_t end = g.cycles + tcycles;
    int prev = 0;

    memset(&out, 0, sizeof out);
    out.stereo_equal = true;
    while (g.cycles < end) {
        size_t n, i;
        gb_run(&g, GB_TCYCLES_PER_FRAME);
        n = gb_apu_read_samples(&g.apu, pcm, GB_APU_BUFFER_FRAMES);
        for (i = 0; i < n; i++) {
            const int l = pcm[i * 2], r = pcm[i * 2 + 1];
            if (prev <= 0 && l > 0)
                out.rising_l++;
            prev = l;
            if (abs(l) > out.peak_l)
                out.peak_l = abs(l);
            if (abs(r) > out.peak_r)
                out.peak_r = abs(r);
            if (l != r)
                out.stereo_equal = false;
        }
        out.frames += n;
    }
}

static void test_square_pitch_and_rate(void)
{
    boot();
    gb_bus_write(&g, 0xFF25, 0x22); /* channel 2 on both sides */
    gb_bus_write(&g, 0xFF16, 0x80); /* 50% duty */
    gb_bus_write(&g, 0xFF17, 0xF0); /* volume 15, no envelope */
    gb_bus_write(&g, 0xFF18, 1750 & 0xFF);
    gb_bus_write(&g, 0xFF19, 0x80 | (1750 >> 8)); /* 131072 / (2048 - 1750) = 439.8 Hz */
    CHECK_EQ(gb_bus_read(&g, 0xFF26), 0xF2);

    run(GB_CLOCK_HZ); /* one emulated second, rounded up to whole frames */
    CHECK(out.frames >= RATE && out.frames <= RATE + 1000);
    CHECK(out.rising_l >= 438 && out.rising_l <= 450);
    CHECK(out.peak_l > 3000);
    CHECK(out.stereo_equal);
    gb_cart_free(&cart);
}

static void test_panning_and_master_volume(void)
{
    int loud;

    boot();
    gb_bus_write(&g, 0xFF25, 0x20); /* channel 2 left only */
    gb_bus_write(&g, 0xFF16, 0x80);
    gb_bus_write(&g, 0xFF17, 0xF0);
    gb_bus_write(&g, 0xFF18, 0x00);
    gb_bus_write(&g, 0xFF19, 0x87);
    run(GB_CLOCK_HZ / 4);
    CHECK(out.peak_l > 3000);
    CHECK_EQ(out.peak_r, 0);
    loud = out.peak_l;

    gb_bus_write(&g, 0xFF24, 0x00); /* master volume 1/8 */
    run(GB_CLOCK_HZ / 4);
    run(GB_CLOCK_HZ / 4); /* measured after the level change has settled */
    CHECK(out.peak_l > 0 && out.peak_l < loud / 4);
    gb_cart_free(&cart);
}

static void test_length_counter_silences(void)
{
    boot();
    gb_bus_write(&g, 0xFF25, 0x22);
    gb_bus_write(&g, 0xFF16, 0x80 | 32); /* length 64 - 32 = 32 steps = 1/8 s */
    gb_bus_write(&g, 0xFF17, 0xF0);
    gb_bus_write(&g, 0xFF18, 0x00);
    gb_bus_write(&g, 0xFF19, 0xC7); /* trigger + length enable */
    CHECK_EQ(gb_bus_read(&g, 0xFF26) & 0x02, 0x02);
    run(GB_CLOCK_HZ / 10);
    CHECK_EQ(gb_bus_read(&g, 0xFF26) & 0x02, 0x02);
    run(GB_CLOCK_HZ / 20);
    CHECK_EQ(gb_bus_read(&g, 0xFF26) & 0x02, 0x00);
    gb_cart_free(&cart);
}

static void test_envelope_decay(void)
{
    boot();
    gb_bus_write(&g, 0xFF25, 0x22);
    gb_bus_write(&g, 0xFF16, 0x80);
    gb_bus_write(&g, 0xFF17, 0xF1); /* from 15, down one step every 1/64 s */
    gb_bus_write(&g, 0xFF18, 0x00);
    gb_bus_write(&g, 0xFF19, 0x87);
    run(GB_CLOCK_HZ / 8);
    CHECK_EQ(g.apu.ch[1].volume, 15 - 8);
    run(GB_CLOCK_HZ / 4);
    CHECK_EQ(g.apu.ch[1].volume, 0);
    CHECK_EQ(gb_bus_read(&g, 0xFF26) & 0x02, 0x02); /* silent but still "on" */
    gb_cart_free(&cart);
}

static void test_noise_and_wave_produce_sound(void)
{
    unsigned i;

    boot();
    gb_bus_write(&g, 0xFF25, 0x88); /* noise on both sides */
    gb_bus_write(&g, 0xFF21, 0xF0);
    gb_bus_write(&g, 0xFF22, 0x22);
    gb_bus_write(&g, 0xFF23, 0x80);
    run(GB_CLOCK_HZ / 8);
    CHECK(out.peak_l > 1000);
    CHECK(out.rising_l > 100); /* broadband: far more crossings than a tone */

    boot();
    for (i = 0; i < 16; i++) /* one ramp per 32 nibbles: 00 11 22 .. FF */
        gb_bus_write(&g, (uint16_t)(0xFF30 + i), (uint8_t)(i * 0x11));
    gb_bus_write(&g, 0xFF25, 0x44);
    gb_bus_write(&g, 0xFF1A, 0x80); /* DAC on */
    gb_bus_write(&g, 0xFF1C, 0x20); /* 100% volume */
    gb_bus_write(&g, 0xFF1D, 1750 & 0xFF);
    gb_bus_write(&g, 0xFF1E, 0x80 | (1750 >> 8)); /* 65536 / 298 = 219.9 Hz */
    run(GB_CLOCK_HZ);
    CHECK(out.rising_l >= 218 && out.rising_l <= 226);
    CHECK(out.peak_l > 3000);
    gb_cart_free(&cart);
}

static void test_no_samples_without_rate(void)
{
    int16_t pcm[16];

    boot();
    gb_apu_set_sample_rate(&g.apu, 0);
    gb_run(&g, GB_TCYCLES_PER_FRAME);
    CHECK_EQ(gb_apu_read_samples(&g.apu, pcm, 8), 0);

    /* A frontend that never drains must not overflow anything. */
    gb_apu_set_sample_rate(&g.apu, RATE);
    gb_run(&g, GB_CLOCK_HZ);
    CHECK_EQ(g.apu.buf_write - g.apu.buf_read, GB_APU_BUFFER_FRAMES);
    gb_cart_free(&cart);
}

int main(void)
{
    RUN(test_square_pitch_and_rate);
    RUN(test_panning_and_master_volume);
    RUN(test_length_counter_silences);
    RUN(test_envelope_decay);
    RUN(test_noise_and_wave_produce_sound);
    RUN(test_no_samples_without_rate);
    return TEST_SUMMARY();
}
