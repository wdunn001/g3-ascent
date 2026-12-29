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
    ar8030_ddc_free(&d);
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

/* The functions without a result leave what they were to fill alone when they refuse */
static int untouched(const void *p, size_t n) {
    const uint8_t *b = p;
    for (size_t i = 0; i < n; i++) if (b[i] != 0x5au) return 0;
    return 1;
}

static void test_equalizers_refuse(void) {
    static uint16_t pilots[AR8030_DL_DATA_SYMBOLS * AR8030_WIDE_PILOTS];
    static int8_t signs[AR8030_DL_DATA_SYMBOLS * AR8030_WIDE_PILOTS];
    static ar8030_cf sym[AR8030_DL_SYMBOLS * AR8030_TONES_5M], y[AR8030_DL_SYMBOLS * AR8030_TONES_5M];
    const ar8030_cf *ants[AR8030_MAX_ANT] = { sym, sym, sym, sym };
    const float noise[AR8030_MAX_ANT] = { 1.0f, 1.0f, 1.0f, 1.0f };
    float sure[AR8030_TONES_5M];
    for (size_t i = 0; i < sizeof sym / sizeof sym[0]; i++) sym[i] = (ar8030_cf){ 1.0f, 1.0f };
    ar8030_gen_pilots_5m(pilots, signs, NULL);
    memset(y, 0x5a, sizeof y);
    memset(sure, 0x5a, sizeof sure);
    ar8030_pilot_equalize_symbol_5m(NULL, 1, pilots, signs, 0, y);
    ar8030_pilot_equalize_symbol_5m(ants, 1, NULL, signs, 0, y);
    ar8030_pilot_equalize_symbol_5m(ants, 1, pilots, NULL, 0, y);
    ar8030_pilot_equalize_symbol_5m(ants, 1, pilots, signs, 0, NULL);
    ar8030_pilot_equalize_symbol_5m(ants, 0, pilots, signs, 0, y);
    ar8030_pilot_equalize_symbol_5m(ants, AR8030_MAX_ANT + 1, pilots, signs, 0, y);
    ar8030_mrc_equalize_5m(NULL, noise, 1, y, sure);
    ar8030_mrc_equalize_5m(ants, NULL, 1, y, sure);
    ar8030_mrc_equalize_5m(ants, noise, 0, y, sure);
    ar8030_mrc_equalize_5m(ants, noise, AR8030_MAX_ANT + 1, y, sure);
    EXPECT(untouched(y, sizeof y) && untouched(sure, sizeof sure));
    ar8030_pilot_equalize_symbol_5m(ants, AR8030_MAX_ANT, pilots, signs, 0, y); /* and with all in order they do fill it */
    EXPECT(!untouched(y, AR8030_TONES_5M * sizeof *y) && untouched(y + AR8030_TONES_5M, sizeof *y));
    ar8030_mrc_equalize_5m(ants, noise, AR8030_MAX_ANT, y, sure);
    EXPECT(!untouched(y + AR8030_TONES_5M, sizeof *y) && !untouched(sure, sizeof sure));
}

static void test_demod_refuses(void) {
    enum { BLOCK = 12 * AR8030_WIDE_DATA_TONES * 6 };
    static uint16_t pilots[AR8030_DL_DATA_SYMBOLS * AR8030_WIDE_PILOTS], data[AR8030_DL_DATA_SYMBOLS * AR8030_WIDE_DATA_TONES];
    static int8_t signs[AR8030_DL_DATA_SYMBOLS * AR8030_WIDE_PILOTS], soft[2][BLOCK];
    static ar8030_cf y[AR8030_DL_SYMBOLS * AR8030_TONES_5M];
    static uint8_t bits[2][BLOCK / 8];
    uint8_t *b[2] = { bits[0], bits[1] };
    int8_t *s[2] = { soft[0], soft[1] };
    int bad[2] = { -7, -7 };
    for (size_t i = 0; i < sizeof y / sizeof y[0]; i++) y[i] = (ar8030_cf){ 1.0f, 1.0f };
    ar8030_gen_pilots_5m(pilots, signs, data);
    memset(bits, 0x5a, sizeof bits);
    memset(soft, 0x5a, sizeof soft);
    ar8030_demod_wide_5m(NULL, NULL, data, pilots, signs, 2, b, s, bad);
    ar8030_demod_wide_5m(y, NULL, NULL, pilots, signs, 2, b, s, bad);
    ar8030_demod_wide_5m(y, NULL, data, NULL, signs, 2, b, s, bad);
    ar8030_demod_wide_5m(y, NULL, data, pilots, NULL, 2, b, s, bad);
    for (int n = -1; n <= 9; n++) if (n != 2 && n != 4 && n != 6) ar8030_demod_wide_5m(y, NULL, data, pilots, signs, n, b, s, bad);
    EXPECT(untouched(bits, sizeof bits) && untouched(soft, sizeof soft) && bad[0] == -7 && bad[1] == -7);
    /* any of the results may be left out, and a block takes 384 tones * 12 symbols of bits, no more */
    ar8030_demod_wide_5m(y, NULL, data, pilots, signs, 6, NULL, NULL, NULL);
    b[0] = NULL, s[1] = NULL;
    ar8030_demod_wide_5m(y, NULL, data, pilots, signs, 2, b, s, bad);
    EXPECT(untouched(bits[0], sizeof bits[0]) && untouched(soft[1], sizeof soft[1]) && bad[0] >= 0 && bad[1] >= 0);
    EXPECT(!untouched(bits[1], BLOCK / 6 * 2 / 8) && untouched(bits[1] + BLOCK / 6 * 2 / 8, BLOCK / 6 * 4 / 8));
    EXPECT(!untouched(soft[0], BLOCK / 6 * 2) && untouched(soft[0] + BLOCK / 6 * 2, BLOCK / 6 * 4));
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
    test_equalizers_refuse();
    test_demod_refuses();
    test_ldpc_map_guards();
    test_words_table_guards();
    return ar8030_harness_exit();
}
