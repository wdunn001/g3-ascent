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

extern double burst_test_louder;
extern int    burst_test_from;

int  burst_test_make(const ar8030_burst_tables *t, int mcs, int which, double snr_db, double carrier, double loud, uint32_t seed,
                    ar8030_ci16 (*x)[2], uint8_t (*sent)[L]);
void burst_test_turns(double carrier, double loud, const int32_t w[2][2], int symbol, uint32_t *turns, ar8030_ci16 dc[2]);

static int32_t soft_energy(const ar8030_burst_state *st, int s) {
    int32_t e = 0;
    for (int p = 0; p < 2; p++)
        for (int i = 0; i < AR8030_BURST_TONES; i++) e += abs(st->soft[p][s][i]);
    return e;
}

static void test_sustained_loud_not_over_penalized(void) {
    static ar8030_burst_tables t;
    static ar8030_ci16 x[LEN][2], row[AR8030_BURST_TONES];
    static uint8_t sent[2 * WORDS][L];
    static ar8030_burst_state st;
    const int32_t w[2][2] = { { 16384, 0 }, { 0, 0 } };
    uint32_t turns[FPVOS_BURST_TURN_WORDS];
    ar8030_ci16 dc[2];
    int sym0;
    int32_t e_first, e_next;

    CHECK(ar8030_burst_tables_make(&t, 4) == 0);
    sym0 = LEAD + 8 + t.fft / 32;
    burst_test_louder = 2.0;
    burst_test_from = LEAD + (int)((3.0 + 9.5) * t.symbol);
    CHECK(burst_test_make(&t, 8, 0, 20.0, 0.0, 200.0, 31u, x, sent) > LEAD);
    burst_test_louder = 1.0;
    burst_test_from = 0;
    burst_test_turns(0.0, 200.0, w, t.symbol, turns, dc);
    memset(&st, 0, sizeof st);

    for (int k = 0; k < 13; k++) {
        ar8030_burst_row(&t, turns, dc, (const ar8030_ci16 (*)[2])x + sym0 + k * t.symbol, row);
        ar8030_burst_symbol(&t, &st, turns, k, row);
    }
    ar8030_burst_row(&t, turns, dc, (const ar8030_ci16 (*)[2])x + sym0 + 13 * t.symbol, row);
    ar8030_burst_symbol_eq(&t, &st, 13, row);
    e_first = soft_energy(&st, 13 % FPVOS_BURST_HALF);
    CHECK(st.was > 0u);

    ar8030_burst_row(&t, turns, dc, (const ar8030_ci16 (*)[2])x + sym0 + 14 * t.symbol, row);
    ar8030_burst_symbol_eq(&t, &st, 14, row);
    e_next = soft_energy(&st, 14 % FPVOS_BURST_HALF);
    /* Same loud plateau: second symbol must keep most of the first symbol's soft weight (not another /8). */
    CHECK(e_next >= e_first / 4);
    CHECK(e_next <= e_first * 4);
}

int main(void) {
    test_sustained_loud_not_over_penalized();
    printf("ar8030_burst_symbol_eq_test: ok\n");
    return 0;
}