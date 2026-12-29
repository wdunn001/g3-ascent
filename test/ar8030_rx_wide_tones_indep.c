/*
 * Independent expectations for ar8030_tones_wide() from ar8030_gen_pilots_5m(), ar8030_tone_signs(),
 * docs/architecture.md and REGRESSION_PIN vectors (not ar8030_tones_wide()'s pilot-placement loop).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_rx_wide.h"

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

enum { PERIOD = 2047, SYM = (int)AR8030_DL_DATA_SYMBOLS, P5 = AR8030_WIDE_PILOTS, P = AR8030_PILOTS_MOST };

static void pilot_lfsr_a(uint8_t a[PERIOD]) {
    a[0] = 0;
    a[1] = 1;
    a[2] = 0;
    a[3] = 1;
    a[4] = 1;
    a[5] = 0;
    a[6] = 1;
    a[7] = 1;
    a[8] = 1;
    a[9] = 1;
    a[10] = 0;
    for (int i = 11; i < PERIOD; i++) a[i] = (uint8_t)(a[i - 2] ^ a[i - 3] ^ a[i - 10] ^ a[i - 11]);
}

static int lfsr_idx_after(const uint8_t *a, int8_t sign, int after) {
    for (int i = after + 1; i <= after + 160; i++) {
        const int idx = i % PERIOD;
        if ((a[idx] ? 1 : -1) == sign) return idx;
    }
    return -1;
}

static void data_lfsr_b(uint8_t b[PERIOD]) {
    b[0] = 0;
    b[1] = 0;
    b[2] = 0;
    b[3] = 1;
    b[4] = 0;
    b[5] = 1;
    b[6] = 1;
    b[7] = 1;
    b[8] = 0;
    b[9] = 0;
    b[10] = 0;
    for (int i = 11; i < PERIOD; i++) b[i] = (uint8_t)(b[i - 11] ^ b[i - 2]);
}

/* REGRESSION_PIN: symbol 0 / gen_5m pilot 0 subcarrier (-205); place = t5 + mid per architecture.md (not pilots[0] ordering). */
static void test_regression_pins(void) {
    static uint16_t gp[SYM * P5], wp[SYM * P];
    static int8_t gs[SYM * P5], ws[SYM * P];
    static const int mhz_tab[] = { 10, 20, 40 };
    static const uint16_t k_place_pin[] = { 228u, 660u, 660u };
    ar8030_gen_pilots_5m(gp, gs, NULL);
    const int t5 = ar8030_tone_5m((int)gp[0]);
    assert(t5 == -205);
    for (size_t i = 0; i < sizeof mhz_tab / sizeof mhz_tab[0]; i++) {
        const int mhz = mhz_tab[i];
        const ar8030_width *w = ar8030_width_of(mhz);
        int hits = 0;
        ar8030_tones_wide(mhz, wp, ws, NULL, NULL, NULL);
        for (int j = 0; j < w->pilots; j++) {
            if ((int)wp[j] - w->mid != t5) continue;
            hits++;
            assert(wp[j] == k_place_pin[i]);
        }
        assert(hits == 1);
    }
}

/* architecture.md + ar8030_rx_wide.h comments: data tone signs are tone_signs at (tone - symbol), 432 steps earlier at 20/40 MHz. */
static void test_data_signs_from_architecture(int mhz) {
    const ar8030_width *w = ar8030_width_of(mhz);
    static uint16_t data[SYM * AR8030_DATA_MOST];
    static int8_t psign[SYM * P];
    static uint8_t in_phase[SYM * AR8030_DATA_MOST], quadrature[SYM * AR8030_DATA_MOST];
    static uint8_t eb[PERIOD];
    const int before = mhz >= 20 ? 432 : 0;
    (void)psign;
    ar8030_tones_wide(mhz, NULL, psign, data, in_phase, quadrature);
    data_lfsr_b(eb);
    for (int s = 0; s < SYM; s++) {
        for (int j = 0; j < w->data; j++) {
            const int t = (int)data[s * w->data + j] - w->mid;
            const int idx = (t - s - before + PERIOD) % PERIOD;
            assert(quadrature[s * w->data + j] == eb[idx]);
            assert(in_phase[s * w->data + j] == (uint8_t)(eb[idx] ^ (s % 2 == 0)));
        }
    }
}

/* Pilots follow ar8030_gen_pilots_5m(); wide places are the same subcarrier index with that width's mid (architecture.md). */
static void test_embeds_5m_pilot_grid(int mhz) {
    static uint16_t gp[SYM * P5], wp[SYM * P];
    const ar8030_width *w = ar8030_width_of(mhz);
    ar8030_gen_pilots_5m(gp, NULL, NULL);
    ar8030_tones_wide(mhz, wp, NULL, NULL, NULL, NULL);
    for (int s = 0; s < SYM; s++) {
        for (int k = 0; k < P5; k++) {
            const int t5 = ar8030_tone_5m((int)gp[s * P5 + k]);
            int hits = 0;
            for (int j = 0; j < w->pilots; j++) {
                const int tw = (int)wp[s * w->pilots + j] - w->mid;
                if (tw != t5) continue;
                hits++;
            }
            assert(hits == 1);
        }
    }
}

/* architecture.md: 10 MHz pilot LFSR starts 96 places in, not 144 — index delta 48 vs ar8030_gen_pilots_5m(). */
static void test_pilot_lfsr_start_10m(void) {
    uint8_t a[PERIOD];
    static uint16_t gp[SYM * P5], wp[SYM * P];
    static int8_t gs[SYM * P5], ws[SYM * P];
    const ar8030_width *w = ar8030_width_of(10);
    pilot_lfsr_a(a);
    ar8030_gen_pilots_5m(gp, gs, NULL);
    ar8030_tones_wide(10, wp, ws, NULL, NULL, NULL);
    for (int s = 0; s < SYM; s++) {
        int after5 = -1, after10 = -1;
        for (int k = 0; k < P5; k++) {
            const int t5 = ar8030_tone_5m((int)gp[s * P5 + k]);
            const int i5 = lfsr_idx_after(a, gs[s * P5 + k], after5);
            int i10 = -1;
            assert(i5 >= 0);
            for (int j = 0; j < w->pilots; j++) {
                if ((int)wp[s * w->pilots + j] - w->mid != t5) continue;
                i10 = lfsr_idx_after(a, ws[s * w->pilots + j], after10);
                break;
            }
            assert(i10 >= 0);
            assert((i5 - i10 + PERIOD) % PERIOD == 48);
            after5 = i5;
            after10 = i10;
        }
    }
}

void ar8030_test_tones_independent(void) {
    test_regression_pins();
    for (int m = 0; m < 3; m++) {
        const int mhz = m == 0 ? 10 : m == 1 ? 20 : 40;
        test_embeds_5m_pilot_grid(mhz);
        test_data_signs_from_architecture(mhz);
    }
    test_pilot_lfsr_start_10m();
}