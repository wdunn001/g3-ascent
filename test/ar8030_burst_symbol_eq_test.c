/*
 * ar8030_burst_symbol_eq_test.c — symbol_eq loud-jump: st->was so only the first step is doubted.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_burst.h"
#include "ar8030_rx_wide.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { L = AR8030_LDPC_N, LEAD = 2048, LEN = LEAD + 27 * 2176 + 512, WORDS = AR8030_BURST_WORDS };

#define CHECK(c)                                                                                   \
    do {                                                                                           \
        if (!(c)) {                                                                                \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #c);                   \
            abort();                                                                               \
        }                                                                                          \
    } while (0)

int  burst_test_make(const ar8030_burst_tables *t, int mcs, int which, double snr_db, double carrier, double loud, uint32_t seed,
                    ar8030_ci16 (*x)[2], uint8_t (*sent)[L]);
void burst_test_turns(double carrier, double loud, const int32_t w[2][2], int symbol, uint32_t *turns, ar8030_ci16 dc[2]);

static int32_t soft_energy(const ar8030_burst_state *st, int k) {
    const int d = k - 3, s = d % FPVOS_BURST_HALF;
    int32_t e = 0;
    for (int p = 0; p < 2; p++)
        for (int i = 0; i < AR8030_BURST_TONES; i++) e += abs(st->soft[p][s][i]);
    return e;
}

/* Loudness gate on symbol_eq: (size/2) >= due^2 and (size/2) >= st->was; /8 weight only on the rising edge. */
static void test_plateau_was_rule_on_symbol_eq_path(void) {
    static ar8030_burst_tables t;
    static ar8030_ci16 x[LEN][2], row[AR8030_BURST_TONES], loud_src[AR8030_BURST_TONES], loud[AR8030_BURST_TONES];
    static uint8_t sent[2 * WORDS][L];
    static ar8030_burst_state st;
    const int32_t w[2][2] = { { 16384, 0 }, { 0, 0 } };
    uint32_t turns[FPVOS_BURST_TURN_WORDS];
    ar8030_ci16 dc[2];
    int sym0, k = 12;
    int32_t e_first, e_plateau, e_fresh_loud;
    uint32_t was_loud;

    CHECK(ar8030_burst_tables_make(&t, 4) == 0);
    sym0 = LEAD + 8 + t.fft / 32;
    CHECK(burst_test_make(&t, 8, 0, 24.0, 0.0, 300.0, 31u, x, sent) > LEAD);
    burst_test_turns(0.0, 300.0, w, t.symbol, turns, dc);
    memset(&st, 0, sizeof st);
    st.follow = 1;
    for (int ki = 0; ki < k; ki++) {
        ar8030_burst_row(&t, turns, dc, (const ar8030_ci16 (*)[2])x + sym0 + ki * t.symbol, row);
        ar8030_burst_symbol(&t, &st, turns, ki, row);
    }
    CHECK(st.num[FPVOS_BURST_DUE] > 0);
    CHECK(st.num[FPVOS_BURST_RATE] > 0);
    /* Loud gate uses (size/2) >= due^2; pin due so a normal eq row is clearly over the threshold. */
    st.num[FPVOS_BURST_DUE] = 8;

    ar8030_burst_row(&t, turns, dc, (const ar8030_ci16 (*)[2])x + sym0 + k * t.symbol, row);
    memcpy(loud_src, row, sizeof loud_src);

    memcpy(loud, loud_src, sizeof loud);
    memset(&st.soft[0][0][0], 0, sizeof st.soft);
    st.was = 0u;
    ar8030_burst_symbol_eq(&t, &st, k, loud);
    e_first = soft_energy(&st, k);
    was_loud = st.was;
    CHECK(was_loud > 0u);
    CHECK(e_first > 0);

    memcpy(loud, loud_src, sizeof loud);
    memset(&st.soft[0][0][0], 0, sizeof st.soft);
    st.was = was_loud;
    ar8030_burst_symbol_eq(&t, &st, k, loud);
    e_plateau = soft_energy(&st, k);

    memcpy(loud, loud_src, sizeof loud);
    memset(&st.soft[0][0][0], 0, sizeof st.soft);
    st.was = 0u;
    ar8030_burst_symbol_eq(&t, &st, k, loud);
    e_fresh_loud = soft_energy(&st, k);

    /* Soft magnitudes are clip-limited (AR8030_SOFT_LIMIT); energy ratios stay modest like symbol-path loud-step tests. */
    CHECK(e_plateau > e_first);
    CHECK(e_fresh_loud <= e_plateau);
    CHECK(e_fresh_loud <= e_first + e_first / 4);
}

int main(void) {
    test_plateau_was_rule_on_symbol_eq_path();
    printf("ar8030_burst_symbol_eq_test: ok\n");
    return 0;
}