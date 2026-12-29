/*
 * Resampler + NCO stages: ratios, Q15 DC gain, output saturation, silent input, NCO.
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_dsp_rx.h"
#include "ar8030_dsp_rx_harness.h"

#include <math.h>
#include <string.h>

#define PI_D 3.14159265358979323846

static void test_resampler_output_len(void) {
    ar8030_resampler r;
    EXPECT_EQ(ar8030_resampler_init(&r, 35, 96, 16), 0);
    ar8030_ci16 in[96];
    ar8030_cf out[200];
    for (size_t n = 0; n < 96; n++)
        in[n] = (ar8030_ci16){ (int16_t)n, 0 };
    const size_t expect = (96u * 35u) / 96u;
    EXPECT_EQ(ar8030_resample_ci16_to_cf(&r, in, 96, out, 200), expect);
    EXPECT_EQ(ar8030_resample_ci16_to_cf(&r, in, 96, out, 10), (size_t)10);
    ar8030_resampler_free(&r);
}

static void test_resampler_dc_gain_q15(void) {
    ar8030_resampler r;
    EXPECT_EQ(ar8030_resampler_init(&r, 96, 35, 16), 0);
    for (int p = 0; p < r.up; p++) {
        int64_t sum = 0;
        const int16_t *h = r.phase_q15 + (size_t)p * (size_t)r.taps_per_phase;
        for (int k = 0; k < r.taps_per_phase; k++)
            sum += h[k];
        EXPECT(sum >= 32720 && sum <= 32816); /* each phase sums to one in Q15 */
    }
    ar8030_resampler_free(&r);
}

static void test_resampler_silent(void) {
    ar8030_resampler r;
    ar8030_ci16 in[128];
    ar8030_cf out[512];
    memset(in, 0, sizeof in);
    EXPECT_EQ(ar8030_resampler_init(&r, 35, 96, 16), 0);
    const size_t n = ar8030_resample_ci16_to_cf(&r, in, 128, out, 512);
    for (size_t i = 0; i < n; i++)
        EXPECT(out[i].re == 0.0f && out[i].im == 0.0f);
    ar8030_cf fin[128];
    ar8030_ci16 qout[512];
    memset(fin, 0, sizeof fin);
    EXPECT_EQ(ar8030_resample_cf_to_ci16(&r, fin, 128, qout, 512, 1.0f), n);
    for (size_t i = 0; i < n; i++) {
        EXPECT_EQ(qout[i].i, 0);
        EXPECT_EQ(qout[i].q, 0);
    }
    ar8030_resampler_free(&r);
}

static void test_cf_to_ci16_saturation(void) {
    ar8030_resampler r;
    ar8030_cf in = { 2.0f, -2.0f };
    ar8030_ci16 out[1];
    EXPECT_EQ(ar8030_resampler_init(&r, 1, 1, 8), 0);
    EXPECT_EQ(ar8030_resample_cf_to_ci16(&r, &in, 1, out, 1, 50000.0f), (size_t)1);
    EXPECT_EQ(out[0].i, 32767);
    EXPECT_EQ(out[0].q, -32768);
    ar8030_resampler_free(&r);
}

static void test_nco_silent(void) {
    ar8030_ci16 iq[2048];
    memset(iq, 0, sizeof iq);
    ar8030_nco_shift_ci16(iq, 256, 480000.0, 11.2e6);
    for (size_t n = 0; n < 256; n++) {
        EXPECT_EQ(iq[n].i, 0);
        EXPECT_EQ(iq[n].q, 0);
    }
}

static void test_nco_dc_removal(void) {
    ar8030_ci16 iq[4096];
    const double f0 = 187500.0;
    const double fs = 15.36e6;
    for (size_t n = 0; n < 4096; n++) {
        const double ph = 2.0 * PI_D * f0 * (double)n / fs;
        iq[n].i = (int16_t)lround(10000.0 * cos(ph));
        iq[n].q = (int16_t)lround(10000.0 * sin(ph));
    }
    ar8030_nco_shift_ci16(iq, 4096, -f0, fs);
    double mean_i = 0.0, mean_q = 0.0;
    for (size_t n = 512; n < 3584; n++) {
        mean_i += (double)iq[n].i;
        mean_q += (double)iq[n].q;
    }
    mean_i /= 3072.0;
    mean_q /= 3072.0;
    EXPECT_NEAR(mean_i, 10000.0, 250.0);
    EXPECT_NEAR(mean_q, 0.0, 250.0);
}

/* A full-scale corner turned by 45 degrees is 46340 long on one axis: held at the ends of 16 bits, not wrapped */
static void test_nco_saturates(void) {
    static const int16_t want[8][2] = { { 32767, 32767 }, { 0, 32767 }, { -32767, 32767 }, { -32768, 0 },
                                        { -32767, -32767 }, { 0, -32768 }, { 32767, -32767 }, { 32767, 0 } };
    ar8030_ci16 iq[1040];
    for (int n = 0; n < 1040; n++) iq[n] = (ar8030_ci16){ 32767, 32767 };
    ar8030_nco_shift_ci16(iq, 1040, 1.0e6, 8.0e6);
    for (int n = 0; n < 1040; n++) {
        EXPECT(abs(iq[n].i - want[n % 8][0]) <= 1);
        EXPECT(abs(iq[n].q - want[n % 8][1]) <= 1);
    }
}

int main(void) {
    test_nco_saturates();
    test_resampler_output_len();
    test_resampler_dc_gain_q15();
    test_resampler_silent();
    test_cf_to_ci16_saturation();
    test_nco_silent();
    test_nco_dc_removal();
    return ar8030_harness_exit();
}
