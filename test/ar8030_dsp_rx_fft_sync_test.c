/*
 * FFT round trip, guard noise, CP sync and the noise floor of symbol extraction.
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_dsp_rx.h"
#include "ar8030_dsp_rx_harness.h"

#include <math.h>
#include <stdlib.h>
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
    const size_t tail = 100;
    const size_t burst_5m = (size_t)lead + AR8030_DL_SYMBOLS * AR8030_SYM_5M + tail;
    const double eps_true = 0.05;

    ar8030_cf tx_syms[AR8030_DL_SYMBOLS * AR8030_TONES_5M];
    for (int s = 0; s < (int)AR8030_DL_SYMBOLS; s++) {
        for (int i = 0; i < (int)AR8030_TONES_5M; i++) {
            const float b = ((s + i) & 1) ? 1.0f : -1.0f;
            tx_syms[s * (int)AR8030_TONES_5M + i] = (ar8030_cf){ b, 0.0f };
        }
    }

    ar8030_cf *base = calloc(burst_5m, sizeof(ar8030_cf));
    EXPECT(base != NULL);
    for (int s = 0; s < (int)AR8030_DL_SYMBOLS; s++) {
        ar8030_cf freq[AR8030_FFT_5M];
        memset(freq, 0, sizeof freq);
        for (int i = 0; i < (int)AR8030_TONES_5M; i++) {
            const int bin = (ar8030_tone_5m(i) + (int)AR8030_FFT_5M) & (int)(AR8030_FFT_5M - 1u);
            freq[bin] = tx_syms[s * (int)AR8030_TONES_5M + i];
        }
        ar8030_ifft(freq, (int)AR8030_FFT_5M);
        ar8030_cf *dst = base + (size_t)lead + (size_t)s * AR8030_SYM_5M;
        memcpy(dst, freq + (AR8030_FFT_5M - AR8030_CP_5M), AR8030_CP_5M * sizeof(ar8030_cf));
        memcpy(dst + AR8030_CP_5M, freq, AR8030_FFT_5M * sizeof(ar8030_cf));
    }

    ar8030_cf *cfo = malloc(burst_5m * sizeof(ar8030_cf));
    EXPECT(cfo != NULL);
    for (size_t n = 0; n < burst_5m; n++) {
        const double phi = 2.0 * PI_D * eps_true * (double)n / (double)AR8030_FFT_5M;
        const float cr = (float)cos(phi), ci = (float)sin(phi);
        cfo[n].re = base[n].re * cr - base[n].im * ci;
        cfo[n].im = base[n].re * ci + base[n].im * cr;
    }
    free(base);

    const size_t len_15m = (burst_5m * 96u) / 35u + 64u;
    ar8030_ci16 *iq = malloc(len_15m * sizeof(ar8030_ci16));
    ar8030_cf *rx = calloc(burst_5m + 64u, sizeof(ar8030_cf));
    EXPECT(iq && rx);
    ar8030_resampler up, down;
    EXPECT_EQ(ar8030_resampler_init(&up, 96, 35, 16), 0);
    EXPECT_EQ(ar8030_resampler_init(&down, 35, 96, 16), 0);
    const size_t got15 = ar8030_resample_cf_to_ci16(&up, cfo, burst_5m, iq, len_15m, 90000.0f);
    const size_t rx_len = ar8030_resample_ci16_to_cf(&down, iq, got15, rx, burst_5m + 64u);
    ar8030_resampler_free(&up);
    ar8030_resampler_free(&down);
    free(cfo);
    free(iq);

    const ar8030_cf *ant[AR8030_MAX_ANT] = { rx };
    int off = -1;
    float eps = 0.0f;
    EXPECT_EQ(ar8030_cp_sync_5m(ant, 1, rx_len, lead - 8, 32, &off, &eps), 0);
    EXPECT(off >= lead - 2 && off <= lead + 2);
    EXPECT_NEAR(eps, (float)eps_true, 0.02f);
    free(rx);
}

static void test_extract_noise_floor(void) {
    const size_t total = AR8030_DL_SYMBOLS * AR8030_SYM_5M + 64;
    ar8030_cf *buf = calloc(total, sizeof(ar8030_cf));
    ar8030_cf *sym = calloc(AR8030_DL_SYMBOLS * AR8030_TONES_5M, sizeof(ar8030_cf));
    EXPECT(buf && sym);
    const ar8030_cf *ant[AR8030_MAX_ANT] = { buf };
    ar8030_cf *sout[AR8030_MAX_ANT] = { sym };
    float noise[AR8030_MAX_ANT];
    for (size_t i = 0; i < AR8030_DL_SYMBOLS * AR8030_TONES_5M; i++) sym[i] = (ar8030_cf){ 1.0f, 1.0f };
    EXPECT_EQ(ar8030_extract_symbols_5m(ant, 1, total, 0, 0.0f, sout, noise), 0);
    EXPECT_NEAR(noise[0], 1e-12f, 1e-15f); /* silence: the least it says, so that nothing is divided by 0 */
    for (size_t i = 0; i < AR8030_DL_SYMBOLS * AR8030_TONES_5M; i++) EXPECT(sym[i].re == 0.0f && sym[i].im == 0.0f);
    free(buf);
    free(sym);
}

/* A burst of known tones, its carrier 0.2 tones and then 3 whole ones more off, on two antennas, the second fainter and with noise. The
 * timing is found on them together, the tones come back, and the noise is what the guard bins hold. */
static void test_burst_back_to_tones(void) {
    enum { N = AR8030_TONES_5M, SYMS = AR8030_DL_SYMBOLS, LEAD = 77, LEN = LEAD + (int)SYMS * (int)AR8030_SYM_5M + 60 };
    static ar8030_cf sent[SYMS * N], air[2][LEN], got[2][SYMS * N], bins[SYMS * 512], tones[SYMS * N];
    const double level[2] = { 1.0, 0.25 }, eps = 0.2, sigma = 0.004;
    for (int i = 0; i < (int)SYMS * N; i++)
        sent[i] = (ar8030_cf){ ar8030_harness_random() >> 31 ? 1.0f : -1.0f, ar8030_harness_random() >> 31 ? 1.0f : -1.0f };
    for (int whole = 0; whole < 4; whole += 3) {
        for (int i = 0; i < LEN; i++) for (int a = 0; a < 2; a++) {
            double g[2] = { -6.0, -6.0 };
            for (int k = 0; k < 24; k++) g[k & 1] += ar8030_harness_random() / 4294967296.0;
            air[a][i] = (ar8030_cf){ (float)(a * sigma * g[0]), (float)(a * sigma * g[1]) };
        }
        for (int s = 0; s < (int)SYMS; s++) {
            ar8030_cf z[512];
            memset(z, 0, sizeof z);
            for (int i = 0; i < N; i++) z[(i < N / 2 ? i - N / 2 : i - N / 2 + 1) & 511] = sent[s * N + i];
            ar8030_ifft(z, 512);
            for (int i = 0; i < (int)AR8030_SYM_5M; i++) {
                const int n = s * (int)AR8030_SYM_5M + i;
                const ar8030_cf v = z[(i - (int)AR8030_CP_5M) & 511];
                const double at = 2.0 * PI_D * (eps + whole) * n / 512.0, c = cos(at), d = sin(at);
                for (int a = 0; a < 2; a++) {
                    air[a][LEAD + n].re += (float)(level[a] * (v.re * c - v.im * d));
                    air[a][LEAD + n].im += (float)(level[a] * (v.re * d + v.im * c));
                }
            }
        }
        const ar8030_cf *ant[AR8030_MAX_ANT] = { air[0], air[1] };
        ar8030_cf *out[AR8030_MAX_ANT] = { got[0], got[1] };
        float noise[AR8030_MAX_ANT] = { 0.0f }, found = 9.0f;
        int off = -1;
        EXPECT_EQ(ar8030_cp_sync_5m(ant, 2, LEN, 40, 60, &off, &found), 0);
        EXPECT_EQ(off, LEAD);
        EXPECT_NEAR(found, eps, 0.002); /* the part of a tone: whole ones do not show in the prefixes */
        if (!whole) {
            EXPECT_EQ(ar8030_extract_symbols_5m(ant, 2, LEN, LEAD, (float)eps, out, noise), 0);
            for (int a = 0; a < 2; a++) for (int i = 0; i < (int)SYMS * N; i++)
                EXPECT(hypot(got[a][i].re / level[a] - sent[i].re, got[a][i].im / level[a] - sent[i].im) < (a ? 2.5 : 0.01));
            EXPECT(noise[0] < 1e-4f);
            EXPECT(fabs(noise[1] / (2.0 * 512.0 * sigma * sigma) - 1.0) < 0.15); /* 512 samples' power, 1508 bins averaged */
            EXPECT_EQ(ar8030_extract_symbols_5m(ant, 2, LEAD + SYMS * AR8030_SYM_5M - 1, LEAD, 0.0f, out, noise), -2);
        }
        ar8030_symbol_bins_5m(air[0], LEAD, (int)SYMS, (float)eps, bins);
        ar8030_tones_from_bins_5m(bins, (int)SYMS, whole, tones);
        for (int i = 0; i < (int)SYMS * N; i++) EXPECT(hypot(tones[i].re - sent[i].re, tones[i].im - sent[i].im) < 0.01);
    }
}

int main(void) {
    test_fft_roundtrip();
    test_guard_noise_monotone();
    test_cp_sync_synthetic_peak();
    test_extract_noise_floor();
    test_burst_back_to_tones();
    return ar8030_harness_exit();
}
