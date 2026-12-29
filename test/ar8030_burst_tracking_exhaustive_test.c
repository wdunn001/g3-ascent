/*
 * ar8030_burst_tracking_exhaustive_test.c — tracking/loss/reacquisition paths in ar8030_burst.c:
 * symbol indices, pilot gates, loud-step weight, decode budgets (expectations from fpvos_burst.h / ar8030_burst.h).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_burst.h"
#include "ar8030_rx_wide.h"
#include "fpvos_burst.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void hang_fail(int sig) {
    (void)sig;
    _exit(124);
}

enum { L = AR8030_LDPC_N, LEAD = 2048, LEN = LEAD + 27 * 2176 + 512, WORDS = AR8030_BURST_WORDS, PACKED = FPVOS_BURST_PAIRS * 7 * 64 };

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
int  burst_test_moving(const ar8030_burst_tables *t, int mcs, double size, double snr_db, int gone, uint32_t seed, ar8030_ci16 (*x)[2],
                       uint8_t (*sent)[L]);
void burst_test_turns(double carrier, double loud, const int32_t w[2][2], int symbol, uint32_t *turns, ar8030_ci16 dc[2]);

/* k in 0..2 only fills head[]; soft planes stay zero (ar8030_burst_symbol early return). */
static void test_cp_symbols_leave_soft_clear(void) {
    static ar8030_burst_tables t;
    static ar8030_burst_state st;
    static ar8030_ci16 row[AR8030_BURST_TONES];
    uint32_t turns[FPVOS_BURST_TURN_WORDS];
    ar8030_ci16 dc[2];
    const int32_t w[2][2] = { { 16384, 0 }, { 0, 0 } };

    CHECK(ar8030_burst_tables_make(&t, 2) == 0);
    burst_test_turns(0.0, 300.0, w, t.symbol, turns, dc);
    memset(&st, 0, sizeof st);
    memset(row, 0x5a, sizeof row);
    for (int k = 0; k < 3; k++) {
        ar8030_burst_symbol(&t, &st, turns, k, row);
        for (int plane = 0; plane < 6; plane++)
            for (int s = 0; s < FPVOS_BURST_HALF; s++)
                for (int i = 0; i < t.tones; i++) CHECK(st.soft[plane][s][i] == 0);
    }
    CHECK(st.num[FPVOS_BURST_RATE] > 0);
}

/* FPVOS_BURST_UP: very hot symbol 0 is shifted down before header (k=2). */
static void test_symbol0_autoscale(void) {
    static ar8030_burst_tables t;
    static ar8030_burst_state st;
    static ar8030_ci16 row[AR8030_BURST_TONES];
    uint32_t turns[FPVOS_BURST_TURN_WORDS];
    ar8030_ci16 dc[2];
    const int32_t w[2][2] = { { 16384, 0 }, { 0, 0 } };

    CHECK(ar8030_burst_tables_make(&t, 1) == 0);
    burst_test_turns(0.0, 300.0, w, t.symbol, turns, dc);
    memset(&st, 0, sizeof st);
    for (int i = 0; i < t.tones; i++) row[i] = (ar8030_ci16){ 20000, -18000 };
    ar8030_burst_symbol(&t, &st, turns, 0, row);
    CHECK(st.num[FPVOS_BURST_UP] < 0);
}

/* Twice as loud from the middle of data symbol 5 on: the pilots' sum of symbol 6 says so (FPVOS_BURST_SUMS + 4 * d). Its weight goes by the
 * power, 4 times, and is an eighth of that as it has more than twice what it should (docs/status.md): half of what it was. */
static void test_loud_step_reduces_weight_not_pilots(void) {
    static ar8030_burst_tables t;
    static ar8030_ci16 x[LEN][2], row[AR8030_BURST_TONES];
    static uint8_t sent[2 * WORDS][L];
    static ar8030_burst_state st;
    uint32_t turns[FPVOS_BURST_TURN_WORDS];
    ar8030_ci16 dc[2];
    const int32_t w[2][2] = { { (int32_t)(16000 * 0.6), 0 }, { (int32_t)(16000 * 0.4 * 0.17), (int32_t)(-16000 * 0.4 * 0.985) } };
    const double carrier = -44.4;
    int32_t e_control = 0, e_loud = 0;
    const int d_loud = 6, sL = d_loud % FPVOS_BURST_HALF;
    int sym0;

    CHECK(ar8030_burst_tables_make(&t, 2) == 0);
    sym0 = LEAD + 8 + t.fft / 32;
    burst_test_louder = 1.0;
    burst_test_from = LEAD + (int)((3.0 + 5.5) * t.symbol);
    CHECK(burst_test_make(&t, 6, 1, 14.0, carrier, 200.0, 31u, x, sent) > LEAD);
    burst_test_louder = 1.0;
    burst_test_from = 0;
    burst_test_turns(carrier / t.fft, 200.0, w, t.symbol, turns, dc);
    memset(&st, 0, sizeof st);
    for (int k = 0; k < 10; k++) {
        ar8030_burst_row(&t, turns, dc, (const ar8030_ci16 (*)[2])x + sym0 + k * t.symbol, row);
        ar8030_burst_symbol(&t, &st, turns, k, row);
    }
    for (int i = 0; i < t.tones; i++) e_control += abs(st.soft[0][sL][i]) + abs(st.soft[1][sL][i]);
    const int64_t re0 = st.num[FPVOS_BURST_SUMS + 4 * d_loud + 0], im0 = st.num[FPVOS_BURST_SUMS + 4 * d_loud + 1];

    burst_test_louder = 2.0;
    burst_test_from = LEAD + (int)((3.0 + 5.5) * t.symbol);
    CHECK(burst_test_make(&t, 6, 1, 14.0, carrier, 200.0, 31u, x, sent) > LEAD);
    burst_test_louder = 1.0;
    burst_test_from = 0;
    burst_test_turns(carrier / t.fft, 200.0, w, t.symbol, turns, dc);
    memset(&st, 0, sizeof st);
    for (int k = 0; k < 10; k++) {
        ar8030_burst_row(&t, turns, dc, (const ar8030_ci16 (*)[2])x + sym0 + k * t.symbol, row);
        ar8030_burst_symbol(&t, &st, turns, k, row);
    }
    for (int i = 0; i < t.tones; i++) {
        e_loud += abs(st.soft[0][sL][i]) + abs(st.soft[1][sL][i]);
    }
    const int64_t re1 = st.num[FPVOS_BURST_SUMS + 4 * d_loud + 0], im1 = st.num[FPVOS_BURST_SUMS + 4 * d_loud + 1];
    const int64_t size0 = re0 * re0 + im0 * im0, size1 = re1 * re1 + im1 * im1;
    printf("loud-step soft energy control=%d loud=%d, pilots' power times %.2f\n", e_control, e_loud, (double)size1 / (double)(size0 ? size0 : 1));
    CHECK(size0 > 0);
    CHECK(4 * size1 > 9 * size0 && 4 * size1 < 25 * size0); /* 1.5 to 2.5 times the size */
    CHECK(e_loud > 0 && e_control > 0);
    CHECK(4 * e_loud < 3 * e_control);
}

/* Single muted data symbol (burst_test_moving gone>=0): burst continues; second half decodes. */
static void test_reacquire_after_one_muted_symbol(void) {
    static ar8030_burst_tables t;
    static ar8030_ci16 x[LEN][2], row[AR8030_BURST_TONES];
    static uint8_t sent[2 * WORDS][L], packed[PACKED];
    static ar8030_burst_state st;
    uint32_t turns[FPVOS_BURST_TURN_WORDS], head[FPVOS_BURST_HEAD_WORDS];
    const int32_t w[2][2] = { { 16384, 0 }, { 0, 0 } };
    ar8030_ci16 dc[2];
    int halves[2] = { 0, 0 };

    CHECK(ar8030_burst_tables_make(&t, 4) == 0);
    CHECK(burst_test_moving(&t, 8, 0.0, 30.0, 6, 517u, x, sent) > LEAD);
    burst_test_turns(0.0, 300.0, w, t.symbol, turns, dc);
    memset(&st, 0, sizeof st);
    st.follow = 1;
    const int sym0 = LEAD + 8 + t.fft / 32;
    const ar8030_ldpc_rate mcs_code = AR8030_LDPC_R34;
    const int pairs = (int)fpvos_burst_pairs(2u, 4u); /* MCS 8 at m=4 */
    const int data = L - ar8030_ldpc_checks(mcs_code);
    for (int k = 0; k < 27; k++) {
        ar8030_burst_row(&t, turns, dc, (const ar8030_ci16 (*)[2])x + sym0 + k * t.symbol, row);
        ar8030_burst_symbol(&t, &st, turns, k, row);
        if (k != 14 && k != 26) continue;
        const int half = k == 26;
        halves[half] = ar8030_burst_decode(&t, &st, half, 24 * 4, head, packed);
        if (halves[half] != 0) continue;
        CHECK(st.num[FPVOS_BURST_RATE] == 2);
        uint8_t bits[WORDS * L];
        ar8030_words_bits(packed, mcs_code, pairs, bits);
        for (int v = 0; v < 2 * pairs; v++)
            CHECK(memcmp(bits + v * data, sent[half * 2 * pairs + v], (size_t)data) == 0);
    }
    printf("muted sym 6 m=4 MCS=8: first=%d second=%d wrong\n", halves[0], halves[1]);
    CHECK(halves[1] == 0);
}

/* ar8030_burst_decode: passes=0 skips LDPC but still fills head rate/pairs. */
static void test_decode_zero_passes_head(void) {
    static ar8030_burst_tables t;
    static ar8030_burst_state st;
    uint32_t head[FPVOS_BURST_HEAD_WORDS];
    uint8_t packed[PACKED];
    CHECK(ar8030_burst_tables_make(&t, 2) == 0);
    memset(&st, 0, sizeof st);
    st.num[FPVOS_BURST_RATE] = 1;
    memset(head, 0, sizeof head);
    const int pairs = (int)fpvos_burst_pairs(1u, 2u);
    (void)ar8030_burst_decode(&t, &st, 0, 0, head, packed);
    CHECK(head[FPVOS_BURST_H_RATE] == 1u);
    CHECK(head[FPVOS_BURST_H_PAIRS] == (uint32_t)pairs);
    CHECK(head[FPVOS_BURST_H_HALF] == 0u);
    for (int p = 0; p < pairs; p++) CHECK(fpvos_burst_took(head[FPVOS_BURST_H_FAILS + p]) == 0u);
}

/* Soft slot index wraps at FPVOS_BURST_HALF: d=12 overwrites slot 0. */
static void test_half_burst_soft_alias(void) {
    static ar8030_burst_tables t;
    static ar8030_burst_state st;
    static ar8030_ci16 x[LEN][2], row[AR8030_BURST_TONES];
    static uint8_t sent[2 * WORDS][L];
    uint32_t turns[FPVOS_BURST_TURN_WORDS];
    ar8030_ci16 dc[2];
    const int32_t w[2][2] = { { 16384, 0 }, { (int32_t)(9000 * 0.6), (int32_t)(-9000 * 0.8) } };

    CHECK(ar8030_burst_tables_make(&t, 2) == 0);
    CHECK(burst_test_make(&t, 6, 0, 28.0, 0.0, 400.0, 702u, x, sent) > LEAD);
    burst_test_turns(0.0, 400.0, w, t.symbol, turns, dc);
    memset(&st, 0, sizeof st);
    const int sym0 = LEAD + 8 + t.fft / 32;
    memset(x + sym0 + 3 * t.symbol, 0, (size_t)t.symbol * sizeof *x); /* d=0 */
    for (int k = 0; k <= 3; k++) {
        ar8030_burst_row(&t, turns, dc, (const ar8030_ci16 (*)[2])x + sym0 + k * t.symbol, row);
        ar8030_burst_symbol(&t, &st, turns, k, row);
    }
    int32_t e0_before = 0, e0_after = 0;
    for (int i = 0; i < t.tones; i++) e0_before += abs(st.soft[0][0][i]) + abs(st.soft[1][0][i]);
    CHECK(e0_before == 0);
    for (int k = 4; k < 16; k++) {
        ar8030_burst_row(&t, turns, dc, (const ar8030_ci16 (*)[2])x + sym0 + k * t.symbol, row);
        ar8030_burst_symbol(&t, &st, turns, k, row);
    }
    for (int i = 0; i < t.tones; i++) e0_after += abs(st.soft[0][0][i]) + abs(st.soft[1][0][i]);
    CHECK(e0_after > 0);
}

/* Malformed: rate 0 leaves decode head at rate 0 and zero pairs. */
static void test_decode_without_rate(void) {
    static ar8030_burst_tables t;
    static ar8030_burst_state st;
    uint32_t head[FPVOS_BURST_HEAD_WORDS];
    uint8_t packed[PACKED];
    CHECK(ar8030_burst_tables_make(&t, 4) == 0);
    memset(&st, 0, sizeof st);
    memset(head, 0xaa, sizeof head);
    CHECK(ar8030_burst_decode(&t, &st, 0, 100, head, packed) == 0);
    CHECK(head[FPVOS_BURST_H_RATE] == 0u);
    CHECK(head[FPVOS_BURST_H_PAIRS] == 0u);
}

int main(void) {
    signal(SIGALRM, hang_fail);
    alarm(180);
    test_cp_symbols_leave_soft_clear();
    test_symbol0_autoscale();
    test_loud_step_reduces_weight_not_pilots();
    test_reacquire_after_one_muted_symbol();
    test_decode_zero_passes_head();
    test_half_burst_soft_alias();
    test_decode_without_rate();
    printf("ar8030_burst_tracking_exhaustive_test: ok\n");
    return 0;
}