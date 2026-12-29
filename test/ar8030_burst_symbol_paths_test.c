/*
 * ar8030_burst_symbol_paths_test.c — data-symbol edge paths: zero pilots, follow gates, half indices.
 * Expectations from ar8030_burst.c / fpvos_burst.h (FOLLOW_*, FPVOS_BURST_HALF), not mirrored checks.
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

int burst_test_make(const ar8030_burst_tables *t, int mcs, int which, double snr_db, double carrier, double loud, uint32_t seed,
                    ar8030_ci16 (*x)[2], uint8_t (*sent)[L]);
void burst_test_turns(double carrier, double loud, const int32_t w[2][2], int symbol, uint32_t *turns, ar8030_ci16 dc[2]);

/* follow() bails when pilot coherent sum is below half of DUE (size vs half*half check); channel must not drift. */
static void test_follow_rejects_weak_pilots(void) {
    static ar8030_burst_tables t;
    static ar8030_burst_state st;
    static ar8030_ci16 row[AR8030_BURST_TONES], h_before[AR8030_BURST_TONES];
    uint32_t turns[FPVOS_BURST_TURN_WORDS];
    ar8030_ci16 dc[2];
    const int32_t w[2][2] = { { 16384, 0 }, { 0, 0 } };
    int changed = 0;

    CHECK(ar8030_burst_tables_make(&t, 2) == 0);
    burst_test_turns(0.0, 300.0, w, t.symbol, turns, dc);
    memset(&st, 0, sizeof st);
    memset(row, 0, sizeof row);
    for (int k = 0; k < 3; k++) {
        ar8030_burst_symbol(&t, &st, turns, k, row);
    }
    memcpy(h_before, st.h, sizeof h_before);
    st.follow = 1;
    /* k=3 data symbol: row is all zeros -> pilot sum zero -> follow must not run (h unchanged). */
    ar8030_burst_symbol(&t, &st, turns, 3, row);
    for (int i = 0; i < t.tones; i++) changed += st.h[i].i != h_before[i].i || st.h[i].q != h_before[i].q;
    CHECK(changed == 0);
    const int s = 0;
    for (int i = 0; i < t.tones; i++) CHECK(st.soft[0][s][i] == 0 && st.soft[1][s][i] == 0);
}

/* Symbol index d wraps into soft[slot]: d=12 -> s=0, d=13 -> s=1 (FPVOS_BURST_HALF). */
static void test_soft_slot_wrap(void) {
    static ar8030_burst_tables t;
    static ar8030_burst_state st;
    static ar8030_ci16 x[LEN][2], row[AR8030_BURST_TONES];
    static uint8_t sent[2 * WORDS][L];
    uint32_t turns[FPVOS_BURST_TURN_WORDS];
    ar8030_ci16 dc[2];
    const int32_t w[2][2] = { { 16384, 0 }, { (int32_t)(9000 * 0.6), (int32_t)(-9000 * 0.8) } };
    int32_t e_slot0 = 0, e_slot1 = 0;

    CHECK(ar8030_burst_tables_make(&t, 2) == 0);
    CHECK(burst_test_make(&t, 6, 0, 28.0, 0.0, 400.0, 901u, x, sent) > LEAD);
    burst_test_turns(0.0, 400.0, w, t.symbol, turns, dc);
    memset(&st, 0, sizeof st);
    const int sym0 = LEAD + 8 + t.fft / 32;
    for (int k = 0; k < 16; k++) {
        ar8030_burst_row(&t, turns, dc, (const ar8030_ci16 (*)[2])x + sym0 + k * t.symbol, row);
        ar8030_burst_symbol(&t, &st, turns, k, row);
    }
    for (int i = 0; i < t.tones; i++) {
        e_slot0 += abs(st.soft[0][0][i]) + abs(st.soft[1][0][i]);
        e_slot1 += abs(st.soft[0][1][i]) + abs(st.soft[1][1][i]);
    }
    CHECK(e_slot0 > 0);
    CHECK(e_slot1 > 0);
    printf("soft slots after k=15: slot0 energy=%d slot1 energy=%d\n", e_slot0, e_slot1);
}

int main(void) {
    test_follow_rejects_weak_pilots();
    test_soft_slot_wrap();
    printf("ar8030_burst_symbol_paths_test: ok\n");
    return 0;
}