/*
 * ar8030_rx_wide_receive_test.c — ar8030_receive_wide() boundaries, error paths and MCS matrix at 10/20/40 MHz.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_rx_wide.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PI_D 3.14159265358979323846

enum { L = AR8030_LDPC_N, D = AR8030_DATA_MOST, P = AR8030_PILOTS_MOST, LEAD = 2200 };

static uint32_t g_seed = 0x9e3779b9u;
static uint32_t rnd(void) {
    g_seed ^= g_seed << 13;
    g_seed ^= g_seed >> 17;
    g_seed ^= g_seed << 5;
    return g_seed;
}
static float noise(void) {
    float sum = -6.0f;
    for (int i = 0; i < 12; i++) sum += (float)(rnd() / 4294967296.0);
    return sum;
}

static void encode(ar8030_ldpc_rate rate, uint8_t *word) {
    const int checks = ar8030_ldpc_checks(rate), rows = checks / AR8030_LDPC_Z, k = L - checks;
    uint8_t sum[AR8030_LDPC_CHECKS], unit[AR8030_LDPC_CHECKS], one[L] = { 0 };
    memset(word + k, 0, (size_t)checks);
    (void)ar8030_ldpc_syndrome_at(rate, word, NULL, sum);
    one[k] = 1u;
    (void)ar8030_ldpc_syndrome_at(rate, one, NULL, unit);
    int left = -1;
    for (int i = 0; i < AR8030_LDPC_Z; i++) {
        int odd = 0;
        for (int r = 0; r < rows; r++) odd ^= unit[r * AR8030_LDPC_Z + i];
        if (odd) left = i;
    }
    assert(left >= 0);
    for (int i = 0; i < AR8030_LDPC_Z; i++)
        for (int r = 0; r < rows; r++) word[k + (i - left + AR8030_LDPC_Z) % AR8030_LDPC_Z] ^= sum[r * AR8030_LDPC_Z + i];
    (void)ar8030_ldpc_syndrome_at(rate, word, NULL, sum);
    for (int r = 0; r + 1 < rows; r++)
        for (int i = 0; i < AR8030_LDPC_Z; i++) word[k + (r + 1) * AR8030_LDPC_Z + i] = sum[r * AR8030_LDPC_Z + i] ^ (r ? word[k + r * AR8030_LDPC_Z + i] : 0u);
    assert(ar8030_ldpc_syndrome_at(rate, word, NULL, NULL) == 0);
}

static int sym_len(int mhz) {
    const ar8030_width *w = ar8030_width_of(mhz);
    return w->fft + w->cp;
}

static int burst_need(int mhz) { return 27 * sym_len(mhz); }

static ar8030_ldpc_rate rate_for_mcs(int mcs) {
    if (mcs == 10) return AR8030_LDPC_R23;
    if (mcs == 8 || mcs == 5) return AR8030_LDPC_R34;
    return AR8030_LDPC_R12;
}

static void synthesize(int mhz, int mcs, double snr_db, double carrier, ar8030_cf *x, int len, int lead, uint8_t sent[2][AR8030_BYTES_WIDE]) {
    static uint16_t pilots[24 * P], data[24 * D];
    static uint32_t map[AR8030_WORDS_WIDE * L];
    static int8_t signs[24 * P];
    static uint8_t in_phase[24 * D], quadrature[24 * D], word[AR8030_WORDS_WIDE][L];
    static uint8_t air[AR8030_WORDS_WIDE * L], white[AR8030_BYTES_WIDE * 8];
    static ar8030_cf bins[AR8030_FFT_MOST];
    const ar8030_width *wd = ar8030_width_of(mhz);
    const int fft = wd->fft, cp = wd->cp, sym = fft + cp, mid = wd->mid, places = wd->places, tones = wd->data, np = wd->pilots;
    const ar8030_ldpc_rate rate = rate_for_mcs(mcs);
    const int k = L - ar8030_ldpc_checks(rate), words = ar8030_interleaver_wide(mhz, mcs, map);
    const int own = mcs == -1 ? tones / 2 : tones;
    const int held = words * L / (12 * own);
    const float size = (float)(sqrt(places / 2.0) * pow(10.0, -snr_db / 20.0));
    int index = 0;
    while (ar8030_rates_wide[index] != mcs) index++;
    assert(index < AR8030_RATES_WIDE);
    ar8030_tones_wide(mhz, pilots, signs, data, in_phase, quadrature);
    ar8030_data_scrambler(white, (size_t)(words * k));
    memset(sent, 0, (size_t)2 * AR8030_BYTES_WIDE);
    memset(x, 0, (size_t)len * sizeof(ar8030_cf));
    for (int s = 0; s < 27; s++) {
        memset(bins, 0, sizeof bins);
        for (int t = 1; t < places && s < 3; t++)
            if (t != mid && (s || t % 2)) bins[(t - mid + fft) % fft].re = rnd() >> 31 ? 1.0f : -1.0f;
        const ar8030_mark_wide *mark = mhz >= 20 ? ar8030_marks_20m : ar8030_marks_10m;
        const int nmark = mhz >= 20 ? AR8030_MARKS_20M : AR8030_MARKS_10M;
        for (int m = 0; m < nmark && s == 1; m++)
            bins[(mark[m].tone + fft) % fft].re = mark[m].positive >> index & 1 ? 1.0f : -1.0f;
        if (s >= 3) {
            const int d = s - 3, half = d / 12;
            if (d % 12 == 0) {
                for (int w = 0; w < words; w++) {
                    for (int i = 0; i < k; i++) word[w][i] = (uint8_t)(rnd() >> 31), sent[half][(w * k + i) / 8] |= (uint8_t)((word[w][i] ^ white[w * k + i]) << (7 - (w * k + i) % 8));
                    encode(rate, word[w]);
                    for (int i = 0; i < L; i++) air[map[w * L + i]] = word[w][i] ^ (i < k);
                }
            }
            for (int j = 0; j < np; j++) bins[(pilots[d * np + j] - mid + fft) % fft].re = signs[d * np + j];
            for (int j = 0; j < tones; j++) {
                const int jb = mcs == -1 ? j % own : j;
                const uint8_t *bit = air + ((d % 12) * own + jb) * held;
                if (held == 1) {
                    const float v = (bit[0] != in_phase[d * tones + j]) ? 1.0f : -1.0f;
                    bins[(data[d * tones + j] - mid + fft) % fft] = (ar8030_cf){ v, 0.0f };
                } else {
                    float v[2];
                    for (int a = 0; a < 2; a++, bit += held / 2) {
                        const float all = held == 4 ? (bit[1] ? 1.0f : 3.0f) / sqrtf(10.0f)
                                                    : (bit[1] ? (bit[2] ? 3.0f : 1.0f) : bit[2] ? 5.0f : 7.0f) / sqrtf(42.0f);
                        v[a] = (bit[0] != (a ? quadrature : in_phase)[d * tones + j]) ? all : -all;
                    }
                    bins[(data[d * tones + j] - mid + fft) % fft] = (ar8030_cf){ v[0], v[1] };
                }
            }
        }
        for (int t = 0; t < fft; t++) {
            const double a = 2.0 * PI_D * (t < fft / 2 ? t : t - fft) / (double)fft;
            const ar8030_cf h = { (float)(1.0 + 0.4 * cos(6.0 * a + 1.0)), (float)(-0.4 * sin(6.0 * a + 1.0)) }, v = bins[t];
            bins[t] = (ar8030_cf){ v.re * h.re - v.im * h.im, v.re * h.im + v.im * h.re };
        }
        ar8030_ifft(bins, fft);
        for (int i = 0; i < sym; i++) x[lead + s * sym + i] = bins[(i + fft - cp) % fft];
    }
    float loud = 0.0f;
    for (int i = lead; i < lead + 27 * sym; i++) loud += x[i].re * x[i].re + x[i].im * x[i].im;
    const float unit = sqrtf(loud / (27.0f * (float)sym) / 2.0f) * size / sqrtf(places / 2.0f) * sqrtf((float)fft / (float)(places - 2));
    for (int i = 0; i < len; i++) {
        const double a = 2.0 * PI_D * carrier * i / (double)fft + 0.7;
        const ar8030_cf v = x[i];
        x[i] = (ar8030_cf){ (float)(v.re * cos(a) - v.im * sin(a)) + unit * noise(), (float)(v.re * sin(a) + v.im * cos(a)) + unit * noise() };
    }
}

static void test_receive_invalid_mhz(void) {
    static ar8030_cf x[64];
    static ar8030_burst_wide b;
    memset(&b, 0, sizeof b);
    static const int bad[] = { 0, 5, 9, 11, 30 };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++)
        assert(ar8030_receive_wide(bad[i], x, 64, 0, 0, 0, &b) == -1);
}

/* A burst takes 27 symbols: with one sample less there is none, and nothing outside is read (exact blocks, ASan). */
static void test_receive_buffer_edges(void) {
    enum { LEN = LEAD + 27 * 2176 + 400 };
    static ar8030_cf x[LEN];
    static ar8030_burst_wide b;
    static uint8_t sent[2][AR8030_BYTES_WIDE];
    static const int mhz_tab[] = { 10, 20, 40 };
    for (size_t m = 0; m < sizeof mhz_tab / sizeof mhz_tab[0]; m++) {
        const int mhz = mhz_tab[m], need = burst_need(mhz);
        synthesize(mhz, 8, 26.0, -0.4, x, LEN, LEAD, sent);
        ar8030_cf *exact = malloc((size_t)need * sizeof *exact);
        assert(exact);
        memcpy(exact, x + LEAD, (size_t)need * sizeof *exact);
        assert(ar8030_receive_wide(mhz, exact, need, 0, 0, 0, &b) == 0 && b.at == 0 && b.mcs == 8);
        assert(ar8030_receive_wide(mhz, exact, need, 0, 200, 0, &b) == 0 && b.at == 0); /* what lies before the block or does not fit is left out */
        assert(ar8030_receive_wide(mhz, exact, need - 1, 0, 0, 0, &b) == -1);
        assert(ar8030_receive_wide(mhz, exact, need - 1, 0, 200, 0, &b) == -1);
        assert(ar8030_receive_wide(mhz, exact, need, 1, 0, 0, &b) == -1);
        assert(ar8030_receive_wide(mhz, exact, need, -201, 200, 0, &b) == -1);
        assert(ar8030_receive_wide(mhz, exact, 0, 0, 0, 0, &b) == -1);
        /* A burst that began before the block: symbol 0 is not in reach, and nothing before the block is read */
        memcpy(exact, x + LEAD + 300, (size_t)need * sizeof *exact);
        assert(ar8030_receive_wide(mhz, exact, need, 0, 6000, 0, &b) == -1);
        free(exact);
    }
}

static void test_receive_no_sync(void) {
    enum { LEN = LEAD + 27 * 2176 + 400 };
    static ar8030_cf quiet[LEN];
    static ar8030_burst_wide b;
    for (int i = 0; i < LEN; i++) quiet[i] = (ar8030_cf){ noise(), noise() };
    for (int m = 0; m < 3; m++) {
        const int mhz = (m == 0) ? 10 : (m == 1) ? 20 : 40;
        assert(ar8030_receive_wide(mhz, quiet, LEN, LEAD, 200, 0, &b) == -1);
    }
}

/* ar8030_rx_wide.h: symbol 0 begins within reach of at. The least coherence, 0.4, is not said there: a pin of the code. */
static void test_receive_reach_and_coherence(void) {
    enum { SHIFT = 500, LEN = LEAD + SHIFT + 27 * 2176 + 400 };
    static ar8030_cf x[LEN];
    static ar8030_burst_wide b;
    static uint8_t sent[2][AR8030_BYTES_WIDE];
    synthesize(20, 6, 28.0, 0.5, x, LEN, LEAD, sent);
    assert(ar8030_receive_wide(20, x, LEN, LEAD, 200, 0, &b) == 0);
    assert(b.coherence >= 0.4f);
    synthesize(20, 6, 28.0, 0.5, x, LEN, LEAD + SHIFT, sent);
    assert(ar8030_receive_wide(20, x, LEN, LEAD, 50, 0, &b) == -1);
    assert(ar8030_receive_wide(20, x, LEN, LEAD + SHIFT, 80, 0, &b) == 0);
    /* find_symbols(): o + 27*sym <= n for every o in [at-reach, at+reach]; tighten n at the early edge. */
    {
        const int at = LEAD + SHIFT, reach = 80, need = burst_need(20);
        assert(ar8030_receive_wide(20, x, at - reach + need - 1, at, reach, 0, &b) == -1);
    }
    /* ar8030_receive_wide(): coherence < 0.4 → -1; fix PRNG so SNR is not order-dependent. */
    g_seed = 0xc04d3e51u;
    synthesize(20, 6, -6.0, 0.0, x, LEN, LEAD, sent);
    assert(ar8030_receive_wide(20, x, LEN, LEAD, 200, 0, &b) == -1);
}

/* ar8030_rx_wide.h: at most `pair_passes` for a pair, 0: 6. A pair with a word that stays wrong takes all it may, so on a burst with
 * such words the most passes of a pair are the limit itself. That this seed at 11 dB gives such a burst is a pin. */
static void test_pair_passes(void) {
    enum { LEN = LEAD + 27 * 1088 + 400, MOST = 8 };
    static ar8030_cf x[LEN];
    static ar8030_burst_wide b[MOST + 1];
    static uint8_t sent[2][AR8030_BYTES_WIDE];
    g_seed = 0xa341316cu;
    synthesize(10, 8, 11.0, -0.4, x, LEN, LEAD, sent);
    for (int limit = 0; limit <= MOST; limit++) {
        assert(ar8030_receive_wide(10, x, LEN, LEAD + 60, 200, limit, &b[limit]) == 0 && b[limit].mcs == 8 && b[limit].words == 16);
        int most = 0;
        for (int h = 0; h < 2; h++) {
            for (int p = 0; p < b[limit].words / 2; p++) most = b[limit].passes[h][p] > most ? b[limit].passes[h][p] : most;
        }
        assert(most == (limit ? limit : 6));
    }
    assert(memcmp(b[0].passes, b[6].passes, sizeof b[0].passes) == 0 && memcmp(b[0].fails, b[6].fails, sizeof b[0].fails) == 0);
    assert(memcmp(b[0].data, b[6].data, sizeof b[0].data) == 0);
}

static void test_mhz_switch_clears_tables(void) {
    enum { LEN = LEAD + 27 * 2176 + 400 };
    static ar8030_cf x[LEN];
    static ar8030_burst_wide b;
    static uint8_t sent[2][AR8030_BYTES_WIDE];
    synthesize(10, 6, 28.0, -0.2, x, LEN, LEAD, sent);
    assert(ar8030_receive_wide(10, x, LEN, LEAD + 60, 200, 0, &b) == 0 && b.mcs == 6);
    synthesize(40, 8, 28.0, 0.9, x, LEN, LEAD, sent);
    assert(ar8030_receive_wide(40, x, LEN, LEAD + 60, 200, 0, &b) == 0 && b.mcs == 8);
    synthesize(20, 10, 28.0, -0.5, x, LEN, LEAD, sent);
    assert(ar8030_receive_wide(20, x, LEN, LEAD + 60, 200, 0, &b) == 0 && b.mcs == 10);
}

/* The prefixes tell the carrier only to a whole tone: at a half they may say either side of it. The search for the whole tone goes 2 either way,
 * so 2.5 tones are the most (a pin of the code: the header names no limit), and further off there is no burst rather than a wrong one. */
static void test_carrier(void) {
    enum { LEN = LEAD + 27 * 2176 + 400 };
    static ar8030_cf x[LEN];
    static ar8030_burst_wide b;
    static uint8_t sent[2][AR8030_BYTES_WIDE];
    static const double good[] = { 0.0, 0.3, 0.5, 0.8, 1.16, 1.5, 1.9, 2.0, 2.4 }, bad[] = { 2.7, 3.0, 3.5, 5.2 };
    for (int mhz = 10; mhz <= 40; mhz *= 2) {
        for (int side = -1; side <= 1; side += 2) {
            for (size_t i = 0; i < sizeof good / sizeof good[0]; i++) {
                const double carrier = side * good[i];
                synthesize(mhz, 8, 27.0, carrier, x, LEN, LEAD, sent);
                assert(ar8030_receive_wide(mhz, x, LEN, LEAD + 60, 200, 0, &b) == 0);
                assert(b.mcs == 8 && fabs(b.carrier - carrier) < 0.05);
                assert(memcmp(b.data, sent, sizeof sent) == 0);
            }
            for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
                synthesize(mhz, 8, 27.0, side * bad[i], x, LEN, LEAD, sent);
                assert(ar8030_receive_wide(mhz, x, LEN, LEAD + 60, 200, 0, &b) == -1);
            }
        }
    }
}

static void run_burst(int mhz, int mcs, double snr) {
    enum { LEN = LEAD + 27 * 2176 + 400 };
    static ar8030_cf x[LEN];
    static ar8030_burst_wide b;
    static uint32_t map[AR8030_WORDS_WIDE * L];
    const ar8030_width *wd = ar8030_width_of(mhz);
    const ar8030_ldpc_rate rate = rate_for_mcs(mcs);
    const int k = L - ar8030_ldpc_checks(rate), words = ar8030_interleaver_wide(mhz, mcs, map);
    static uint8_t expect[2][AR8030_BYTES_WIDE];
    synthesize(mhz, mcs, snr, -0.6, x, LEN, LEAD, expect);
    assert(ar8030_receive_wide(mhz, x, LEN, LEAD + 60, 200, 0, &b) == 0);
    assert(b.mcs == mcs && b.words == words && b.marks_wrong == 0);
    assert(abs(b.at - LEAD) <= 10);
    for (int h = 0; h < 2; h++) {
        for (int w = 0; w < words; w++) assert(b.fails[h][w] == 0);
        assert(memcmp(b.data[h], expect[h], (size_t)(words * k / 8)) == 0);
    }
    (void)wd;
}

static void test_mcs_matrix(void) {
    static const int every[] = { 6, 8, 3, 5, 0, -1, 10 };
    for (size_t i = 0; i < sizeof every / sizeof every[0]; i++) run_burst(10, every[i], every[i] == -1 ? 30.0 : every[i] <= 0 ? 28.0 : 22.0);
    for (size_t i = 0; i < sizeof every / sizeof every[0]; i++) run_burst(20, every[i], 20.0);
    for (size_t i = 0; i < sizeof every / sizeof every[0]; i++) run_burst(40, every[i], 22.0);
}

/* Four symbols of the first half blanked: its words cannot all come right and `fails` says which did not; the second half is untouched. */
static void test_lost_symbols(void) {
    enum { LEN = LEAD + 27 * 2176 + 400 };
    static ar8030_cf x[LEN];
    static ar8030_burst_wide b;
    static uint8_t sent[2][AR8030_BYTES_WIDE];
    for (int mhz = 10; mhz <= 40; mhz *= 2) {
        const int sym = sym_len(mhz), bytes = (L - ar8030_ldpc_checks(AR8030_LDPC_R12)) / 8;
        synthesize(mhz, 6, 20.0, 0.2, x, LEN, LEAD, sent);
        for (int i = LEAD + 8 * sym; i < LEAD + 12 * sym; i++) x[i] = (ar8030_cf){ 0.0f, 0.0f };
        assert(ar8030_receive_wide(mhz, x, LEN, LEAD + 60, 200, 0, &b) == 0 && b.mcs == 6);
        int wrong = 0;
        for (int w = 0; w < b.words; w++) {
            const int same = memcmp(b.data[0] + w * bytes, sent[0] + w * bytes, (size_t)bytes) == 0;
            assert(b.fails[0][w] != 0 || same);
            wrong += b.fails[0][w] != 0;
            assert(b.fails[1][w] == 0);
        }
        assert(wrong > 0);
        assert(memcmp(b.data[1], sent[1], (size_t)(b.words * bytes)) == 0);
    }
}

int main(void) {
    test_receive_invalid_mhz();
    test_receive_buffer_edges();
    test_receive_no_sync();
    test_receive_reach_and_coherence();
    test_pair_passes();
    test_mhz_switch_clears_tables();
    test_carrier();
    test_mcs_matrix();
    test_lost_symbols();
    puts("ar8030_rx_wide_receive_test: ok");
    return 0;
}
