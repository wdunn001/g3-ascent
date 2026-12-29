/*
 * ar8030_burst_symbol_paths_test.c — data-symbol edge paths: follow gates and half-slot wrap.
 * Expectations from public headers/docs contracts (fpvos_burst.h, ar8030_burst.h).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_burst.h"
#include "ar8030_rx_wide.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void hang_fail(int sig) {
    (void)sig;
    _exit(124);
}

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
    static ar8030_ci16 x[LEN][2], row[AR8030_BURST_TONES], h_before[AR8030_BURST_TONES];
    static uint8_t sent[2 * WORDS][L];
    static ar8030_burst_state st_seed, st;
    uint32_t turns[FPVOS_BURST_TURN_WORDS];
    ar8030_ci16 dc[2];
    const int32_t w[2][2] = { { 16384, 0 }, { 0, 0 } };
    int changed_control = 0, changed_weak = 0;
    int sym0;

    CHECK(ar8030_burst_tables_make(&t, 2) == 0);
    sym0 = LEAD + 8 + t.fft / 32;
    CHECK(burst_test_make(&t, 6, 0, 30.0, 0.0, 300.0, 77u, x, sent) > LEAD);
    burst_test_turns(0.0, 300.0, w, t.symbol, turns, dc);
    memset(&st_seed, 0, sizeof st_seed);
    for (int k = 0; k < 3; k++) {
        ar8030_burst_row(&t, turns, dc, (const ar8030_ci16 (*)[2])x + sym0 + k * t.symbol, row);
        ar8030_burst_symbol(&t, &st_seed, turns, k, row);
    }
    memcpy(h_before, st_seed.h, sizeof h_before);
    CHECK(st_seed.num[FPVOS_BURST_DUE] > 0);

    memcpy(&st, &st_seed, sizeof st);
    st.follow = 1;
    ar8030_burst_row(&t, turns, dc, (const ar8030_ci16 (*)[2])x + sym0 + 3 * t.symbol, row);
    ar8030_burst_symbol(&t, &st, turns, 3, row);
    for (int i = 0; i < t.tones; i++) changed_control += st.h[i].i != h_before[i].i || st.h[i].q != h_before[i].q;
    CHECK(changed_control > 0);

    memcpy(&st, &st_seed, sizeof st);
    st.follow = 1;
    st.num[FPVOS_BURST_DUE] *= 16; /* force weak-pilot gate: size < (due/2)^2 */
    ar8030_burst_row(&t, turns, dc, (const ar8030_ci16 (*)[2])x + sym0 + 3 * t.symbol, row);
    ar8030_burst_symbol(&t, &st, turns, 3, row);
    for (int i = 0; i < t.tones; i++) changed_weak += st.h[i].i != h_before[i].i || st.h[i].q != h_before[i].q;
    CHECK(changed_weak == 0);
}

/* Symbol index d wraps into soft[slot]: d=12 overwrites slot 0. */
static void test_soft_slot_wrap(void) {
    static ar8030_burst_tables t;
    static ar8030_burst_state st;
    static ar8030_ci16 x[LEN][2], row[AR8030_BURST_TONES];
    static uint8_t sent[2 * WORDS][L];
    uint32_t turns[FPVOS_BURST_TURN_WORDS];
    ar8030_ci16 dc[2];
    const int32_t w[2][2] = { { 16384, 0 }, { (int32_t)(9000 * 0.6), (int32_t)(-9000 * 0.8) } };
    int32_t e_slot0_before = 0, e_slot0_after = 0;

    CHECK(ar8030_burst_tables_make(&t, 2) == 0);
    CHECK(burst_test_make(&t, 6, 0, 28.0, 0.0, 400.0, 901u, x, sent) > LEAD);
    burst_test_turns(0.0, 400.0, w, t.symbol, turns, dc);
    memset(&st, 0, sizeof st);
    const int sym0 = LEAD + 8 + t.fft / 32;
    memset(x + sym0 + 3 * t.symbol, 0, (size_t)t.symbol * sizeof *x); /* d=0 writes slot 0 with zero soft values */
    for (int k = 0; k <= 3; k++) {
        ar8030_burst_row(&t, turns, dc, (const ar8030_ci16 (*)[2])x + sym0 + k * t.symbol, row);
        ar8030_burst_symbol(&t, &st, turns, k, row);
    }
    for (int i = 0; i < t.tones; i++) e_slot0_before += abs(st.soft[0][0][i]) + abs(st.soft[1][0][i]);
    CHECK(e_slot0_before == 0);
    for (int k = 4; k < 16; k++) {
        ar8030_burst_row(&t, turns, dc, (const ar8030_ci16 (*)[2])x + sym0 + k * t.symbol, row);
        ar8030_burst_symbol(&t, &st, turns, k, row);
    }
    for (int i = 0; i < t.tones; i++) e_slot0_after += abs(st.soft[0][0][i]) + abs(st.soft[1][0][i]);
    CHECK(e_slot0_after > 0);
}

int main(void) {
    signal(SIGALRM, hang_fail);
    alarm(180);
    test_follow_rejects_weak_pilots();
    test_soft_slot_wrap();
    printf("ar8030_burst_symbol_paths_test: ok\n");
    return 0;
}