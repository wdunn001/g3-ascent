/*
 * DDC run, MRC equalize, header rate decode, uplink synth — silent input and bounds.
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_dsp_rx.h"
#include "ar8030_dsp_rx_harness.h"

#include <math.h>
#include <string.h>

static void test_ddc_silent_and_length(void) {
    ar8030_ddc d;
    EXPECT_EQ(ar8030_ddc_init(&d, 35, 96, 16), 0);
    ar8030_ci16 in[192];
    ar8030_cf out[256];
    memset(in, 0, sizeof in);
    const size_t expect = (192u * 35u) / 96u;
    const size_t n = ar8030_ddc_run(&d, in, 192, 0.0, 15.36e6, out, 256);
    EXPECT_EQ(n, expect);
    for (size_t i = 0; i < n; i++) {
        EXPECT(out[i].re == 0.0f && out[i].im == 0.0f);
    }
    EXPECT_EQ(d.peak, 0);
    EXPECT_EQ(d.peak_mid, 0);
    ar8030_ddc_free(&d);
}

static void test_ddc_peak_tracking(void) {
    ar8030_ddc d;
    EXPECT_EQ(ar8030_ddc_init(&d, 35, 96, 16), 0);
    ar8030_ci16 in[128];
    for (size_t i = 0; i < 128; i++) {
        in[i].i = (int16_t)(i < 64 ? 8000 : -12000);
        in[i].q = 0;
    }
    ar8030_cf out[64];
    (void)ar8030_ddc_run(&d, in, 128, 1000.0, 15.36e6, out, 64);
    EXPECT_EQ(d.peak, 12000);
    EXPECT_EQ(d.peak_mid, 12000);
    ar8030_ddc_free(&d);
}

/* The middle half has a peak of its own; the ends' does not reach into it. -32768 counts as 32768. */
static void test_ddc_peak_mid(void) {
    ar8030_ddc d;
    ar8030_ci16 in[256];
    ar8030_cf out[100];
    EXPECT_EQ(ar8030_ddc_init(&d, 35, 96, 16), 0);
    for (int i = 0; i < 256; i++) in[i] = i < 64 || i >= 192 ? (ar8030_ci16){ 100, -32768 } : (ar8030_ci16){ -3000, 50 };
    (void)ar8030_ddc_run(&d, in, 256, 0.0, 15.36e6, out, 100);
    EXPECT_EQ(d.peak, 32768);
    EXPECT_EQ(d.peak_mid, 3000);
    in[64].q = 3001;
    in[191].i = 3002;
    (void)ar8030_ddc_run(&d, in, 256, 0.0, 15.36e6, out, 100);
    EXPECT_EQ(d.peak_mid, 3002);
    ar8030_ddc_free(&d);
}

static void test_mrc_silent(void) {
    ar8030_cf sym[AR8030_DL_SYMBOLS * AR8030_TONES_5M];
    ar8030_cf y[AR8030_DL_SYMBOLS * AR8030_TONES_5M];
    float sure[AR8030_TONES_5M];
    const ar8030_cf *ants[AR8030_MAX_ANT] = { sym, sym, sym };
    float noise[AR8030_MAX_ANT] = { 1.0f, 1.0f, 1.0f };
    memset(sym, 0, sizeof sym);
    memset(y, 0x5a, sizeof y);
    ar8030_mrc_equalize_5m(ants, noise, 3, y, sure);
    for (size_t i = 0; i < AR8030_DL_SYMBOLS * AR8030_TONES_5M; i++) {
        EXPECT(y[i].re == 0.0f && y[i].im == 0.0f);
    }
    for (int i = 0; i < (int)AR8030_TONES_5M; i++)
        EXPECT(sure[i] > 0.0f);
}

static void test_header_rate_ambiguous(void) {
    ar8030_cf hdr[2 * AR8030_TONES_5M];
    memset(hdr, 0, sizeof hdr);
    for (int m = 0; m < FPVOS_MARKS; m++) {
        const ar8030_rate_mark *k = &ar8030_rate_marks[m];
        hdr[k->at].re = -1.0f;
    }
    int sign = 0;
    EXPECT_EQ(ar8030_header_rate(hdr, 1, &sign), -1);
}

static void test_synth_uplink_silent(void) {
    int16_t bins[AR8030_UL_TONES];
    ar8030_cf syms[AR8030_UL_DATA_SYMBOLS * AR8030_UL_TONES];
    ar8030_cf td[AR8030_UL_DATA_SYMBOLS * AR8030_SYM_5M];
    for (int j = 0; j < (int)AR8030_UL_TONES; j++)
        bins[j] = (int16_t)(-216 + j);
    memset(syms, 0, sizeof syms);
    memset(td, 0xff, sizeof td);
    ar8030_synth_uplink_symbols(bins, syms, td);
    for (size_t i = 0; i < AR8030_UL_DATA_SYMBOLS * AR8030_SYM_5M; i++) {
        EXPECT(td[i].re == 0.0f && td[i].im == 0.0f);
    }
}

static void test_ldpc_map_roundtrip(void) {
    ar8030_ldpc_map m;
    EXPECT_EQ(ar8030_ldpc_map_make(&m, 3), 0);
    EXPECT(m.words > 0 && m.map != NULL);
    const int cells = m.words * (int)AR8030_LDPC_N;
    for (int i = 0; i < cells; i++)
        EXPECT(m.map[i] < (uint16_t)cells);
    ar8030_ldpc_map_free(&m);
}

int main(void) {
    test_ddc_silent_and_length();
    test_ddc_peak_tracking();
    test_ddc_peak_mid();
    test_mrc_silent();
    test_header_rate_ambiguous();
    test_synth_uplink_silent();
    test_ldpc_map_roundtrip();
    return ar8030_harness_exit();
}
