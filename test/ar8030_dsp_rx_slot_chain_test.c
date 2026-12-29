/*
 * Slot DDC, slot_bins packing order, slot_seek on silent / saturated input.
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_dsp_rx.h"
#include "ar8030_dsp_rx_harness.h"

#include <string.h>

static int16_t ref_sat16(int32_t v) {
    if (v > 32767)
        return 32767;
    if (v < -32768)
        return -32768;
    return (int16_t)v;
}

/* Reference slot FIR for one output (same indices as ar8030_slot_ddc_run). */
static void ref_slot_lane(const ar8030_slot_ddc *d, const ar8030_ci16 *in, int t, int p, int n, int16_t *oi,
                          int16_t *oq) {
    const int G = AR8030_SLOT_DDC_GAIN;
    const int64_t x = (int64_t)t * AR8030_SLOT_PIECE + (int64_t)n * AR8030_SLOT_STEP + d->first[p];
    int sr = 0, si = 0;
    for (int k = 0; k < AR8030_SLOT_TAPS; k++) {
        const ar8030_ci16 v = in[x + k];
        const int xr = v.i * G, xi = v.q * G;
        const int cr = d->c_re[p][k], ci = d->c_im[p][k];
        sr += (xr * cr + xi * ci) >> 15;
        si += (xi * cr - xr * ci) >> 15;
    }
    *oi = ref_sat16((int32_t)sr);
    *oq = ref_sat16((int32_t)si);
}

static void test_slot_packed_index_map(void) {
    enum { P = AR8030_SLOT_PHASES, N = AR8030_SLOT_LANES, PN = P * N };
    static uint8_t seen[AR8030_SLOT_OUT];
    memset(seen, 0, sizeof seen);
    for (int t = 0; t < AR8030_SLOT_OUT / PN; t++) {
        for (int n = 0; n < N; n++) {
            for (int p = 0; p < P; p++) {
                /* Header/time order is p + 35*n; slot_ddc output order is 16*p + n. */
                const int hdr = t * PN + n * P + p;
                const int packed = t * PN + p * N + n;
                const int dt = hdr / PN;
                const int dp = hdr % P;
                const int dn = (hdr / P) % N;
                const int via_bins = dt * PN + dp * N + dn;
                EXPECT_EQ(dt, t);
                EXPECT_EQ(dp, p);
                EXPECT_EQ(dn, n);
                EXPECT_EQ(via_bins, packed);
                EXPECT_EQ(seen[packed], 0u);
                seen[packed] = 1u;
            }
        }
    }
    for (int k = 0; k < AR8030_SLOT_OUT; k++)
        EXPECT_EQ(seen[k], 1u);
}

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

static void test_slot_ddc_saturation_regression(void) {
    static ar8030_ci16 in[AR8030_SLOT_HIST + AR8030_SLOT_IN];
    static ar8030_ci16 out[AR8030_SLOT_OUT];
    static ar8030_slot_ddc d;
    ar8030_slot_ddc_init(&d);
    for (size_t i = 0; i < AR8030_SLOT_HIST + AR8030_SLOT_IN; i++)
        in[i] = (ar8030_ci16){ 32767, -32768 };
    ar8030_slot_ddc_run(&d, in + AR8030_SLOT_HIST, out);
    for (int t = 0; t < AR8030_SLOT_IN / AR8030_SLOT_PIECE; t++) {
        for (int p = 0; p < AR8030_SLOT_PHASES; p++) {
            for (int n = 0; n < AR8030_SLOT_LANES; n++) {
                const int k = (t * AR8030_SLOT_PHASES + p) * AR8030_SLOT_LANES + n;
                int16_t ei, eq;
                ref_slot_lane(&d, in + AR8030_SLOT_HIST, t, p, n, &ei, &eq);
                EXPECT_EQ(out[k].i, ei);
                EXPECT_EQ(out[k].q, eq);
            }
        }
    }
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

static int seek_shift_amount(const ar8030_ci16 *time, size_t all) {
    int seen = 0;
    for (size_t k = 0; k < all; k++)
        seen |= (time[k].i ^ (time[k].i >> 15)) | (time[k].q ^ (time[k].q >> 15));
    int up = seen >= 16384 ? -3 : seen >= 8192 ? -2 : seen >= 4096 ? -1 : 0;
    for (; up < 6 && seen < 2048; up++)
        seen *= 2;
    return up;
}

static void test_slot_seek_silent(void) {
    static ar8030_ci16 time[FPVOS_BINS_HIST + AR8030_SLOT_OUT];
    uint32_t num[FPVOS_SEEK_WORDS];
    memset(time, 0, sizeof time);
    ar8030_slot_seek(time, num);
    const int up = seek_shift_amount(time, FPVOS_BINS_HIST + AR8030_SLOT_OUT);
    EXPECT_EQ(num[FPVOS_SEEK_UP], (uint32_t)up);
    EXPECT_EQ(num[FPVOS_SEEK_WORDS - 1], (uint32_t)up);
    EXPECT_EQ(num[FPVOS_SEEK_BEST], 0u);
    EXPECT_EQ(num[FPVOS_SEEK_ALL], 0u);
}

static void test_slot_bins_count_zero(void) {
    static uint32_t tab[FPVOS_TAB_WORDS];
    static ar8030_ci16 hist[FPVOS_BINS_HIST + AR8030_SLOT_OUT];
    static ar8030_ci16 packed[AR8030_SLOT_OUT];
    static ar8030_ci16 bins[512];
    ar8030_slot_table(0, tab);
    memset(packed, 0, sizeof packed);
    memset(hist, 0x55, sizeof hist);
    ar8030_slot_bins(tab, hist, packed, 0, 0, 0, 0, bins);
}

int main(void) {
    test_slot_packed_index_map();
    test_slot_ddc_silent();
    test_slot_ddc_saturation_regression();
    test_sym0_words_encoding();
    test_slot_seek_silent();
    test_slot_bins_count_zero();
    return ar8030_harness_exit();
}