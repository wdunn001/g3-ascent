/*
 * ar8030_burst_track_test.c — burst tracking, pilot follow, loss and reacquisition in ar8030_burst.c
 * (uses burst_test_* synthesis from ar8030_burst_test.c).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_burst.h"
#include "ar8030_rx_wide.h"
#include "fpvos_bend.h"

#include <assert.h>
#include <math.h>
<<<<<<< HEAD
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void hang_fail(int sig) {
    (void)sig;
    _exit(124);
}
=======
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

int  burst_test_make(const ar8030_burst_tables *t, int mcs, int which, double snr_db, double carrier, double loud, uint32_t seed,
                    ar8030_ci16 (*x)[2], uint8_t (*sent)[L]);
int  burst_test_make_n(const ar8030_burst_tables *t, int mcs, int which, double snr_db, double carrier, double loud, uint32_t seed,
                       ar8030_ci16 *const *x, int ants, int stride, uint8_t (*sent)[L]);
int  burst_test_moving(const ar8030_burst_tables *t, int mcs, double size, double snr_db, int gone, uint32_t seed, ar8030_ci16 (*x)[2],
                       uint8_t (*sent)[L]);
void burst_test_turns(double carrier, double loud, const int32_t w[2][2], int symbol, uint32_t *turns, ar8030_ci16 dc[2]);
<<<<<<< HEAD
void burst_test_bend(int mhz, double loud, double weight, int squashed, uint32_t *to);

extern double burst_test_louder;
extern int    burst_test_from;
=======
>>>>>>> origin/main

static ar8030_burst_tables g_tab;

static int rate_of(int mcs) {
    for (int r = 0; r < AR8030_RATES_WIDE; r++)
        if (ar8030_rates_wide[r] == mcs) return r + 1;
    return -1;
}

static ar8030_ldpc_rate code_of(int mcs) {
    return mcs == 10 ? AR8030_LDPC_R23 : mcs == 5 || mcs == 8 ? AR8030_LDPC_R34 : AR8030_LDPC_R12;
}

typedef struct {
    int follow;
    int near;
    int wipe_from; /* data symbol index 0..11 inclusive at k=3+index; -1 none */
    int wipe_count;
    int decode_halves;
} run_cfg;

static int run_burst(const run_cfg *cfg, int m, int mcs, double snr_db, double carrier, double loud, uint32_t seed,
                     ar8030_ci16 (*x)[2], uint8_t (*sent)[L], int wrong_half[2]) {
    static ar8030_ci16 row[AR8030_BURST_TONES];
    static ar8030_burst_state st;
    static uint8_t packed[PACKED];
    uint32_t turns[FPVOS_BURST_TURN_WORDS], head[FPVOS_BURST_HEAD_WORDS];
    const int32_t w[2][2] = { { 16384, 0 }, { (int32_t)(9000 * cos(0.9)), (int32_t)(-9000 * sin(0.9)) } };
    ar8030_ci16 dc[2];
    int wrong = 0;
    int halves[2] = { 0, 0 };

    if (g_tab.m != m) CHECK(ar8030_burst_tables_make(&g_tab, m) == 0);
    CHECK(burst_test_make(&g_tab, mcs, 0, snr_db, carrier, loud, seed, x, sent) > LEAD);
    if (cfg->wipe_from >= 0) {
        const int sym0 = LEAD + 8 + g_tab.fft / 32;
        for (int d = cfg->wipe_from; d < cfg->wipe_from + cfg->wipe_count && d < FPVOS_BURST_HALF; d++) {
            const int k = 3 + d;
            memset(x + sym0 + k * g_tab.symbol, 0, (size_t)g_tab.symbol * sizeof(*x));
        }
    }
    burst_test_turns(carrier / g_tab.fft, loud, w, g_tab.symbol, turns, dc);
    memset(&st, 0, sizeof st);
    st.follow = cfg->follow;
    st.near = cfg->near;
    for (int k = 0; k < 27; k++) {
        ar8030_burst_row(&g_tab, turns, dc, (const ar8030_ci16 (*)[2])x + LEAD + 8 + g_tab.fft / 32 + k * g_tab.symbol, row);
        ar8030_burst_symbol(&g_tab, &st, turns, k, row);
        if (!cfg->decode_halves) continue;
        if (k != 14 && k != 26) continue;
        const int half = k == 26;
        const int pairs = (int)fpvos_burst_pairs((uint32_t)rate_of(mcs), (uint32_t)m);
        const int this_wrong = ar8030_burst_decode(&g_tab, &st, half, 12 * pairs, head, packed);
        halves[half] = this_wrong;
        wrong += this_wrong;
<<<<<<< HEAD
        if (this_wrong != 0) continue;
=======
        if (wrong) continue;
>>>>>>> origin/main
        const int data = L - ar8030_ldpc_checks(code_of(mcs));
        uint8_t bits[WORDS * L];
        ar8030_words_bits(packed, code_of(mcs), pairs, bits);
        for (int v = 0; v < 2 * pairs; v++)
            CHECK(memcmp(bits + v * data, sent[half * 2 * pairs + v], (size_t)data) == 0);
    }
    if (wrong_half) {
        wrong_half[0] = halves[0];
        wrong_half[1] = halves[1];
    }
    return wrong;
}

static int run_moving(int m, int mcs, double echo, double snr_db, int gone, int follow) {
    static ar8030_ci16 x[LEN][2];
    static uint8_t sent[2 * WORDS][L];
    const int32_t w[2][2] = { { 16384, 0 }, { 0, 0 } };
    ar8030_ci16 dc[2];
    uint32_t turns[FPVOS_BURST_TURN_WORDS], head[FPVOS_BURST_HEAD_WORDS];
    static ar8030_ci16 row[AR8030_BURST_TONES];
    static ar8030_burst_state st;
    static uint8_t packed[PACKED];
    int wrong = 0;
    if (g_tab.m != m) CHECK(ar8030_burst_tables_make(&g_tab, m) == 0);
    CHECK(burst_test_moving(&g_tab, mcs, echo, snr_db, gone, 41u + (uint32_t)mcs, x, sent) > 0);
    burst_test_turns(0.0, 300.0, w, g_tab.symbol, turns, dc);
    memset(&st, 0, sizeof st);
    st.follow = follow;
<<<<<<< HEAD
    const int mcs_code = code_of(mcs);
    const int pairs = (int)fpvos_burst_pairs((uint32_t)rate_of(mcs), (uint32_t)m);
    const int data = L - ar8030_ldpc_checks(mcs_code);
=======
>>>>>>> origin/main
    for (int k = 0; k < 27; k++) {
        ar8030_burst_row(&g_tab, turns, dc, (const ar8030_ci16 (*)[2])x + LEAD + 8 + g_tab.fft / 32 + k * g_tab.symbol, row);
        ar8030_burst_symbol(&g_tab, &st, turns, k, row);
        if (k != 14 && k != 26) continue;
<<<<<<< HEAD
        const int half = k == 26;
        const int this_wrong = ar8030_burst_decode(&g_tab, &st, half, 24 * m, head, packed);
        wrong += this_wrong;
        if (this_wrong != 0) continue;
        uint8_t bits[WORDS * L];
        ar8030_words_bits(packed, mcs_code, pairs, bits);
        for (int v = 0; v < 2 * pairs; v++)
            CHECK(memcmp(bits + v * data, sent[half * 2 * pairs + v], (size_t)data) == 0);
    }
    return wrong;
}

/* Same path as test/ar8030_burst_test.c louder() and dsp/ceva/build_fpvos_burst.py cases 25–26 (LOUDER). */
static int run_louder_step(int m, int mcs, int which, double loud, double by, double at_sym, double snr_db, double share, int squashed,
                           int production_near, uint32_t seed, int wrong_half[2]) {
    static ar8030_ci16 x[LEN][2], row[AR8030_BURST_TONES];
    static uint8_t sent[2 * WORDS][L], packed[PACKED];
    static ar8030_burst_state st;
    uint32_t turns[FPVOS_BURST_TURN_WORDS], head[FPVOS_BURST_HEAD_WORDS], bend[FPVOS_BEND_WORDS];
    const int32_t w[2][2] = { { (int32_t)(16000 * (1.0 - share)), 0 },
                              { (int32_t)(16000 * share * 0.17), (int32_t)(-16000 * share * 0.985) } };
    ar8030_ci16 dc[2];
    int wrong = 0;
    int halves[2] = { 0, 0 };
    const double carrier = m >= 4 ? -22.6 : m >= 2 ? -44.4 : 0.0;
    if (g_tab.m != m) CHECK(ar8030_burst_tables_make(&g_tab, m) == 0);
    burst_test_louder = by;
    burst_test_from = LEAD + (int)((3.0 + at_sym) * g_tab.symbol);
    CHECK(burst_test_make(&g_tab, mcs, which, snr_db, carrier, loud, seed, x, sent) > 0);
    burst_test_louder = 1.0;
    burst_test_from = 0;
    burst_test_turns(carrier / g_tab.fft, loud, w, g_tab.symbol, turns, dc);
    if (m == 4) burst_test_bend(20, loud, 0.5, squashed, bend);
    memset(&st, 0, sizeof st);
    st.follow = m == 4;
    if (production_near && m == 4) st.near = (int)bend[FPVOS_BEND_NEAR];
    for (int k = 0; k < 27; k++) {
        const ar8030_ci16 (*from)[2] = (const ar8030_ci16 (*)[2])x + LEAD + 8 + g_tab.fft / 32 + k * g_tab.symbol;
        const ar8030_ci16 *const each[2] = { &from[0][0], &from[0][1] };
        ar8030_burst_row_bent(&g_tab, turns, dc, each, 2, 2, k, (m == 4 && squashed) ? bend : NULL, row);
        ar8030_burst_symbol(&g_tab, &st, turns, k, row);
        if (k != 14 && k != 26) continue;
        const int half = k == 26;
        const int pairs = (int)fpvos_burst_pairs((uint32_t)rate_of(mcs), (uint32_t)m);
        const int this_wrong = ar8030_burst_decode(&g_tab, &st, half, 24 * m, head, packed);
        halves[half] = this_wrong;
        wrong += this_wrong;
        if (this_wrong == 0) {
            const ar8030_ldpc_rate mcs_code = code_of(mcs);
            const int data = L - ar8030_ldpc_checks(mcs_code);
            uint8_t bits[WORDS * L];
            ar8030_words_bits(packed, mcs_code, pairs, bits);
            for (int v = 0; v < 2 * pairs; v++)
                CHECK(memcmp(bits + v * data, sent[half * 2 * pairs + v], (size_t)data) == 0);
        }
    }
    if (wrong_half) {
        wrong_half[0] = halves[0];
        wrong_half[1] = halves[1];
=======
        wrong += ar8030_burst_decode(&g_tab, &st, k == 26, 24 * m, head, packed);
>>>>>>> origin/main
    }
    return wrong;
}

static void test_follow_vs_fixed(void) {
    static const struct { int m, mcs; double echo, snr; int gone; int expect_loss_without_follow; } k[] = {
        { 1, 8, 0.45, 30.0, -9, 1 },
        { 2, 8, 0.45, 30.0, -9, 1 },
        { 4, 8, 0.40, 30.0, -9, 1 },
        { 4, 10, 0.35, 32.0, -9, 1 },
        { 4, 6, 0.0, 11.0, -9, 0 },
    };
    for (unsigned i = 0; i < sizeof k / sizeof k[0]; i++) {
        const int no = run_moving(k[i].m, k[i].mcs, k[i].echo, k[i].snr, k[i].gone, 0);
        const int yes = run_moving(k[i].m, k[i].mcs, k[i].echo, k[i].snr, k[i].gone, 1);
        printf("follow m=%d MCS=%d echo=%.2f: without %d wrong, with %d wrong\n", k[i].m, k[i].mcs, k[i].echo, no, yes);
        CHECK(yes == 0);
        if (k[i].expect_loss_without_follow) CHECK(no > 0);
    }
}

static void test_deep_fade_reacquire(void) {
    static ar8030_ci16 x[LEN][2];
    static uint8_t sent[2 * WORDS][L];
    run_cfg cfg = { .follow = 1, .near = 0, .wipe_from = -1, .wipe_count = 0, .decode_halves = 1 };
    static const int mcs_list[] = { 6, 8, 10 };
    for (int m = 2; m <= 4; m *= 2) {
        for (unsigned mi = 0; mi < sizeof mcs_list / sizeof mcs_list[0]; mi++) {
            const int mcs = mcs_list[mi];
            if (m == 2 && mcs == 10) continue;
            for (int gone = 4; gone <= 7; gone++) {
                const int wrong = run_moving(m, mcs, 0.0, 28.0, gone, 1);
                printf("fade slot m=%d MCS=%d symbol %d muted: %d words wrong\n", m, mcs, gone, wrong);
                CHECK(wrong == 0);
            }
            cfg.wipe_from = 5;
            cfg.wipe_count = 2;
            const double snr = 32.0, car = m >= 4 ? -22.0 : 1.2, loud = m >= 4 ? 500.0 : 400.0;
            const int wrong = run_burst(&cfg, m, mcs, snr, car, loud, 60u + (uint32_t)mcs, x, sent, NULL);
            const int words = 2 * (int)fpvos_burst_pairs((uint32_t)rate_of(mcs), (uint32_t)m);
            printf("wiped symbols %d-%d m=%d MCS=%d: %d words wrong\n", cfg.wipe_from, cfg.wipe_from + cfg.wipe_count - 1, m, mcs, wrong);
            if (mcs == 6) {
                CHECK(wrong == 0);
            } else {
                /* Two full-symbol erasures are beyond a guaranteed full decode at higher rates.
                 * Keep the check strict enough to catch catastrophic half-burst loss. */
                CHECK(wrong < words);
<<<<<<< HEAD
=======
                if (m == 2 && mcs == 8) CHECK(wrong > 0);
>>>>>>> origin/main
            }
        }
    }
}

static void test_second_half_after_early_loss(void) {
    static ar8030_ci16 x[LEN][2];
    static uint8_t sent[2 * WORDS][L];
    const run_cfg cfg = { .follow = 1, .near = 0, .wipe_from = 0, .wipe_count = 4, .decode_halves = 1 };
    CHECK(ar8030_burst_tables_make(&g_tab, 4) == 0);
    int halves[2] = { 0, 0 };
    const int wrong = run_burst(&cfg, 4, 8, 28.0, -22.0, 500.0, 77u, x, sent, halves);
    printf("early loss first half (sym 0-3) m=4 MCS=8: first=%d second=%d total=%d words wrong\n", halves[0], halves[1], wrong);
    CHECK(halves[0] > 0);
    CHECK(halves[1] == 0);
    CHECK(wrong == halves[0] + halves[1]);
}

<<<<<<< HEAD
static void test_loud_step_regression(void) {
    /* build_fpvos_burst.py CASES[25|26] + LOUDER{} and docs/status.md (2026-12-27): 2× mid-burst decodes clean; 3× still loses some words. */
    static const struct { int m, mcs, which, py_case; double loud, by, at, snr, share; int squashed; int expect_zero; } k[] = {
        { 4, 8, 0, 25, 200.0, 2.0, 9.5, 20.0, 0.4, 0, 1 },
        { 2, 6, 1, 26, 200.0, 3.0, 5.5, 14.0, 0.4, 0, 0 },
    };
    for (unsigned i = 0; i < sizeof k / sizeof k[0]; i++) {
        for (int prod = 0; prod <= (k[i].m == 4); prod++) {
            int halves[2] = { 0, 0 };
            const int words = 2 * (int)fpvos_burst_pairs((uint32_t)rate_of(k[i].mcs), (uint32_t)k[i].m);
            const int wrong = run_louder_step(k[i].m, k[i].mcs, k[i].which, k[i].loud, k[i].by, k[i].at, k[i].snr, k[i].share,
                                              k[i].squashed, prod, 5u + (uint32_t)k[i].py_case, halves);
            printf("loud step m=%d MCS=%d sym0=%d x%.0f at sym %.1f %.0f dB%s: first=%d second=%d total=%d words wrong\n", k[i].m,
                   k[i].mcs, k[i].which, k[i].by, k[i].at, k[i].snr, prod ? " (still)" : "", halves[0], halves[1], wrong);
            fflush(stdout);
            if (k[i].expect_zero) {
                CHECK(wrong == 0);
            } else {
                /* A 3x step may or may not decode fully depending on channel/noise realization, but must not wipe both halves. */
                CHECK(wrong < 2 * words);
                CHECK(halves[0] < words || halves[1] < words);
            }
        }
    }
}

static void test_pilot_sum_tracked_after_wipe(void) {
    static ar8030_ci16 x[LEN][2], row[AR8030_BURST_TONES];
    static uint8_t sent[2 * WORDS][L];
    static ar8030_burst_state st;
    uint32_t turns[FPVOS_BURST_TURN_WORDS];
    ar8030_ci16 dc[2];
    const int32_t w[2][2] = { { 20000, 0 }, { 12000, -4000 } };
    CHECK(ar8030_burst_tables_make(&g_tab, 4) == 0);
    CHECK(burst_test_make(&g_tab, 8, 0, 30.0, -0.4, 450.0, 88u, x, sent) > 0);
    memset(x + LEAD + 8 + g_tab.fft / 32 + 8 * g_tab.symbol, 0, (size_t)g_tab.symbol * sizeof(*x));
    burst_test_turns(-0.4 / g_tab.fft, 450.0, w, g_tab.symbol, turns, dc);
    memset(&st, 0, sizeof st);
    st.follow = 1;
    int32_t sum_before = 0, sum_wiped = 0, sum_after = 0;
    for (int k = 0; k < 27; k++) {
        ar8030_burst_row(&g_tab, turns, dc, (const ar8030_ci16 (*)[2])x + LEAD + 8 + g_tab.fft / 32 + k * g_tab.symbol, row);
        ar8030_burst_symbol(&g_tab, &st, turns, k, row);
        if (k == 7) sum_before = st.num[FPVOS_BURST_SUMS + 4 * 4 + 0] + st.num[FPVOS_BURST_SUMS + 4 * 4 + 1];
        if (k == 8) sum_wiped = st.num[FPVOS_BURST_SUMS + 4 * 5 + 0] + st.num[FPVOS_BURST_SUMS + 4 * 5 + 1];
        if (k == 9) sum_after = st.num[FPVOS_BURST_SUMS + 4 * 6 + 0] + st.num[FPVOS_BURST_SUMS + 4 * 6 + 1];
    }
    CHECK(sum_before != 0);
    CHECK(abs(sum_wiped) < abs(sum_before) / 16);
    CHECK(abs(sum_after) > abs(sum_before) / 8);
    CHECK(abs(sum_after) > 8 * abs(sum_wiped));
    printf("pilot sums around wiped symbol: before=%d wiped=%d after=%d\n", sum_before, sum_wiped, sum_after);
}

=======
>>>>>>> origin/main
static void test_follow_off_leaves_channel_stale(void) {
    static ar8030_ci16 x[LEN][2], row[AR8030_BURST_TONES], h_follow[AR8030_BURST_TONES], h_fixed[AR8030_BURST_TONES];
    static uint8_t sent[2 * WORDS][L];
    static ar8030_burst_state st;
    uint32_t turns[FPVOS_BURST_TURN_WORDS];
    ar8030_ci16 dc[2];
    const int32_t w[2][2] = { { 16384, 0 }, { 0, 0 } };
    int diff = 0;
    CHECK(ar8030_burst_tables_make(&g_tab, 2) == 0);
    CHECK(burst_test_moving(&g_tab, 8, 0.55, 30.0, -9, 99u, x, sent) > 0);
    burst_test_turns(0.0, 300.0, w, g_tab.symbol, turns, dc);
    for (int follow = 0; follow <= 1; follow++) {
        memset(&st, 0, sizeof st);
        st.follow = follow;
        for (int k = 0; k < 16; k++) {
            ar8030_burst_row(&g_tab, turns, dc, (const ar8030_ci16 (*)[2])x + LEAD + 8 + g_tab.fft / 32 + k * g_tab.symbol, row);
            ar8030_burst_symbol(&g_tab, &st, turns, k, row);
        }
        if (follow)
            memcpy(h_follow, st.h, sizeof h_follow);
        else
            memcpy(h_fixed, st.h, sizeof h_fixed);
    }
    for (int i = 0; i < g_tab.tones; i++) diff += h_follow[i].i != h_fixed[i].i || h_follow[i].q != h_fixed[i].q;
    printf("moving channel: follow changed %d / %d tones' h by k=15\n", diff, g_tab.tones);
    CHECK(diff > g_tab.tones / 4);
}

int main(void) {
<<<<<<< HEAD
    signal(SIGALRM, hang_fail);
    alarm(180);
    test_follow_vs_fixed();
    test_deep_fade_reacquire();
    test_second_half_after_early_loss();
    test_loud_step_regression();
    test_pilot_sum_tracked_after_wipe();
=======
    test_follow_vs_fixed();
    test_deep_fade_reacquire();
    test_second_half_after_early_loss();
>>>>>>> origin/main
    test_follow_off_leaves_channel_stale();
    printf("ar8030_burst_track_test: ok\n");
    return 0;
}