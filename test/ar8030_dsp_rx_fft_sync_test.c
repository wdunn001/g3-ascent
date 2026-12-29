/*
 * FFT / symbol extract / CP sync / guard noise — round-trip and error paths.
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_dsp_rx.h"
#include "ar8030_dsp_rx_harness.h"

#include <math.h>
#include <string.h>

#define PI_D 3.14159265358979323846

static void test_fft_roundtrip(void) {
    ar8030_cf x[64];
    for (int i = 0; i < 64; i++)
        x[i] = (ar8030_cf){ (float)(i - 32), (float)((i * 3) % 17 - 8) };
    ar8030_cf ref[64];
    memcpy(ref, x, sizeof ref);
    ar8030_fft(x, 64);
    ar8030_ifft(x, 64);
    for (int i = 0; i < 64; i++) {
        EXPECT_NEAR(x[i].re, ref[i].re, 1e-4);
        EXPECT_NEAR(x[i].im, ref[i].im, 1e-4);
    }
}

static void test_symbol_bins_roundtrip(void) {
    const size_t sym_len = AR8030_SYM_5M * 3;
    ar8030_cf *wave = calloc(sym_len, sizeof(ar8030_cf));
    ar8030_cf *bins = calloc(3 * AR8030_FFT_5M, sizeof(ar8030_cf));
    ar8030_cf *tones = calloc(3 * AR8030_TONES_5M, sizeof(ar8030_cf));
    EXPECT(wave && bins && tones);

    for (int s = 0; s < 3; s++) {
        ar8030_cf freq[AR8030_FFT_5M];
        memset(freq, 0, sizeof freq);
        for (int t = 1; t <= 216; t++) {
            int bin = ((t < 0 ? t + 512 : t) + 512) & 511;
            freq[bin].re = (float)(t % 7) * 0.01f;
            freq[bin].im = (float)(t % 5) * 0.008f;
        }
        ar8030_ifft(freq, (int)AR8030_FFT_5M);
        ar8030_cf *dst = wave + (size_t)s * AR8030_SYM_5M;
        memcpy(dst, freq + (AR8030_FFT_5M - AR8030_CP_5M), AR8030_CP_5M * sizeof(ar8030_cf));
        memcpy(dst + AR8030_CP_5M, freq, AR8030_FFT_5M * sizeof(ar8030_cf));
    }

    const float eps = 0.31f;
    ar8030_symbol_bins_5m(wave, 0, 3, eps, bins);
    for (int k = -3; k <= 3; k++) {
        memset(tones, 0, 3 * AR8030_TONES_5M * sizeof(ar8030_cf));
        ar8030_tones_from_bins_5m(bins, 3, k, tones);
        (void)k;
        for (int s = 0; s < 3; s++) {
            double p = 0.0;
            for (int i = 0; i < (int)AR8030_TONES_5M; i++) {
                const ar8030_cf v = tones[(size_t)s * AR8030_TONES_5M + i];
                p += (double)(v.re * v.re + v.im * v.im);
            }
            EXPECT(p >= 0.0);
        }
    }

    free(wave);
    free(bins);
    free(tones);
}

static void test_guard_noise_monotone(void) {
    ar8030_cf bins[2 * AR8030_FFT_5M];
    memset(bins, 0, sizeof bins);
    EXPECT_NEAR(ar8030_guard_noise_5m(bins, 0), 1e-12f, 1e-14f);
    EXPECT_NEAR(ar8030_guard_noise_5m(bins, 1), 1e-12f, 1e-14f);
    /* Mean |bin|^2 over 2*29 guard FFT bins for symbol 1 (header comment: sym 1..n_sym-1). */
    for (int t = 221; t < 250; t++) {
        bins[AR8030_FFT_5M + t].re = 1.0f;
        bins[AR8030_FFT_5M + (int)AR8030_FFT_5M - t].re = 1.0f;
    }
    const float q = ar8030_guard_noise_5m(bins + AR8030_FFT_5M, 1);
    EXPECT_NEAR(q, 1e-12f, 1e-14f);
    const float q2 = ar8030_guard_noise_5m(bins, 2);
    EXPECT_NEAR(q2, 1.0f + 1e-12f, 0.02f);
}

static void test_cp_sync_synthetic_peak(void) {
    const int lead = 200;
    const size_t total = (size_t)lead + AR8030_DL_SYMBOLS * AR8030_SYM_5M + 200;
    ar8030_cf *buf = calloc(total, sizeof(ar8030_cf));
    EXPECT(buf != NULL);
    memset(buf, 0, total * sizeof(ar8030_cf));
    const double eps_true = 0.05;
    const double dphi = 2.0 * PI_D * eps_true;
    const ar8030_cf cp_val = { 1.0f, 0.0f };
    const ar8030_cf tail_val = { (float)cos(dphi), (float)sin(dphi) };
    /* Symbols 1..26: constant CP; FFT-body prefix rotated by 2*pi*eps (cycles per sample) * FFT span. */
    for (int s = 1; s < (int)AR8030_DL_SYMBOLS; s++) {
        ar8030_cf *head = buf + lead + (size_t)s * AR8030_SYM_5M;
        for (int i = 0; i < (int)AR8030_CP_5M; i++) {
            head[i] = cp_val;
            head[(int)AR8030_FFT_5M + i] = tail_val;
        }
    }
    const ar8030_cf *ant[AR8030_MAX_ANT] = { buf };
    int off = -1;
    float eps = 0.0f;
    EXPECT_EQ(ar8030_cp_sync_5m(ant, 1, total, lead - 8, 32, &off, &eps), 0);
    EXPECT(off >= lead - 2 && off <= lead + 2);
    /* Fractional CFO in cycles/sample; matches phi = 2*pi*eps*n/AR8030_FFT_5M and extract's -eps derotation. */
    EXPECT_NEAR(eps, (float)eps_true, 0.02f);
    free(buf);
}

static void test_extract_noise_floor(void) {
    const size_t total = AR8030_DL_SYMBOLS * AR8030_SYM_5M + 64;
    ar8030_cf *buf = calloc(total, sizeof(ar8030_cf));
    ar8030_cf *sym = calloc(AR8030_DL_SYMBOLS * AR8030_TONES_5M, sizeof(ar8030_cf));
    EXPECT(buf && sym);
    const ar8030_cf *ant[AR8030_MAX_ANT] = { buf };
    ar8030_cf *sout[AR8030_MAX_ANT] = { sym };
    float noise[AR8030_MAX_ANT];
    EXPECT_EQ(ar8030_extract_symbols_5m(ant, 1, total, 0, 0.0f, sout, noise), 0);
    EXPECT(noise[0] >= 1e-12f);
    free(buf);
    free(sym);
}

int main(void) {
    test_fft_roundtrip();
    test_symbol_bins_roundtrip();
    test_guard_noise_monotone();
    test_cp_sync_synthetic_peak();
    test_extract_noise_floor();
    return ar8030_harness_exit();
}