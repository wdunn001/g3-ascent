/*
 * API guards and documented error codes for ar8030_dsp_rx.c.
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_dsp_rx.h"
#include "ar8030_dsp_rx_harness.h"

#include <string.h>

static void test_resampler_guards(void) {
    ar8030_resampler r;
    EXPECT_EQ(ar8030_resampler_init(NULL, 35, 96, 16), -1);
    EXPECT_EQ(ar8030_resampler_init(&r, 0, 96, 16), -1);
    EXPECT_EQ(ar8030_resampler_init(&r, 35, -1, 16), -1);
    EXPECT_EQ(ar8030_resampler_init(&r, 35, 96, 3), -1);
    EXPECT_EQ(ar8030_resampler_init(&r, 35, 96, 4), 0);
    ar8030_resampler_free(&r);
    ar8030_resampler_free(NULL);
    EXPECT_EQ(ar8030_resampler_init(&r, 35, 96, 4), 0); /* a live one: the checks below are of the arguments */

    ar8030_ci16 in[4] = { { 1, 0 }, { 0, 0 }, { 0, 0 }, { 0, 0 } };
    ar8030_cf out[4];
    EXPECT_EQ(ar8030_resample_ci16_to_cf(NULL, in, 4, out, 4), (size_t)0);
    EXPECT_EQ(ar8030_resample_ci16_to_cf(&r, NULL, 4, out, 4), (size_t)0);
    EXPECT_EQ(ar8030_resample_ci16_to_cf(&r, in, 0, out, 4), (size_t)0);
    EXPECT_EQ(ar8030_resample_ci16_to_cf(&r, in, 4, NULL, 4), (size_t)0);
    EXPECT_EQ(ar8030_resample_ci16_to_cf(&r, in, 4, out, 0), (size_t)0);

    ar8030_resampler_free(&r);

    ar8030_resampler r2;
    ar8030_cf fin[4];
    EXPECT_EQ(ar8030_resampler_init(&r2, 2, 2, 8), 0);
    EXPECT_EQ(ar8030_resample_cf_to_ci16(NULL, fin, 4, in, 4, 1.0f), (size_t)0);
    EXPECT_EQ(ar8030_resample_cf_to_ci16(&r2, NULL, 4, in, 4, 1.0f), (size_t)0);
    ar8030_resampler_free(&r2);
}

static void test_nco_guards(void) {
    ar8030_ci16 iq[8] = { 0 };
    iq[0].i = 1000;
    ar8030_nco_shift_ci16(NULL, 8, 1000.0, 1e6);
    ar8030_nco_shift_ci16(iq, 0, 1000.0, 1e6);
    ar8030_nco_shift_ci16(iq, 8, 0.0, 1e6);
    ar8030_nco_shift_ci16(iq, 8, 1000.0, 0.0);
    EXPECT_EQ(iq[0].i, 1000);
}

static void test_ddc_guards(void) {
    ar8030_ddc d;
    EXPECT_EQ(ar8030_ddc_init(NULL, 35, 96, 16), -1);
    EXPECT_EQ(ar8030_ddc_init(&d, 0, 96, 16), -1);
    EXPECT_EQ(ar8030_ddc_init(&d, 35, 96, 7), -1);
    EXPECT_EQ(ar8030_ddc_init(&d, 35, 96, 8), 0);
    EXPECT_EQ(ar8030_ddc_init(&d, 35, 96, 264), -1);
    EXPECT_EQ(ar8030_ddc_init(&d, 35, 96, 256), 0);
    ar8030_ddc_free(&d);
    EXPECT_EQ(ar8030_ddc_init(&d, 35, 96, 16), 0);
    ar8030_ddc_free(&d);
    ar8030_ddc_free(NULL);

    ar8030_ci16 in[64];
    ar8030_cf out[8];
    memset(in, 0, sizeof in);
    EXPECT_EQ(ar8030_ddc_run(NULL, in, 64, 0.0, 15.36e6, out, 8), (size_t)0);
    EXPECT_EQ(ar8030_ddc_init(&d, 35, 96, 16), 0);
    EXPECT_EQ(ar8030_ddc_run(&d, in, 0, 0.0, 15.36e6, out, 8), (size_t)0);
    EXPECT_EQ(ar8030_ddc_run(&d, in, 64, 0.0, 0.0, out, 8), (size_t)0);
    ar8030_ddc_free(&d);
}

static void test_cp_sync_guards(void) {
    enum { VALID_ANT_LEN = AR8030_DL_SYMBOLS * AR8030_SYM_5M + 16 };
    ar8030_cf buf[VALID_ANT_LEN];
    const ar8030_cf *ant[AR8030_MAX_ANT] = { buf };
    int off;
    float eps;
    memset(buf, 0, sizeof buf);
    EXPECT_EQ(ar8030_cp_sync_5m(NULL, 1, 4096, 0, 10, &off, &eps), -1);
    EXPECT_EQ(ar8030_cp_sync_5m(ant, 0, 4096, 0, 10, &off, &eps), -1);
    EXPECT_EQ(ar8030_cp_sync_5m(ant, 5, 4096, 0, 10, &off, &eps), -1);
    EXPECT_EQ(ar8030_cp_sync_5m(ant, 1, 4096, -1, 10, &off, &eps), -1);
    EXPECT_EQ(ar8030_cp_sync_5m(ant, 1, 4096, 0, 0, &off, &eps), -1);
    EXPECT_EQ(ar8030_cp_sync_5m(ant, 1, 100, 0, 200, &off, &eps), -2);
    EXPECT_EQ(ar8030_cp_sync_5m(ant, 1, VALID_ANT_LEN, 0, 10, &off, &eps), 0);
}

static void test_extract_guards(void) {
    ar8030_cf buf[50000];
    ar8030_cf *sym = buf;
    const ar8030_cf *ant[AR8030_MAX_ANT] = { buf };
    ar8030_cf *sym_out[AR8030_MAX_ANT] = { sym };
    float noise[AR8030_MAX_ANT];
    EXPECT_EQ(ar8030_extract_symbols_5m(NULL, 1, 50000, 0, 0.0f, sym_out, noise), -1);
    EXPECT_EQ(ar8030_extract_symbols_5m(ant, 1, 50000, -1, 0.0f, sym_out, noise), -1);
    EXPECT_EQ(ar8030_extract_symbols_5m(ant, 1, 100, 0, 0.0f, sym_out, noise), -2);
    EXPECT_EQ(ar8030_extract_symbols_5m(ant, 1, 50000, 0, 0.0f, NULL, noise), -1);
    EXPECT_EQ(ar8030_extract_symbols_5m(ant, 1, 50000, 0, 0.0f, sym_out, NULL), -1);
}

static void test_pilot_lock_guards(void) {
    uint16_t pilots[AR8030_DL_DATA_SYMBOLS * AR8030_WIDE_PILOTS];
    int8_t signs[AR8030_DL_DATA_SYMBOLS * AR8030_WIDE_PILOTS];
    ar8030_cf sym[6 * AR8030_TONES_5M];
    memset(sym, 0, sizeof sym);
    ar8030_gen_pilots_5m(pilots, signs, NULL);
    EXPECT_NEAR(ar8030_find_pilot_lock_5m(NULL, 10, pilots, signs, 0, NULL), 0.0f, 0.0f);
    EXPECT_NEAR(ar8030_find_pilot_lock_5m(sym, 6, pilots, signs, 0, NULL), 0.0f, 0.0f);
    EXPECT_NEAR(ar8030_pilot_score_5m(NULL, 10, pilots, signs, 0, 0), 0.0f, 0.0f);
}

static void test_ldpc_map_guards(void) {
    ar8030_ldpc_map m;
    EXPECT_EQ(ar8030_ldpc_map_make(NULL, 3), -1);
    EXPECT_EQ(ar8030_ldpc_map_make(&m, -99), -1);
    ar8030_ldpc_map_free(NULL);
    ar8030_ldpc_map_free(&m);
}

static void test_words_table_guards(void) {
    ar8030_words_tab w;
    uint16_t map[2 * AR8030_LDPC_N];
    memset(map, 0, sizeof map);
    EXPECT_EQ(ar8030_words_table(&w, map, 3, AR8030_LDPC_R12, 2), -1); /* 3*2304 != all */
    EXPECT_EQ(ar8030_words_table(&w, map, 1, AR8030_LDPC_R12, 1), 0);
}

int main(void) {
    test_resampler_guards();
    test_nco_guards();
    test_ddc_guards();
    test_cp_sync_guards();
    test_extract_guards();
    test_pilot_lock_guards();
    test_ldpc_map_guards();
    test_words_table_guards();
    return ar8030_harness_exit();
}