/*
 * ar8030_burst_decode_budget_test.c — decode hopeless gate, pass budget, fpvos_burst_follows.
 * Hopeless thresholds: dsp/ceva/build_fpvos_burst.py RATES (not ar8030_burst.c ternaries).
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

/* (code, hopeless) per 1-based rate — build_fpvos_burst.py RATES / CODES */
static const struct { ar8030_ldpc_rate code; int hopeless; } k_dsp_rate[8] = {
    { 0, 0 },
    { AR8030_LDPC_R12, 440 },
    { AR8030_LDPC_R34, 260 },
    { AR8030_LDPC_R12, 440 },
    { AR8030_LDPC_R34, 260 },
    { AR8030_LDPC_R12, 500 },
    { AR8030_LDPC_R12, 500 },
    { AR8030_LDPC_R23, 330 },
};

int  burst_test_make(const ar8030_burst_tables *t, int mcs, int which, double snr_db, double carrier, double loud, uint32_t seed,
                     ar8030_ci16 (*x)[2], uint8_t (*sent)[L]);
void burst_test_turns(double carrier, double loud, const int32_t w[2][2], int symbol, uint32_t *turns, ar8030_ci16 dc[2]);

static void fill_soft_guess(ar8030_burst_state *st, const ar8030_burst_tables *t, unsigned seed) {
    for (int plane = 0; plane < 6; plane++)
        for (int s = 0; s < FPVOS_BURST_HALF; s++)
            for (int i = 0; i < t->tones; i++)
                st->soft[plane][s][i] =
                    (int16_t)(((seed + (unsigned)(plane * 97 + s * 31 + i * 7)) * 2654435761u >> 16) % 4001u - 2000);
}

static int syndrome_fails_before_decode(const ar8030_burst_tables *t, const ar8030_burst_state *st, int half) {
    const int rate_1 = st->num[FPVOS_BURST_RATE];
    const ar8030_ldpc_rate code = k_dsp_rate[rate_1].code;
    const int pairs = (int)fpvos_burst_pairs((uint32_t)rate_1, (uint32_t)t->m);
    int16_t llr[2][AR8030_LDPC_N];
    uint8_t word[2][AR8030_LDPC_N];
    int fails = 0;
    for (int p = 0; p < pairs; p++) {
        (void)half;
        ar8030_burst_llr(t, st, p, llr);
        for (int v = 0; v < 2; v++) {
            for (int i = 0; i < AR8030_LDPC_N; i++) word[v][i] = (uint8_t)(llr[v][i] < 0);
            fails += ar8030_ldpc_syndrome_at(code, word[v], NULL, NULL);
        }
    }
    return fails;
}

static int both_words_above_hopeless(const ar8030_burst_tables *t, ar8030_burst_state *st, int rate_1) {
    const int hopeless = k_dsp_rate[rate_1].hopeless;
    const ar8030_ldpc_rate code = k_dsp_rate[rate_1].code;
    const int pairs = (int)fpvos_burst_pairs((uint32_t)rate_1, (uint32_t)t->m);
    int16_t llr[2][AR8030_LDPC_N];
    uint8_t word[2][AR8030_LDPC_N];
    for (int p = 0; p < pairs; p++) {
        ar8030_burst_llr(t, st, p, llr);
        for (int v = 0; v < 2; v++) {
            for (int i = 0; i < AR8030_LDPC_N; i++) word[v][i] = (uint8_t)(llr[v][i] < 0);
            const int fails = ar8030_ldpc_syndrome_at(code, word[v], NULL, NULL);
            if (fails <= hopeless) return 0;
        }
    }
    return 1;
}

static void test_decode_skips_ldpc_when_hopeless(void) {
    ar8030_burst_tables t;
    ar8030_burst_state st;
    uint32_t head[FPVOS_BURST_HEAD_WORDS];
    uint8_t packed[FPVOS_BURST_PAIRS * 7 * 64];
    const int rate_1 = 2;

    CHECK(ar8030_burst_tables_make(&t, 4) == 0);
    memset(&st, 0, sizeof st);
    st.num[FPVOS_BURST_RATE] = rate_1;
    unsigned seed = 0u;
    for (; seed < 50000u; seed++) {
        fill_soft_guess(&st, &t, seed);
        if (both_words_above_hopeless(&t, &st, rate_1)) break;
    }
    CHECK(seed < 50000u);

    const int pairs = (int)fpvos_burst_pairs((uint32_t)rate_1, 4u);
    memset(head, 0xaa, sizeof head);
    memset(packed, 0x55, sizeof packed);
    const int left = ar8030_burst_decode(&t, &st, 0, 99, head, packed);
    CHECK(left == 2 * pairs);
    CHECK(head[FPVOS_BURST_H_RATE] == (uint32_t)rate_1);
    CHECK(head[FPVOS_BURST_H_PAIRS] == (uint32_t)pairs);
    for (int p = 0; p < pairs; p++) {
        const uint32_t w = head[FPVOS_BURST_H_FAILS + p];
        CHECK(fpvos_burst_took(w) == 0u);
        CHECK(fpvos_burst_fails(w) != 0u);
    }
}

static void test_fpvos_burst_follows_contract(void) {
    CHECK(fpvos_burst_follows(5u) == 0u);
    CHECK(fpvos_burst_follows(10u) == 0u);
    CHECK(fpvos_burst_follows(20u) != 0u);
    CHECK(fpvos_burst_follows(40u) != 0u);
}

static void test_decode_uses_passes_on_clean_burst(void) {
    static ar8030_burst_tables t;
    static ar8030_ci16 x[LEN][2], row[AR8030_BURST_TONES];
    static uint8_t sent[2 * WORDS][L], packed[PACKED];
    static ar8030_burst_state st;
    uint32_t turns[FPVOS_BURST_TURN_WORDS], head[FPVOS_BURST_HEAD_WORDS];
    const int32_t w[2][2] = { { 16384, 0 }, { (int32_t)(9000 * 0.6), (int32_t)(-9000 * 0.8) } };
    ar8030_ci16 dc[2];
    int took_sum = 0;

    CHECK(ar8030_burst_tables_make(&t, 4) == 0);
    /* High SNR often yields syndrome-clean soft bits before LDPC; need a little noise so passes run. */
    CHECK(burst_test_make(&t, 8, 0, 17.0, -22.0, 500.0, 901u, x, sent) > LEAD);
    burst_test_turns(-22.0 / t.fft, 500.0, w, t.symbol, turns, dc);
    memset(&st, 0, sizeof st);
    st.follow = 1;
    const int sym0 = LEAD + 8 + t.fft / 32;
    for (int k = 0; k < 27; k++) {
        ar8030_burst_row(&t, turns, dc, (const ar8030_ci16 (*)[2])x + sym0 + k * t.symbol, row);
        ar8030_burst_symbol(&t, &st, turns, k, row);
        if (k != 14 && k != 26) continue;
        const int half = k == 26;
        const int pairs = (int)fpvos_burst_pairs((uint32_t)st.num[FPVOS_BURST_RATE], 4u);
        CHECK(syndrome_fails_before_decode(&t, &st, half) > 0);
        CHECK(ar8030_burst_decode(&t, &st, half, 12 * pairs, head, packed) == 0);
        for (int p = 0; p < pairs; p++) took_sum += (int)fpvos_burst_took(head[FPVOS_BURST_H_FAILS + p]);
    }
    CHECK(took_sum > 0);
}

static void test_decode_zero_passes_leaves_words_wrong_on_noisy_soft(void) {
    static ar8030_burst_tables t;
    static ar8030_ci16 x[LEN][2], row[AR8030_BURST_TONES];
    static uint8_t sent[2 * WORDS][L], packed[PACKED];
    static ar8030_burst_state st;
    uint32_t turns[FPVOS_BURST_TURN_WORDS], head[FPVOS_BURST_HEAD_WORDS];
    const int32_t w[2][2] = { { 16384, 0 }, { (int32_t)(9000 * 0.6), (int32_t)(-9000 * 0.8) } };
    ar8030_ci16 dc[2];

    CHECK(ar8030_burst_tables_make(&t, 4) == 0);
    CHECK(burst_test_make(&t, 8, 0, 17.0, -22.0, 500.0, 902u, x, sent) > LEAD);
    burst_test_turns(-22.0 / t.fft, 500.0, w, t.symbol, turns, dc);
    memset(&st, 0, sizeof st);
    st.follow = 1;
    const int sym0 = LEAD + 8 + t.fft / 32;
    for (int k = 0; k < 15; k++) {
        ar8030_burst_row(&t, turns, dc, (const ar8030_ci16 (*)[2])x + sym0 + k * t.symbol, row);
        ar8030_burst_symbol(&t, &st, turns, k, row);
    }
    const int pairs = (int)fpvos_burst_pairs((uint32_t)st.num[FPVOS_BURST_RATE], 4u);
    CHECK(st.num[FPVOS_BURST_RATE] == 2 && pairs == 16);
    CHECK(syndrome_fails_before_decode(&t, &st, 0) > 0);
    memset(head, 0, sizeof head);
    const int left = ar8030_burst_decode(&t, &st, 0, 0, head, packed);
    /* Without a pass the head has the checks that fail as received, word by word; a word may have come through whole */
    int wrong = 0;
    for (int p = 0; p < pairs; p++) {
        int16_t llr[2][L];
        uint32_t fails[2];
        ar8030_burst_llr(&t, &st, p, llr);
        for (int v = 0; v < 2; v++) {
            uint8_t word[L];
            for (int i = 0; i < L; i++) word[i] = (uint8_t)(llr[v][i] < 0);
            fails[v] = (uint32_t)ar8030_ldpc_syndrome_at(k_dsp_rate[2].code, word, NULL, NULL);
            wrong += fails[v] != 0u;
        }
        CHECK(head[FPVOS_BURST_H_FAILS + p] == (fails[0] | fails[1] << 16));
        CHECK(fpvos_burst_took(head[FPVOS_BURST_H_FAILS + p]) == 0u);
    }
    CHECK(wrong > 0 && left == wrong);
}

int main(void) {
    signal(SIGALRM, hang_fail);
    alarm(180);
    test_fpvos_burst_follows_contract();
    test_decode_skips_ldpc_when_hopeless();
    test_decode_uses_passes_on_clean_burst();
    test_decode_zero_passes_leaves_words_wrong_on_noisy_soft();
    printf("ar8030_burst_decode_budget_test: ok\n");
    return 0;
}