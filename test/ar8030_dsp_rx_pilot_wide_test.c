/*
 * Pilot comb, equalize edge cases, demod guards, header rate marks.
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_dsp_rx.h"
#include "ar8030_dsp_rx_harness.h"

#include <math.h>
#include <string.h>

static int ref_shift_idx(uint16_t idx, int shift) {
    int t = ar8030_tone_5m((int)idx) + shift;
    if (t == 0 || t < -216 || t > 216)
        return -1;
    return (t < 0) ? (t + 216) : (t + 215);
}

static void test_tone_map_involution(void) {
    for (int idx = 0; idx < (int)AR8030_TONES_5M; idx++) {
        const int t = ar8030_tone_5m(idx);
        EXPECT(t != 0);
        EXPECT(t >= -216 && t <= 216);
        const int back = (t < 0) ? (uint16_t)(t + 216) : (uint16_t)(t + 215);
        EXPECT_EQ(back, idx);
    }
}

static void test_shift_tone_via_equalize(void) {
    uint16_t pilots[AR8030_DL_DATA_SYMBOLS * AR8030_WIDE_PILOTS];
    int8_t signs[AR8030_DL_DATA_SYMBOLS * AR8030_WIDE_PILOTS];
    ar8030_gen_pilots_5m(pilots, signs, NULL);
    for (int j = 0; j < AR8030_WIDE_PILOTS; j++)
        signs[j] = 1;

    ar8030_cf sym[AR8030_TONES_5M];
    ar8030_cf y[AR8030_TONES_5M];
    const ar8030_cf *ants[AR8030_MAX_ANT] = { sym };
    memset(sym, 0, sizeof sym);
    for (int shift = -2; shift <= 2; shift++) {
        memset(y, 0, sizeof y);
        ar8030_pilot_equalize_symbol_5m(ants, 1, pilots, signs, shift, y);
        for (int j = 0; j < AR8030_WIDE_PILOTS; j++) {
            const int i = ref_shift_idx(pilots[j], shift);
            if (i < 0)
                continue;
            EXPECT_NEAR(y[i].re, 0.0f, 1e-6f);
            EXPECT_NEAR(y[i].im, 0.0f, 1e-6f);
        }
    }
    ar8030_pilot_equalize_symbol_5m(ants, 1, pilots, signs, 50, y);
    for (int i = 0; i < (int)AR8030_TONES_5M; i++) {
        EXPECT_NEAR(y[i].re, 0.0f, 0.0f);
        EXPECT_NEAR(y[i].im, 0.0f, 0.0f);
    }
}

static void test_pilot_equalize_one_pilot_zeros(void) {
    uint16_t pilots[AR8030_WIDE_PILOTS];
    int8_t signs[AR8030_WIDE_PILOTS];
    ar8030_cf sym[AR8030_TONES_5M];
    ar8030_cf y[AR8030_TONES_5M];
    const ar8030_cf *ants[AR8030_MAX_ANT] = { sym };
    memset(sym, 0, sizeof sym);
    for (int j = 0; j < AR8030_WIDE_PILOTS; j++) {
        pilots[j] = 215; /* tone -1 -> invalid when shift=+1 (maps to DC). */
        signs[j] = 1;
    }
    pilots[0] = 214; /* tone -2 -> valid when shift=+1 (maps to tone -1). */
    sym[214] = (ar8030_cf){ 1.0f, 0.0f };
    ar8030_pilot_equalize_symbol_5m(ants, 1, pilots, signs, 1, y);
    for (int i = 0; i < (int)AR8030_TONES_5M; i++) {
        EXPECT_NEAR(y[i].re, 0.0f, 0.0f);
        EXPECT_NEAR(y[i].im, 0.0f, 0.0f);
    }
}

static void test_demod_bad_bits_per_tone(void) {
    ar8030_cf block[AR8030_DL_SYMBOLS * AR8030_TONES_5M];
    uint16_t pilots[AR8030_DL_DATA_SYMBOLS * AR8030_WIDE_PILOTS];
    int8_t signs[AR8030_DL_DATA_SYMBOLS * AR8030_WIDE_PILOTS];
    uint16_t data[AR8030_DL_DATA_SYMBOLS * AR8030_WIDE_DATA_TONES];
    uint8_t bits[64];
    uint8_t *bout[2] = { bits, NULL };
    memset(block, 0, sizeof block);
    ar8030_gen_pilots_5m(pilots, signs, data);
    ar8030_demod_wide_5m(block, NULL, data, pilots, signs, 8, bout, NULL, NULL);
    ar8030_demod_wide_5m(block, NULL, data, pilots, signs, 4, bout, NULL, NULL);
}

static void test_header_rate_mcs3(void) {
    ar8030_cf hdr[2 * AR8030_TONES_5M];
    memset(hdr, 0, sizeof hdr);
    for (int m = 0; m < FPVOS_MARKS; m++) {
        const ar8030_rate_mark *k = &ar8030_rate_marks[m];
        if (k->positive & 1u)
            hdr[k->at].re = 1.0f;
        else
            hdr[k->at].re = -1.0f;
    }
    int sign = 0;
    const int rate = ar8030_header_rate(hdr, 0, &sign);
    EXPECT_EQ(rate, 0);
    EXPECT(sign == 1 || sign == -1);
}

int main(void) {
    test_tone_map_involution();
    test_shift_tone_via_equalize();
    test_pilot_equalize_one_pilot_zeros();
    test_demod_bad_bits_per_tone();
    test_header_rate_mcs3();
    return ar8030_harness_exit();
}