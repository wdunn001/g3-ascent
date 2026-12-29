/*
 * ar8030_burst_api_test.c — host tests for ar8030_burst.c API surfaces: table build boundaries,
 * bend/still helpers, decode/llr contracts, and malformed state (no burst_test synthesis).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_burst.h"
#include "ar8030_phy.h"
#include "ar8030_rx_wide.h"
#include "fpvos_bins_sched.h"

#include <assert.h>
<<<<<<< HEAD
#include <signal.h>
=======
>>>>>>> origin/main
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
<<<<<<< HEAD
#include <unistd.h>

static void hang_fail(int sig) {
    (void)sig;
    _exit(124);
}
=======
>>>>>>> origin/main

#define CHECK(c)                                                                                   \
    do {                                                                                           \
        if (!(c)) {                                                                                \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #c);                   \
            abort();                                                                               \
        }                                                                                          \
    } while (0)

<<<<<<< HEAD
static uint32_t bend_word(int16_t i, int16_t q) { return (uint32_t)(uint16_t)i | (uint32_t)(uint16_t)q << 16; }
=======
static int rate_index(int mcs) {
    for (int r = 0; r < AR8030_RATES_WIDE; r++)
        if (ar8030_rates_wide[r] == mcs) return r + 1;
    return -1;
}

static ar8030_ldpc_rate code_of_rate(int rate_1based) {
    if (rate_1based == 7) return AR8030_LDPC_R23;
    if (rate_1based == 2 || rate_1based == 4) return AR8030_LDPC_R34;
    return AR8030_LDPC_R12;
}

static int hopeless_of_r(int r) { return r == 6 ? 330 : r >= 4 ? 500 : r % 2 ? 260 : 440; }

/* All-zero soft sums to LLR 0 and often a valid codeword; pick soft that fails both syndromes above hopeless. */
static void soft_hopeless(const ar8030_burst_tables *t, ar8030_burst_state *st) {
    const int r = st->num[FPVOS_BURST_RATE] - 1;
    const int hopeless = hopeless_of_r(r);
    const ar8030_ldpc_rate code = code_of_rate(st->num[FPVOS_BURST_RATE]);
    for (unsigned seed = 1u; seed < 20000u; seed++) {
        for (int plane = 0; plane < 6; plane++)
            for (int s = 0; s < FPVOS_BURST_HALF; s++)
                for (int i = 0; i < t->tones; i++)
                    st->soft[plane][s][i] =
                        (int16_t)(((seed + (unsigned)(plane * 97 + s * 31 + i * 7)) * 2654435761u >> 16) % 4001u - 2000);
        int16_t llr[2][AR8030_LDPC_N];
        uint8_t word[2][AR8030_LDPC_N];
        const int pairs = (int)fpvos_burst_pairs((uint32_t)r + 1u, (uint32_t)t->m);
        int ok = pairs > 0;
        for (int p = 0; p < pairs && ok; p++) {
            ar8030_burst_llr(t, st, p, llr);
            for (int v = 0; v < 2; v++) {
                for (int i = 0; i < AR8030_LDPC_N; i++) word[v][i] = (uint8_t)(llr[v][i] < 0);
                const int fails = ar8030_ldpc_syndrome_at(code, word[v], NULL, NULL);
                if (fails <= hopeless) ok = 0;
            }
        }
        if (ok) return;
    }
    CHECK(0);
}
>>>>>>> origin/main

static void test_tables_make_boundaries(void) {
    ar8030_burst_tables t;
    const int bad[] = { 0, 3, 5, -1, 8 };
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) CHECK(ar8030_burst_tables_make(&t, bad[i]) == -1);
    for (int m = 1; m <= 4; m *= 2) {
        CHECK(ar8030_burst_tables_make(&t, m) == 0);
        CHECK(t.m == m);
        CHECK(t.tones == m * FPVOS_BURST_TONES);
        CHECK(t.fft == (m == 4 ? 2048 : 1024));
        CHECK(t.symbol == t.fft + t.fft / 16);
        CHECK(t.marks > 0);
<<<<<<< HEAD
=======
        if (m == 1) CHECK(t.rates == 0x4f);
        else CHECK(t.rates == 0x7f);
>>>>>>> origin/main
        for (int r = 0; r < FPVOS_BURST_RATES; r++) {
            const uint32_t rate = (uint32_t)r + 1u;
            const uint32_t expect = fpvos_burst_pairs(rate, (uint32_t)m);
            if (!(t.rates >> r & 1)) CHECK(expect == 0u || m == 1);
            else CHECK(expect > 0u);
        }
    }
}

static void test_burst_cell_invariants(void) {
    ar8030_burst_tables t;
    CHECK(ar8030_burst_tables_make(&t, 2) == 0);
<<<<<<< HEAD
    const int slot = FPVOS_BURST_HALF * t.tones;
    const int soft_values = 6 * slot;
=======
>>>>>>> origin/main
    for (int r = 0; r < FPVOS_BURST_RATES; r++) {
        if (!(t.rates >> r & 1)) continue;
        const int rate = r + 1;
        const int pairs = (int)fpvos_burst_pairs((uint32_t)rate, 2u);
        const int twice = ar8030_rates_wide[r] == -1;
        for (int p = 0; p < pairs; p++) {
            for (int half = 0; half <= twice; half++) {
                for (int i = 0; i < AR8030_LDPC_N; i++) {
                    const int at = ar8030_burst_cell(&t, rate, p, half, i);
                    CHECK(at >= 0);
<<<<<<< HEAD
                    CHECK(at < soft_values);
                    const int plane = at / slot;
=======
                    const int plane = at / (FPVOS_BURST_HALF * t.tones);
>>>>>>> origin/main
                    CHECK(plane >= 0 && plane < 6);
                }
            }
        }
    }
}

static void test_sym0_row(void) {
<<<<<<< HEAD
    uint32_t row_zero[AR8030_BURST_TONES], row_built[AR8030_BURST_TONES];
    for (int m = 1; m <= 4; m *= 2) {
        const int n = ar8030_burst_sym0_row(m, 0, row_zero);
        CHECK(n == m * FPVOS_BURST_TONES);
        int active = 0;
        for (int i = 0; i < n; i++) {
            const int tone = i - 216 * m + (i >= 216 * m);
            const int16_t re = (int16_t)(row_zero[i] & 0xffffu), im = (int16_t)(row_zero[i] >> 16);
            if (tone % 2 != 0) {
                CHECK(re == 0 && im == 0);
            } else {
                CHECK((re == FPVOS_BURST_SYM0_RE && im == FPVOS_BURST_SYM0_IM) ||
                      (re == -FPVOS_BURST_SYM0_RE && im == -FPVOS_BURST_SYM0_IM));
=======
    uint8_t u[FPVOS_BURST_PERIOD], v[FPVOS_BURST_PERIOD];
    uint32_t row[AR8030_BURST_TONES];
    fpvos_burst_seq(u, v);
    for (int m = 1; m <= 4; m *= 2) {
        const int n = ar8030_burst_sym0_row(m, 0, row);
        CHECK(n == m * FPVOS_BURST_TONES);
        int active = 0;
        for (int i = 0; i < n; i++) {
            const int sign = fpvos_burst_sym0(u, v, m, 0, i);
            const int16_t re = (int16_t)(row[i] & 0xffffu), im = (int16_t)(row[i] >> 16);
            if (!sign) CHECK(re == 0 && im == 0);
            else {
                CHECK(re == (int16_t)(sign * FPVOS_BURST_SYM0_RE) && im == (int16_t)(sign * FPVOS_BURST_SYM0_IM));
>>>>>>> origin/main
                active++;
            }
        }
        CHECK(active == 216 * m);
<<<<<<< HEAD
        CHECK(ar8030_burst_sym0_row(m, FPVOS_BURST_ID_BUILT, row_built) == n);
        int diff = 0;
        for (int i = 0; i < n; i++) diff += row_zero[i] != row_built[i];
        CHECK(diff > 0);
=======
        CHECK(ar8030_burst_sym0_row(m, FPVOS_BURST_ID_BUILT, row) == n);
>>>>>>> origin/main
    }
}

static void test_bend_contract(void) {
    ar8030_ci16 v[2048];
    uint32_t b[FPVOS_BEND_WORDS];
    memset(b, 0, sizeof b);
    b[FPVOS_BEND_HOW] = FPVOS_BEND_SIZES;
    for (int i = 0; i < 2048; i++) v[i] = (ar8030_ci16){ 1000, -500 };
    ar8030_burst_bend(v, 2, b);
    CHECK(b[FPVOS_BEND_SIZE] == 0u && b[FPVOS_BEND_SIZE + 1] == 0u);
    ar8030_burst_bend(v, 3, b);
    CHECK(b[FPVOS_BEND_SIZE] != 0u || b[FPVOS_BEND_SIZE + 1] != 0u);
    const uint32_t s3 = b[FPVOS_BEND_SIZE], ss3 = b[FPVOS_BEND_SIZE + 1];
    ar8030_burst_bend(v, 4, b);
    CHECK(b[FPVOS_BEND_SIZE + 2] != 0u || b[FPVOS_BEND_SIZE + 3] != 0u);
    CHECK(b[FPVOS_BEND_SIZE] == s3 && b[FPVOS_BEND_SIZE + 1] == ss3);

    memset(b, 0, sizeof b);
    b[FPVOS_BEND_HOW] = FPVOS_BEND_ON;
    b[FPVOS_BEND_UP] = 2;
    b[FPVOS_BEND_UP_SUMS] = 1;
<<<<<<< HEAD
    b[FPVOS_BEND_A] = bend_word(2048, 0);
    b[FPVOS_BEND_B] = bend_word(192, -128);
    b[FPVOS_BEND_LIMIT] = bend_word(1200, 1);
    const ar8030_ci16 before_on = v[100];
    ar8030_burst_bend(v, 5, b);
    CHECK(v[100].i != before_on.i || v[100].q != before_on.q);
    b[FPVOS_BEND_HOW] = 0;
    const ar8030_ci16 before_off = v[200];
    ar8030_burst_bend(v, 5, b);
    CHECK(v[200].i == before_off.i && v[200].q == before_off.q);
=======
    b[FPVOS_BEND_LIMIT] = (uint32_t)(1 << 16) | 0x7fffu;
    b[FPVOS_BEND_A] = 16384u;
    ar8030_ci16 was = v[100];
    ar8030_burst_bend(v, 5, b);
    CHECK(v[100].i != was.i || v[100].q != was.q);
    b[FPVOS_BEND_HOW] = 0;
    was = v[200];
    ar8030_burst_bend(v, 5, b);
    CHECK(v[200].i == was.i && v[200].q == was.q);
>>>>>>> origin/main
}

static void test_still_near_zero(void) {
    ar8030_ci16 x[FPVOS_BURST_TONES];
    int16_t power[FPVOS_BURST_TONES];
    for (int i = 0; i < FPVOS_BURST_TONES; i++) {
        x[i] = (ar8030_ci16){ (int16_t)(1000 + i), (int16_t)(-500 - i) };
        power[i] = 800;
    }
    const ar8030_ci16 before = x[50];
    ar8030_burst_still(FPVOS_BURST_TONES, 0, 0, power, 20000, x);
    CHECK(x[50].i == before.i && x[50].q == before.q);
}

static void test_symbol_eq_early(void) {
    ar8030_burst_tables t;
    ar8030_burst_state st;
    ar8030_ci16 row[AR8030_BURST_TONES];
    CHECK(ar8030_burst_tables_make(&t, 2) == 0);
    memset(&st, 0, sizeof st);
    for (int i = 0; i < t.tones; i++) row[i] = (ar8030_ci16){ (int16_t)i, (int16_t)-i };
    for (int k = 0; k < 3; k++) {
        const ar8030_ci16 snap = row[10];
        ar8030_burst_symbol_eq(&t, &st, k, row);
        CHECK(row[10].i == snap.i && row[10].q == snap.q);
    }
}

<<<<<<< HEAD
static void test_decode_head_fields(void) {
=======
static void test_decode_hopeless_and_rate_zero(void) {
>>>>>>> origin/main
    ar8030_burst_tables t;
    ar8030_burst_state st;
    uint32_t head[FPVOS_BURST_HEAD_WORDS];
    uint8_t packed[FPVOS_BURST_PAIRS * 7 * 64];
    CHECK(ar8030_burst_tables_make(&t, 4) == 0);

    memset(&st, 0, sizeof st);
    st.num[FPVOS_BURST_RATE] = 2; /* MCS 8 */
<<<<<<< HEAD
    const int pairs = (int)fpvos_burst_pairs(2u, 4u);
    memset(head, 0xaa, sizeof head);
    memset(packed, 0x55, sizeof packed);
    const int left = ar8030_burst_decode(&t, &st, 0, 0, head, packed);
    CHECK(left >= 0);
    CHECK(left <= 2 * pairs);
    CHECK(head[FPVOS_BURST_H_RATE] == 2u);
    CHECK(head[FPVOS_BURST_H_HALF] == 0u);
    CHECK(head[FPVOS_BURST_H_PAIRS] == (uint32_t)pairs);
    for (int p = 0; p < pairs; p++) CHECK(fpvos_burst_took(head[FPVOS_BURST_H_FAILS + p]) == 0u);
}

static void test_decode_without_rate(void) {
    ar8030_burst_tables t;
    ar8030_burst_state st;
    uint32_t head[FPVOS_BURST_HEAD_WORDS];
    uint8_t packed[FPVOS_BURST_PAIRS * 7 * 64];
    CHECK(ar8030_burst_tables_make(&t, 4) == 0);
=======
    soft_hopeless(&t, &st);

    const int pairs = (int)fpvos_burst_pairs(2u, 4u);
    memset(head, 0xaa, sizeof head);
    memset(packed, 0x55, sizeof packed);
    const int left = ar8030_burst_decode(&t, &st, 0, 99, head, packed);
    CHECK(left == 2 * pairs);
    CHECK(head[FPVOS_BURST_H_RATE] == 2u);
    CHECK(head[FPVOS_BURST_H_HALF] == 0u);
    CHECK(head[FPVOS_BURST_H_PAIRS] == (uint32_t)pairs);
    for (int p = 0; p < pairs; p++) {
        const uint32_t w = head[FPVOS_BURST_H_FAILS + p];
        CHECK(fpvos_burst_took(w) == 0u);
        CHECK(fpvos_burst_fails(w) != 0u);
    }

>>>>>>> origin/main
    memset(&st, 0, sizeof st);
    memset(head, 0, sizeof head);
    CHECK(ar8030_burst_decode(&t, &st, 1, 10, head, packed) == 0);
    CHECK(head[FPVOS_BURST_H_RATE] == 0u);
    CHECK(head[FPVOS_BURST_H_PAIRS] == 0u);
}
<<<<<<< HEAD
static void test_llr_sign_flips_with_soft_sign(void) {
    ar8030_burst_tables t;
    ar8030_burst_state st;
    int16_t pos[2][AR8030_LDPC_N], neg[2][AR8030_LDPC_N];
    CHECK(ar8030_burst_tables_make(&t, 1) == 0);
    memset(&st, 0, sizeof st);
    st.num[FPVOS_BURST_RATE] = 1;
    for (int s = 0; s < FPVOS_BURST_HALF; s++)
        for (int i = 0; i < t.tones; i++)
            for (int plane = 0; plane < 6; plane++) st.soft[plane][s][i] = 900;
    ar8030_burst_llr(&t, &st, 0, pos);
    for (int s = 0; s < FPVOS_BURST_HALF; s++)
        for (int i = 0; i < t.tones; i++)
            for (int plane = 0; plane < 6; plane++) st.soft[plane][s][i] = -900;
    ar8030_burst_llr(&t, &st, 0, neg);
    for (int w = 0; w < 2; w++)
        for (int i = 0; i < AR8030_LDPC_N; i++) CHECK(neg[w][i] == -pos[w][i]);
=======

static void test_llr_parity_sign(void) {
    ar8030_burst_tables t;
    ar8030_burst_state st;
    int16_t llr[2][AR8030_LDPC_N];
    CHECK(ar8030_burst_tables_make(&t, 1) == 0);
    memset(&st, 0, sizeof st);
    const int rate = rate_index(8);
    CHECK(rate == 2);
    st.num[FPVOS_BURST_RATE] = rate;
    memset(st.soft, 0, sizeof st.soft);
    for (int s = 0; s < FPVOS_BURST_HALF; s++)
        for (int i = 0; i < t.tones; i++) st.soft[0][s][i] = 5000;
    ar8030_burst_llr(&t, &st, 0, llr);
    const int checks = ar8030_ldpc_checks(code_of_rate(rate));
    const int data = AR8030_LDPC_N - checks;
    for (int w = 0; w < 2; w++) {
        for (int i = 0; i < data; i++) CHECK(llr[w][i] <= 0);
        for (int i = data; i < AR8030_LDPC_N; i++) CHECK(llr[w][i] >= 0);
    }
>>>>>>> origin/main
}

static void test_sym0_sure_boundary(void) {
    CHECK(FPVOS_SYM0_SURE(5, 6) == 1);
    CHECK(FPVOS_SYM0_SURE(4, 6) == 0);
    CHECK(FPVOS_SYM0_SURE(0, 0) == 0);
}

int main(void) {
<<<<<<< HEAD
    signal(SIGALRM, hang_fail);
    alarm(180);
=======
>>>>>>> origin/main
    test_tables_make_boundaries();
    test_burst_cell_invariants();
    test_sym0_row();
    test_bend_contract();
    test_still_near_zero();
    test_symbol_eq_early();
<<<<<<< HEAD
    test_decode_head_fields();
    test_decode_without_rate();
    test_llr_sign_flips_with_soft_sign();
=======
    test_decode_hopeless_and_rate_zero();
    test_llr_parity_sign();
>>>>>>> origin/main
    test_sym0_sure_boundary();
    printf("ar8030_burst_api_test: ok\n");
    return 0;
}