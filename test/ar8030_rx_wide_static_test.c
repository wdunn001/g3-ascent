/*
 * ar8030_rx_wide_static_test.c — width, tone maps, marks and interleaver contracts for 10/20/40 MHz.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_rx_wide.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { L = AR8030_LDPC_N, D = AR8030_DATA_MOST, P = AR8030_PILOTS_MOST, PERIOD = 2047, SYM = (int)AR8030_DL_DATA_SYMBOLS };

/* Expected geometry from ar8030_rx_wide.h and docs/architecture.md (not from ar8030_width_of tables). */
static void expect_geometry(int mhz) {
    const ar8030_width *w = ar8030_width_of(mhz);
    assert(w);
    if (mhz == 10) {
        assert(w->places == 866 && w->mid == 433 && w->fft == 1024 && w->cp == 64 && w->data == 768 && w->pilots == 48);
        assert(w->fft + w->cp == 1088);
        assert(AR8030_TONES_10M == 866u);
    } else if (mhz == 20 || mhz == 40) {
        assert(w->places == 1730 && w->mid == 865 && w->fft == 2048 && w->cp == 128 && w->data == 1536 && w->pilots == 96);
        assert(w->fft + w->cp == 2176);
        assert(mhz == 40 || ar8030_width_of(20) == ar8030_width_of(40));
    }
    assert(w->places == 2 * w->mid && w->cp == w->fft / 16);
}

static void test_width_of(void) {
    static const int bad[] = { -1, 0, 5, 7, 9, 11, 15, 25, 100 };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) assert(ar8030_width_of(bad[i]) == NULL);
    expect_geometry(10);
    expect_geometry(20);
    expect_geometry(40);
}

static void test_rates_table(void) {
    static const int8_t expect[AR8030_RATES_WIDE] = { 6, 8, 3, 5, 0, -1, 10 };
    assert(memcmp(ar8030_rates_wide, expect, sizeof expect) == 0);
}

/* architecture.md: 4*held words at 10 MHz, 8*held at 20 and 40. */
static unsigned held_for_mcs(int mcs) {
    if (mcs == 0) return 1u;
    if (mcs == 3 || mcs == 5) return 2u;
    if (mcs == 6 || mcs == 8) return 4u;
    if (mcs == 10) return 6u;
    return 0u;
}

static void test_interleaver_word_counts(void) {
    static uint32_t map[AR8030_WORDS_WIDE * L];
    static const int mhz_tab[] = { 10, 20, 40 };
    for (size_t m = 0; m < sizeof mhz_tab / sizeof mhz_tab[0]; m++) {
        const int mhz = mhz_tab[m];
        const unsigned more = mhz >= 20 ? 2u : 1u;
        for (int r = 0; r < AR8030_RATES_WIDE; r++) {
            const int mcs = ar8030_rates_wide[r];
            const unsigned held = held_for_mcs(mcs);
            const int words = ar8030_interleaver_wide(mhz, mcs, map);
            if (mcs == -1) {
                /* MCS -1: 5 MHz MCS-0 order at 10 MHz; at 20/40, same layout as 10 MHz MCS 0 (ldpc.c). */
                if (mhz >= 20) assert(words == ar8030_interleaver_wide(10, 0, map));
                else {
                    static uint16_t narrow[2 * AR8030_LDPC_N];
                    assert(words == ar8030_interleaver(0, narrow));
                }
                continue;
            }
            assert(words == (int)(4u * more * held));
        }
    }
    assert(ar8030_interleaver_wide(10, 4, map) == 0);
    assert(ar8030_interleaver_wide(10, 7, map) == 0);
    assert(ar8030_interleaver_wide(40, 7, map) == 0);
    assert(ar8030_interleaver_wide(5, 6, map) == 0);
    assert(ar8030_interleaver_wide(30, 6, map) == 0);
}

/* Independent reimplementation of ar8030_tones_wide() from rx_wide.c comments + architecture.md. */
static void oracle_tones_wide(int mhz, uint16_t *pilots, int8_t *signs, uint16_t *data, uint8_t *in_phase, uint8_t *quadrature) {
    const int places = mhz == 10 ? 866 : mhz == 20 || mhz == 40 ? 1730 : 0;
    const int mid = places / 2;
    const int np = mhz == 10 ? 48 : mhz >= 20 ? 96 : 0;
    const int nd = mhz == 10 ? 768 : mhz >= 20 ? 1536 : 0;
    const int start = mhz >= 20 ? 0 : 96;
    const int before = mhz >= 20 ? 432 : 0;
    assert(places && np && nd);
    uint8_t a[PERIOD] = { 0, 1, 0, 1, 1, 0, 1, 1, 1, 1, 0 }, b[PERIOD] = { 0, 0, 0, 1, 0, 1, 1, 1, 0, 0, 0 };
    for (int i = 11; i < PERIOD; i++) {
        a[i] = (uint8_t)(a[i - 2] ^ a[i - 3] ^ a[i - 10] ^ a[i - 11]);
        b[i] = (uint8_t)(b[i - 11] ^ b[i - 2]);
    }
    for (int s = 0; s < SYM; s++) {
        const int j = s + 2, p = j / 2, even = j % 2 == 0;
        const int phi = even ? 1903 + 1364 * p / 3 : 1903 + 1364 * (p - 1) / 3 - (p % 3 == 1);
        const int parity = even ? p % 3 != 2 : p % 3 == 2;
        int m = 0, n_p = 0, n_d = 0;
        for (int t = 1 - mid; t < mid; t++) {
            if (t == 0) continue;
            if ((t + 864) % 9 == (8 + 3 * p) % 9) {
                if ((t + 864) % 2 == parity && n_p < np) {
                    pilots[s * np + n_p] = (uint16_t)(t + mid);
                    signs[s * np + n_p++] = a[(phi + start + m) % PERIOD] ? 1 : -1;
                }
                m++;
            } else {
                const uint8_t q = b[(t - s - before + PERIOD) % PERIOD];
                data[s * nd + n_d] = (uint16_t)(t + mid);
                quadrature[s * nd + n_d] = q;
                in_phase[s * nd + n_d++] = (uint8_t)(q ^ (s % 2 == 0));
            }
        }
        assert(n_p == np && n_d == nd);
    }
}

static void test_tones_wide_vs_oracle(void) {
    static uint16_t gp[SYM * P], gd[SYM * D], ep[SYM * P], ed[SYM * D];
    static int8_t gs[SYM * P], es[SYM * P];
    static uint8_t gi[SYM * D], gq[SYM * D], ei[SYM * D], eq[SYM * D];
    static const int mhz_tab[] = { 10, 20, 40 };
    for (size_t m = 0; m < sizeof mhz_tab / sizeof mhz_tab[0]; m++) {
        const int mhz = mhz_tab[m];
        const ar8030_width *w = ar8030_width_of(mhz);
        ar8030_tones_wide(mhz, gp, gs, gd, gi, gq);
        oracle_tones_wide(mhz, ep, es, ed, ei, eq);
        assert(memcmp(gp, ep, (size_t)SYM * w->pilots * sizeof(uint16_t)) == 0);
        assert(memcmp(gs, es, (size_t)SYM * w->pilots * sizeof(int8_t)) == 0);
        assert(memcmp(gd, ed, (size_t)SYM * w->data * sizeof(uint16_t)) == 0);
        assert(memcmp(gi, ei, (size_t)SYM * w->data) == 0);
        assert(memcmp(gq, eq, (size_t)SYM * w->data) == 0);
    }
}

/* Invalid mhz must not touch output buffers (regression for NULL width deref). */
static void test_tones_wide_invalid_mhz(void) {
    static uint16_t pilots[4];
    static uint16_t saved[4];
    memset(pilots, 0xa5, sizeof pilots);
    memcpy(saved, pilots, sizeof pilots);
    ar8030_tones_wide(5, pilots, NULL, NULL, NULL, NULL);
    assert(memcmp(pilots, saved, sizeof pilots) == 0);
}

static void test_tones_wide_places(void) {
    static uint16_t pilots[SYM * P], data[SYM * D];
    static int8_t signs[SYM * P];
    static uint8_t in_phase[SYM * D], quadrature[SYM * D];
    static const int mhz_tab[] = { 10, 20, 40 };
    for (size_t m = 0; m < sizeof mhz_tab / sizeof mhz_tab[0]; m++) {
        const int mhz = mhz_tab[m];
        const ar8030_width *w = ar8030_width_of(mhz);
        ar8030_tones_wide(mhz, pilots, signs, data, in_phase, quadrature);
        for (int s = 0; s < SYM; s++) {
            for (int j = 0; j < w->pilots; j++) {
                const uint16_t place = pilots[s * w->pilots + j];
                assert(place > 0u && place < (unsigned)w->places && place != (unsigned)w->mid);
                assert(signs[s * w->pilots + j] == 1 || signs[s * w->pilots + j] == -1);
            }
            for (int j = 0; j < w->data; j++) {
                const uint16_t place = data[s * w->data + j];
                assert(place > 0u && place < (unsigned)w->places && place != (unsigned)w->mid);
                assert(in_phase[s * w->data + j] <= 1u && quadrature[s * w->data + j] <= 1u);
            }
        }
    }
}

static void test_marks_10m(void) {
    const ar8030_width *w = ar8030_width_of(10);
    for (int m = 0; m < AR8030_MARKS_10M; m++) {
        const int place = ar8030_marks_10m[m].tone + w->mid;
        assert(place > 0 && place < w->places && place != w->mid);
        assert(ar8030_marks_10m[m].positive <= 0x7fu);
    }
}

static void test_marks_20m(void) {
    const ar8030_width *w = ar8030_width_of(20);
    for (int m = 0; m < AR8030_MARKS_20M; m++) {
        const int place = ar8030_marks_20m[m].tone + w->mid;
        assert(place > 0 && place < w->places && place != w->mid);
        assert(ar8030_marks_20m[m].positive <= 0x7fu);
    }
}

static void sym_pilot_rule(int s, int *phi, int *parity, int *want9) {
    const int j = s + 2, p = j / 2, even = j % 2 == 0;
    *phi = even ? 1903 + 1364 * p / 3 : 1903 + 1364 * (p - 1) / 3 - (p % 3 == 1);
    *parity = even ? p % 3 != 2 : p % 3 == 2;
    *want9 = (8 + 3 * p) % 9;
}

/* LFSR sign index for the pilot on tone t (5 MHz grid, start 144 per ar8030_gen_pilots_5m / architecture.md). */
static int pilot_lfsr_idx_5m(int s, int t_pilot) {
    int phi, parity, want9;
    sym_pilot_rule(s, &phi, &parity, &want9);
    int m = 0;
    for (int t = -216; t <= 216; t++) {
        if (t == 0) continue;
        if (((t % 9) + 9) % 9 != want9) continue;
        if ((t & 1) == parity && t == t_pilot) return (phi + 144 + m) % PERIOD;
        m++;
    }
    return -1;
}

/* Same tone offset at 10 MHz (twice the tones, same subcarrier numbering); sign start 96. */
static int pilot_lfsr_idx_10m(int s, int t_pilot) {
    const ar8030_width *wd = ar8030_width_of(10);
    int phi, parity, want9;
    sym_pilot_rule(s, &phi, &parity, &want9);
    int m = 0;
    for (int t = 1 - wd->mid; t < wd->mid; t++) {
        if (t == 0) continue;
        if ((t + 864) % 9 != want9) continue;
        if ((t + 864) % 2 == parity && t == t_pilot) return (phi + 96 + m) % PERIOD;
        m++;
    }
    return -1;
}

/* 10 MHz doubles tone count with the same offset-from-DC index; pilot signs advance from 96 not 144 (architecture.md). */
static void test_pilot_sign_phase_vs_5m(void) {
    static uint8_t lfsr[PERIOD];
    static uint16_t wide_p[SYM * P], gen_p[SYM * P];
    static int8_t wide_s[SYM * P], gen_s[SYM * P];
    const ar8030_width *w = ar8030_width_of(10);
    lfsr[0] = 0;
    lfsr[1] = 1;
    lfsr[2] = 0;
    lfsr[3] = 1;
    lfsr[4] = 1;
    lfsr[5] = 0;
    lfsr[6] = 1;
    lfsr[7] = 1;
    lfsr[8] = 1;
    lfsr[9] = 1;
    lfsr[10] = 0;
    for (int i = 11; i < PERIOD; i++) lfsr[i] = (uint8_t)(lfsr[i - 2] ^ lfsr[i - 3] ^ lfsr[i - 10] ^ lfsr[i - 11]);
    ar8030_gen_pilots_5m(gen_p, gen_s, NULL);
    ar8030_tones_wide(10, wide_p, wide_s, NULL, NULL, NULL);
    for (int s = 0; s < SYM; s++) {
        for (int k = 0; k < AR8030_WIDE_PILOTS; k++) {
            const int t5 = ar8030_tone_5m((int)gen_p[s * AR8030_WIDE_PILOTS + k]);
            const int i5 = pilot_lfsr_idx_5m(s, t5);
            const int i10 = pilot_lfsr_idx_10m(s, t5);
            assert(i5 >= 0 && i10 >= 0);
            assert(gen_s[s * AR8030_WIDE_PILOTS + k] == (lfsr[i5] ? 1 : -1));
            int hits = 0;
            for (int j = 0; j < w->pilots; j++) {
                const int t_wide = (int)wide_p[s * w->pilots + j] - w->mid;
                if (t_wide != t5) continue;
                hits++;
                assert(wide_s[s * w->pilots + j] == (lfsr[i10] ? 1 : -1));
            }
            assert(hits == 1);
        }
    }
}

static void test_interleaver_perm(void) {
    static uint32_t at[AR8030_WORDS_WIDE * L];
    static uint8_t seen[AR8030_WORDS_WIDE * L];
    static const int mhz_tab[] = { 10, 20, 40 };
    for (size_t m = 0; m < sizeof mhz_tab / sizeof mhz_tab[0]; m++) {
        const int mhz = mhz_tab[m];
        for (int r = 0; r < AR8030_RATES_WIDE; r++) {
            const int mcs = ar8030_rates_wide[r];
            const int words = ar8030_interleaver_wide(mhz, mcs, at);
            if (words == 0) continue;
            const int n = words * L;
            memset(seen, 0, sizeof seen);
            for (int i = 0; i < n; i++) {
                assert((int)at[i] >= 0 && (int)at[i] < n && !seen[at[i]]);
                seen[at[i]] = 1u;
                if (i < n / 2) assert(((int)at[i] + n / 2) % n == (int)at[i + n / 2]);
            }
        }
    }
}

int main(void) {
    test_width_of();
    test_rates_table();
    test_interleaver_word_counts();
    test_tones_wide_vs_oracle();
    test_tones_wide_invalid_mhz();
    test_tones_wide_places();
    test_marks_10m();
    test_marks_20m();
    test_pilot_sign_phase_vs_5m();
    test_interleaver_perm();
    puts("ar8030_rx_wide_static_test: ok");
    return 0;
}