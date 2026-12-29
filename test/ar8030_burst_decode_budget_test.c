/*
 * ar8030_burst_decode_budget_test.c — decode hopeless gate and fpvos_burst_follows contract.
 * Hopeless thresholds from ar8030_burst_decode() in service/ar8030_burst.c (r = rate - 1).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_burst.h"
#include "ar8030_rx_wide.h"
#include "fpvos_burst.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(c)                                                                                   \
    do {                                                                                           \
        if (!(c)) {                                                                                \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #c);                   \
            abort();                                                                               \
        }                                                                                          \
    } while (0)

static ar8030_ldpc_rate code_of_rate_1(int rate) {
    if (rate == 7) return AR8030_LDPC_R23;
    if (rate == 2 || rate == 4) return AR8030_LDPC_R34;
    return AR8030_LDPC_R12;
}

/* r is zero-based (st->num[FPVOS_BURST_RATE] - 1), matching ar8030_burst_decode(). */
static int hopeless_of_r(int r) { return r == 6 ? 330 : r >= 4 ? 500 : r % 2 ? 260 : 440; }

static void fill_soft_guess(ar8030_burst_state *st, const ar8030_burst_tables *t, unsigned seed) {
    for (int plane = 0; plane < 6; plane++)
        for (int s = 0; s < FPVOS_BURST_HALF; s++)
            for (int i = 0; i < t->tones; i++)
                st->soft[plane][s][i] =
                    (int16_t)(((seed + (unsigned)(plane * 97 + s * 31 + i * 7)) * 2654435761u >> 16) % 4001u - 2000);
}

static int both_words_hopeless(const ar8030_burst_tables *t, ar8030_burst_state *st) {
    const int rate_1 = st->num[FPVOS_BURST_RATE];
    const int r = rate_1 - 1;
    const int hopeless = hopeless_of_r(r);
    const ar8030_ldpc_rate code = code_of_rate_1(rate_1);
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

    CHECK(ar8030_burst_tables_make(&t, 4) == 0);
    memset(&st, 0, sizeof st);
    st.num[FPVOS_BURST_RATE] = 2; /* wide MCS 8, r=1, hopeless=260 */
    unsigned seed = 0u;
    for (; seed < 50000u; seed++) {
        fill_soft_guess(&st, &t, seed);
        if (both_words_hopeless(&t, &st)) break;
    }
    CHECK(seed < 50000u);

    const int pairs = (int)fpvos_burst_pairs(2u, 4u);
    memset(head, 0xaa, sizeof head);
    memset(packed, 0x55, sizeof packed);
    const int left = ar8030_burst_decode(&t, &st, 0, 99, head, packed);
    CHECK(left == 2 * pairs);
    CHECK(head[FPVOS_BURST_H_RATE] == 2u);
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

static void test_hopeless_threshold_table(void) {
    /* Independent of implementation: hopeless depends only on zero-based r. */
    CHECK(hopeless_of_r(0) == 440);
    CHECK(hopeless_of_r(1) == 260);
    CHECK(hopeless_of_r(2) == 440);
    CHECK(hopeless_of_r(3) == 260);
    CHECK(hopeless_of_r(4) == 500);
    CHECK(hopeless_of_r(5) == 500);
    CHECK(hopeless_of_r(6) == 330);
}

int main(void) {
    test_hopeless_threshold_table();
    test_fpvos_burst_follows_contract();
    test_decode_skips_ldpc_when_hopeless();
    printf("ar8030_burst_decode_budget_test: ok\n");
    return 0;
}