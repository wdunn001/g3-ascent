/*
<<<<<<< HEAD
 * ar8030_burst_loss_regress_test.c — regressions for wiped/muted symbols and synthesis order
 * (expectations from fpvos_burst.h / ar8030_burst.h contracts).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void hang_fail(int sig) {
    (void)sig;
    _exit(124);
}

#include "ar8030_burst.h"
#include "ar8030_rx_wide.h"
=======
 * ar8030_burst_loss_regress_test.c — bursts with symbols wiped out: nothing of a wiped one reaches the
 * soft values, and MCS 6 still decodes.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_burst.h"
#include "ar8030_rx_wide.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
>>>>>>> origin/main

enum { L = AR8030_LDPC_N, LEAD = 2048, LEN = LEAD + 27 * 2176 + 512, WORDS = AR8030_BURST_WORDS, PACKED = FPVOS_BURST_PAIRS * 7 * 64 };

#define CHECK(c)                                                                                   \
    do {                                                                                           \
        if (!(c)) {                                                                                \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #c);                   \
            abort();                                                                               \
        }                                                                                          \
    } while (0)

int burst_test_make(const ar8030_burst_tables *t, int mcs, int which, double snr_db, double carrier, double loud, uint32_t seed,
                    ar8030_ci16 (*x)[2], uint8_t (*sent)[L]);
<<<<<<< HEAD
int burst_test_moving(const ar8030_burst_tables *t, int mcs, double size, double snr_db, int gone, uint32_t seed, ar8030_ci16 (*x)[2],
                       uint8_t (*sent)[L]);
=======
>>>>>>> origin/main
void burst_test_turns(double carrier, double loud, const int32_t w[2][2], int symbol, uint32_t *turns, ar8030_ci16 dc[2]);

static int rate_of(int mcs) {
    for (int r = 0; r < AR8030_RATES_WIDE; r++)
        if (ar8030_rates_wide[r] == mcs) return r + 1;
    return -1;
}

static ar8030_ldpc_rate code_of(int mcs) {
    return mcs == 10 ? AR8030_LDPC_R23 : mcs == 5 || mcs == 8 ? AR8030_LDPC_R34 : AR8030_LDPC_R12;
}

<<<<<<< HEAD
static int decode_moving_burst(int m, int mcs, double snr_db, int gone, uint32_t seed) {
    static ar8030_burst_tables t;
    static ar8030_ci16 x[LEN][2], row[AR8030_BURST_TONES];
    static uint8_t sent[2 * WORDS][L], packed[PACKED];
    static ar8030_burst_state st;
    uint32_t turns[FPVOS_BURST_TURN_WORDS], head[FPVOS_BURST_HEAD_WORDS];
    const int32_t w[2][2] = { { 16384, 0 }, { 0, 0 } };
    ar8030_ci16 dc[2];
    int wrong = 0;

    CHECK(ar8030_burst_tables_make(&t, m) == 0);
    CHECK(burst_test_moving(&t, mcs, 0.0, snr_db, gone, seed, x, sent) > LEAD);
    burst_test_turns(0.0, 300.0, w, t.symbol, turns, dc);
    memset(&st, 0, sizeof st);
    st.follow = 1;
    const int sym0 = LEAD + 8 + t.fft / 32;
    const ar8030_ldpc_rate mcs_code = code_of(mcs);
    const int pairs = (int)fpvos_burst_pairs((uint32_t)rate_of(mcs), (uint32_t)m);
    const int data = L - ar8030_ldpc_checks(mcs_code);
    for (int k = 0; k < 27; k++) {
        ar8030_burst_row(&t, turns, dc, (const ar8030_ci16 (*)[2])x + sym0 + k * t.symbol, row);
        ar8030_burst_symbol(&t, &st, turns, k, row);
        if (k != 14 && k != 26) continue;
        const int half = k == 26;
        const int this_wrong = ar8030_burst_decode(&t, &st, half, 12 * pairs, head, packed);
        wrong += this_wrong;
        if (this_wrong != 0) continue;
        uint8_t bits[WORDS * L];
        ar8030_words_bits(packed, mcs_code, pairs, bits);
        for (int v = 0; v < 2 * pairs; v++)
            CHECK(memcmp(bits + v * data, sent[half * 2 * pairs + v], (size_t)data) == 0);
    }
    return wrong;
}

static void test_moving_follow_recovers_payload(void) {
    CHECK(decode_moving_burst(2, 8, 28.0, -9, 13u) == 0);
}

=======
>>>>>>> origin/main
static int run_wiped_decode(int m, int mcs, int wipe_from, int wipe_count) {
    static ar8030_burst_tables t;
    static ar8030_ci16 x[LEN][2], row[AR8030_BURST_TONES];
    static uint8_t sent[2 * WORDS][L], packed[PACKED];
    static ar8030_burst_state st;
    uint32_t turns[FPVOS_BURST_TURN_WORDS], head[FPVOS_BURST_HEAD_WORDS];
    const int32_t w[2][2] = { { 16384, 0 }, { (int32_t)(9000 * 0.62), (int32_t)(-9000 * 0.78) } };
    ar8030_ci16 dc[2];
    int wrong = 0, nonzero = 0;

    CHECK(ar8030_burst_tables_make(&t, m) == 0);
    const int sym0 = LEAD + 8 + t.fft / 32;
    CHECK(burst_test_make(&t, mcs, 0, 32.0, 1.2, 400.0, 811u + (uint32_t)mcs, x, sent) > LEAD);
    for (int d = wipe_from; d < wipe_from + wipe_count; d++) {
        const int k = 3 + d;
        memset(x + sym0 + k * t.symbol, 0, (size_t)t.symbol * sizeof(*x));
    }
    burst_test_turns(1.2 / t.fft, 400.0, w, t.symbol, turns, dc);
    memset(&st, 0, sizeof st);
    st.follow = 1;
    for (int k = 0; k < 27; k++) {
        ar8030_burst_row(&t, turns, dc, (const ar8030_ci16 (*)[2])x + sym0 + k * t.symbol, row);
        ar8030_burst_symbol(&t, &st, turns, k, row);
        if (wipe_count == 1 && k == 3 + wipe_from) {
            const int s = wipe_from % FPVOS_BURST_HALF;
            for (int i = 0; i < t.tones; i++) nonzero += st.soft[0][s][i] != 0 || st.soft[1][s][i] != 0;
        }
        if (k != 14 && k != 26) continue;
        const int pairs = (int)fpvos_burst_pairs((uint32_t)rate_of(mcs), (uint32_t)m);
<<<<<<< HEAD
        const int half = k == 26;
        const int this_wrong = ar8030_burst_decode(&t, &st, half, 12 * pairs, head, packed);
        wrong += this_wrong;
        if (this_wrong != 0) continue;
        const int data = L - ar8030_ldpc_checks(code_of(mcs));
=======
        wrong += ar8030_burst_decode(&t, &st, k == 26, 12 * pairs, head, packed);
        if (wrong) continue;
        const int half = k == 26, data = L - ar8030_ldpc_checks(code_of(mcs));
>>>>>>> origin/main
        uint8_t bits[WORDS * L];
        ar8030_words_bits(packed, code_of(mcs), pairs, bits);
        for (int v = 0; v < 2 * pairs; v++)
            CHECK(memcmp(bits + v * data, sent[half * 2 * pairs + v], (size_t)data) == 0);
    }
    if (wipe_count == 1) CHECK(nonzero == 0);
    return wrong;
}

static void test_wiped_symbols(void) {
    CHECK(run_wiped_decode(2, 6, 5, 1) == 0);
    CHECK(run_wiped_decode(2, 6, 5, 2) == 0);
<<<<<<< HEAD
    CHECK(run_wiped_decode(2, 8, 5, 1) == 0);
    /* R3/4: two consecutive wiped symbols are not fully recoverable (see test_deep_fade_reacquire). */
    const int wrong = run_wiped_decode(2, 8, 5, 2);
    const int words = 2 * (int)fpvos_burst_pairs((uint32_t)rate_of(8), 2u);
    CHECK(wrong < words);
}

int main(void) {
    signal(SIGALRM, hang_fail);
    alarm(180);
    test_moving_follow_recovers_payload();
=======
}

int main(void) {
>>>>>>> origin/main
    test_wiped_symbols();
    printf("ar8030_burst_loss_regress_test: ok\n");
    return 0;
}