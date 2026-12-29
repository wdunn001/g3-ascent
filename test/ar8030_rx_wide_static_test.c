/*
 * ar8030_rx_wide_static_test.c — width, tone maps, marks and interleaver contracts for 10/20/40 MHz.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_rx_wide.h"
#include "ar8030_rx_wide_tones_indep.h"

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
    ar8030_test_tones_independent();
    test_tones_wide_invalid_mhz();
    test_tones_wide_places();
    test_marks_10m();
    test_marks_20m();
    test_interleaver_perm();
    puts("ar8030_rx_wide_static_test: ok");
    return 0;
}