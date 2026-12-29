/*
 * The DSP's slot chain in C: down-converter, symbols' transforms and the search's numbers on silent, clean and overflowing input, and
 * symbol 0's table words (a pin of their encoding). Expectations: include/ar8030_dsp_rx.h, include/fpvos_search.h.
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_dsp_rx.h"
#include "ar8030_dsp_rx_harness.h"

#include <math.h>
#include <string.h>

#define PI_D 3.14159265358979323846

static void test_slot_ddc_silent(void) {
    static ar8030_ci16 in[AR8030_SLOT_HIST + AR8030_SLOT_IN];
    static ar8030_ci16 out[AR8030_SLOT_OUT];
    static ar8030_slot_ddc d;
    memset(in, 0, sizeof in);
    ar8030_slot_ddc_init(&d);
    ar8030_slot_ddc_run(&d, in + AR8030_SLOT_HIST, out);
    for (int i = 0; i < AR8030_SLOT_OUT; i++) {
        EXPECT_EQ(out[i].i, 0);
        EXPECT_EQ(out[i].q, 0);
    }
}

static int16_t low16(double v) { return (int16_t)(uint16_t)(int64_t)llround(v); }

/* A tone 100 kHz over the mixer's: eight times its size, 17.5 input samples late, output p + 35 n of a piece at [16 p + n], turned
 * by rot[p]. The output is the low 16 bits (the DSP's program, dsp/ceva/build_fpvos_dsp.py, has no saturation): so from 4096 up it wraps,
 * also where the products no longer fit into 32 bits. */
static void test_slot_ddc_tone(int size) {
    static ar8030_ci16 in[AR8030_SLOT_HIST + AR8030_SLOT_IN], out[AR8030_SLOT_OUT];
    static ar8030_slot_ddc d;
    const double turn = 2.0 * PI_D * (100000.0 - 480000.0) / 11.2e6;
    for (int n = 0; n < AR8030_SLOT_HIST + AR8030_SLOT_IN; n++) {
        const double a = turn * (n - AR8030_SLOT_HIST);
        in[n] = (ar8030_ci16){ (int16_t)lround(size * cos(a)), (int16_t)lround(size * sin(a)) };
    }
    ar8030_slot_ddc_init(&d);
    ar8030_slot_ddc_run(&d, in + AR8030_SLOT_HIST, out);
    int worst = 0, wrapped = 0;
    for (int piece = 0; piece < 10; piece++) for (int p = 0; p < 35; p++) for (int n = 0; n < 16; n++) {
        const int m = piece * 560 + p + 35 * n;
        const double at = 2.0 * m - 17.5, a = 2.0 * PI_D * 100000.0 / 11.2e6 * at;
        /* out * rot is the signal, so out is the signal turned back */
        const double re = 8.0 * size * (cos(a) * d.rot_re[p] + sin(a) * d.rot_im[p]);
        const double im = 8.0 * size * (sin(a) * d.rot_re[p] - cos(a) * d.rot_im[p]);
        const ar8030_ci16 got = out[piece * 560 + 16 * p + n];
        const int e = abs((int16_t)(uint16_t)(got.i - low16(re))), f = abs((int16_t)(uint16_t)(got.q - low16(im))); /* round the circle */
        worst = e > worst ? e : worst;
        worst = f > worst ? f : worst;
        wrapped += fabs(re) > 32768.0 || fabs(im) > 32768.0;
    }
    EXPECT(worst < 40 + size / 50); /* 36 products rounded down, and the filter's ripple */
    EXPECT((wrapped > 0) == (size > 4096));
}

/* Full scale at random: every partial sum the worst it can be somewhere. Against the filter in whole numbers without a limit. */
static void test_slot_ddc_full_scale(void) {
    static ar8030_ci16 in[AR8030_SLOT_HIST + AR8030_SLOT_IN], out[AR8030_SLOT_OUT];
    static ar8030_slot_ddc d;
    ar8030_slot_ddc_init(&d);
    for (int n = 0; n < AR8030_SLOT_HIST + AR8030_SLOT_IN; n++) {
        const uint32_t r = ar8030_harness_random();
        in[n] = (ar8030_ci16){ r >> 31 ? 32767 : -32768, r >> 30 & 1u ? 32767 : -32768 };
    }
    ar8030_slot_ddc_run(&d, in + AR8030_SLOT_HIST, out);
    int beyond = 0;
    for (int m = 0; m < AR8030_SLOT_OUT; m++) {
        const int p = m % 35;
        double re = 0.0, im = 0.0;             /* exact: whole numbers far below 2^53 */
        for (int k = 0; k < AR8030_SLOT_TAPS; k++) {
            const ar8030_ci16 x = in[AR8030_SLOT_HIST + 2 * m - 35 + k];
            const double c = d.c_re[p][k], s = -d.c_im[p][k], a = 8.0 * x.i * c - 8.0 * x.q * s, b = 8.0 * x.i * s + 8.0 * x.q * c;
            beyond += fabs(a) >= 2147483648.0 || fabs(b) >= 2147483648.0;
            re += floor(a / 32768.0);
            im += floor(b / 32768.0);
        }
        const ar8030_ci16 got = out[m / 560 * 560 + 16 * p + m % 560 / 35];
        EXPECT(got.i == low16(re) && got.q == low16(im));
    }
    EXPECT(beyond > 1000); /* else it does not test what it is for */
}

/* packed -> time order less the block's mean, behind the end of the block before; then bins, as many as are asked for */
static void test_slot_bins(void) {
    static ar8030_ci16 time[FPVOS_BINS_HIST + AR8030_SLOT_OUT], packed[AR8030_SLOT_OUT], bins[3 * 512], was[3 * 512], want[AR8030_SLOT_OUT];
    static uint32_t tab[FPVOS_TAB_WORDS];
    ar8030_slot_table(0, tab);
    for (int m = 0; m < AR8030_SLOT_OUT; m++) {
        want[m] = (ar8030_ci16){ (int16_t)(m - 2800), (int16_t)(1000 - m % 1000) };
        packed[m / 560 * 560 + 16 * (m % 35) + m % 560 / 35] = (ar8030_ci16){ (int16_t)(want[m].i + 700), (int16_t)(want[m].q - 900) };
    }
    memset(time, 0, sizeof time);
    memset(bins, 0x33, sizeof bins);
    memcpy(was, bins, sizeof was);
    ar8030_slot_bins(tab, time, packed, 0, 0, 0, 0, bins);
    EXPECT(memcmp(bins, was, sizeof bins) == 0); /* none asked for, none written: but the samples are taken in */
    /* the means: -0.5 + 700 and 521.9 - 900, rounded down */
    for (int m = 0; m < AR8030_SLOT_OUT; m++)
        EXPECT(time[FPVOS_BINS_HIST + m].i == want[m].i + 700 - 699 && time[FPVOS_BINS_HIST + m].q == want[m].q - 900 + 379);

    /* a block of a tone on bin 5 in each window: the block before is now the history */
    static ar8030_ci16 before[FPVOS_BINS_HIST];
    memcpy(before, time + AR8030_SLOT_OUT, sizeof before);
    for (int m = 0; m < AR8030_SLOT_OUT; m++) {
        /* the table turns by what the down-converter left, counted from the window's place in the cycle of 35: put it on here */
        const int left = m % 35 * 96 / 35 % 32;
        const double a = 2.0 * PI_D * (5.0 * m / 512.0 - left / 32.0);
        packed[m / 560 * 560 + 16 * (m % 35) + m % 560 / 35] = (ar8030_ci16){ (int16_t)lround(1600.0 * cos(a)), (int16_t)lround(1600.0 * sin(a)) };
    }
    ar8030_slot_bins(tab, time, packed, 70, 2, 0, 0, bins);
    EXPECT(memcmp(time, before, sizeof before) == 0);
    EXPECT(memcmp(bins + 2 * 512, was + 2 * 512, 512 * sizeof *bins) == 0);
    for (int s = 0; s < 2; s++) for (int k = 0; k < 512; k++) {
        const double size = hypot(bins[s * 512 + k].i, bins[s * 512 + k].q);
        if (k == 5) EXPECT_NEAR(size, 1600.0 * 512.0 / (8 * AR8030_BINS_SCALE), 60.0); /* 1/4 of the sum over samples as received */
        else EXPECT(size < 60.0);
    }

    /* silence in, silence out */
    memset(packed, 0, sizeof packed);
    memset(time, 0, sizeof time);
    ar8030_slot_bins(tab, time, packed, -FPVOS_BINS_HIST, 3, 0, 1, bins);
    for (int k = 0; k < 3 * 512; k++) EXPECT(bins[k].i == 0 && bins[k].q == 0);
}

static void test_sym0_words_encoding(void) {
    int8_t sign[AR8030_TONES_5M];
    uint32_t out[AR8030_TONES_5M];
    for (size_t t = 0; t < AR8030_TONES_5M; t++)
        sign[t] = (int8_t)((t % 3 == 0) ? 0 : (t & 1 ? 1 : -1));
    ar8030_sym0_words(sign, out);
    for (size_t t = 0; t < AR8030_TONES_5M; t++) {
        const uint32_t w = out[t] & 0xffffu;
        if (sign[t] > 0)
            EXPECT_EQ(w, 32767u);
        else if (sign[t] < 0)
            EXPECT_EQ(w, 32769u); /* int16 bits of -32767 */
        else
            EXPECT_EQ(w, 0u);
    }
}

static void test_slot_seek_silent(void) {
    static ar8030_ci16 time[FPVOS_BINS_HIST + AR8030_SLOT_OUT];
    uint32_t num[FPVOS_SEEK_WORDS];
    memset(time, 0, sizeof time);
    ar8030_slot_seek(time, num);
    EXPECT_EQ(num[FPVOS_SEEK_BEST], 0u);
    EXPECT_EQ(num[FPVOS_SEEK_ALL], 0u);
}

/* Symbols of noise with their prefixes, the first at sample `at` of what is there, the carrier `eps` tones off: the search says where they
 * begin and by how much the carrier turns in 512 samples, faint or at full scale */
static void test_slot_seek_finds(int at, double eps, double size) {
    enum { ALL = FPVOS_BINS_HIST + AR8030_SLOT_OUT };
    static ar8030_ci16 time[ALL];
    uint32_t num[FPVOS_SEEK_WORDS];
    double re[544] = { 0.0 }, im[544] = { 0.0 }, power = 0.0;
    for (int n = 0; n < ALL; n++) {
        const int in = (n - at + 544) % 544;
        if (!in || !n) for (int k = 0; k < 544; k++) {
            re[k] = k < 512 ? ar8030_harness_random() / 2147483648.0 - 1.0 : 0.0;
            im[k] = k < 512 ? ar8030_harness_random() / 2147483648.0 - 1.0 : 0.0;
        }
        const double x = re[(in + 480) % 512], y = im[(in + 480) % 512], a = 2.0 * PI_D * eps * n / 512.0; /* the last 32 come first */
        time[n] = (ar8030_ci16){ (int16_t)lround(size / 1.4143 * (x * cos(a) - y * sin(a))), (int16_t)lround(size / 1.4143 * (x * sin(a) + y * cos(a))) };
        if (n >= FPVOS_BINS_HIST && n < FPVOS_BINS_HIST + FPVOS_SEEK_PIECE) power += (double)time[n].i * time[n].i + (double)time[n].q * time[n].q;
    }
    ar8030_slot_seek(time, num);
    const int off = ((int)num[FPVOS_SEEK_AT] - at + 544 + 272) % 544 - 272;
    const int32_t up = (int32_t)num[FPVOS_SEEK_UP];
    EXPECT(num[FPVOS_SEEK_AT] < 544u && abs(off) <= 3);
    EXPECT(fabs(remainder(atan2((int32_t)num[FPVOS_SEEK_IM], (int32_t)num[FPVOS_SEEK_RE]) / (2.0 * PI_D) - eps, 1.0)) < 0.03);
    EXPECT(num[FPVOS_SEEK_BEST] > 0u && num[FPVOS_SEEK_BEST] <= num[FPVOS_SEEK_ALL]);
    EXPECT(num[FPVOS_SEEK_BEST] > 4u * (num[FPVOS_SEEK_ALL] / 544u)); /* well over the mean */
    /* each piece's power / 32768, of the samples shifted by `up` */
    EXPECT(fabs(num[FPVOS_SEEK_POWER] / (power / 32768.0 * pow(4.0, up)) - 1.0) < 0.15);
}

/* The loudest there is, all of one sign or at random: nothing overflows (this runs under UBSan), the numbers stay in their ranges */
static void test_slot_seek_full_scale(void) {
    static ar8030_ci16 time[FPVOS_BINS_HIST + AR8030_SLOT_OUT];
    uint32_t num[FPVOS_SEEK_WORDS];
    for (int kind = 0; kind < 3; kind++) {
        for (int n = 0; n < FPVOS_BINS_HIST + AR8030_SLOT_OUT; n++) {
            const uint32_t r = kind == 2 ? ar8030_harness_random() : 0u;
            time[n].i = kind == 0 || r >> 31 ? -32768 : 32767;
            time[n].q = kind == 0 || (r >> 30 & 1u) ? -32768 : 32767;
        }
        ar8030_slot_seek(time, num);
        EXPECT(num[FPVOS_SEEK_AT] < 544u && num[FPVOS_SEEK_BEST] <= num[FPVOS_SEEK_ALL] && (int32_t)num[FPVOS_SEEK_UP] == -3);
        for (int k = 0; k < FPVOS_SEEK_PIECES; k++) /* |x|^2 = 2 * 4096^2, / 32768, 224 of them */
            EXPECT(num[FPVOS_SEEK_POWER + k] <= 224u * 1024u && num[FPVOS_SEEK_POWER + k] >= 224u * 1022u);
    }
}

int main(void) {
    test_slot_ddc_silent();
    test_slot_ddc_tone(1000);
    test_slot_ddc_tone(4000);
    test_slot_ddc_tone(12000);
    test_slot_ddc_tone(32767);
    test_slot_ddc_full_scale();
    test_slot_bins();
    for (int at = 0; at < 544; at += 68) test_slot_seek_finds(at, -0.3 + 0.001 * at, at % 136 ? 30000.0 : 300.0);
    test_slot_seek_full_scale();
    test_sym0_words_encoding();
    test_slot_seek_silent();
    return ar8030_harness_exit();
}
