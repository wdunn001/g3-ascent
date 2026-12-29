/*
 * ar8030_burst_symbol_eq_test.c — which louder symbols count for an eighth (docs/status.md, "A signal that gets louder within a
 * burst"): with one weight an antenna each one of twice the power it should have, with the combining tone by tone only the one
 * the jump happens in.
 *
 * The rows are made by hand, so that every number can be worked out on paper. m = 2, 48 pilots, all of them +-PILOT and real:
 *   sum / 16 m    = 48 * 5334 / 32 = 8001, its square SIZE = 64016001, half of that 32008000
 *   DUE           = 4000: such a symbol has 4 times the power it should have
 *   SHIFT         = -1: what the header makes of that DUE: 1.5 * DUE^2 / 2^10 = 23437 is in 2^14 .. 2^15
 *   weight        = SIZE / 2^10 = 62515, more than 15 bits: halved once. In doubt: / 8 = 7814, which fits. So a quarter of the other.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_burst.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void hang_fail(int sig) {
    (void)sig;
    _exit(124);
}

#define CHECK(c)                                                                                   \
    do {                                                                                           \
        if (!(c)) {                                                                                \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #c);                   \
            abort();                                                                               \
        }                                                                                          \
    } while (0)

enum { PILOT = 5334, POINT = 1333, SUM = 48 * PILOT, SIZE = 8001 * 8001, DUE = 4000, POWER = 170 };

static ar8030_burst_tables g_tab;
static ar8030_burst_state  g_st;

/* The header's part of the state, as if it had been heard */
static void state(int due, uint32_t was) {
    memset(&g_st, 0, sizeof g_st);
    g_st.num[FPVOS_BURST_RATE] = 1; /* MCS 6 */
    g_st.num[FPVOS_BURST_DUE] = due;
    g_st.num[FPVOS_BURST_SHIFT] = -1;
    g_st.num[FPVOS_BURST_LESS] = 32767;
    for (int i = 0; i < g_tab.tones; i++) {
        g_st.power[i] = POWER;
        g_st.h[i] = (ar8030_ci16){ 16384, 0 }; /* a half: ar8030_burst_symbol() only */
    }
    g_st.was = was;
}

static void make_row(int k, int pilot, int point, ar8030_ci16 *row) {
    const int d = k - 3;
    for (int i = 0; i < g_tab.tones; i++) row[i] = (ar8030_ci16){ (int16_t)(i % 3 ? point : -point), (int16_t)(i % 5 ? point : -point) };
    for (int j = 0; j < 2 * FPVOS_BURST_PILOTS; j++) row[g_tab.pilots[d][j]] = (ar8030_ci16){ (int16_t)(g_tab.signs[d][j] * pilot), 0 };
}

/* The first pilot's size after symbol k: 325 with the full weight, 81 in doubt (rounded down, so one more if it is negative) */
static int pilot_after(int k, const ar8030_ci16 *row) { return abs(row[g_tab.pilots[k - 3][0]].i); }
static int in_doubt(int k, const ar8030_ci16 *row) {
    const int size = pilot_after(k, row);
    CHECK(size == 325 || size == 326 || size == 81 || size == 82);
    return size < 100;
}

static int doubted(int k, int due, uint32_t was) {
    ar8030_ci16 row[AR8030_BURST_TONES];
    state(due, was);
    make_row(k, PILOT, POINT, row);
    ar8030_burst_symbol_eq(&g_tab, &g_st, k, row);
    CHECK(g_st.was == (uint32_t)SIZE);
    return in_doubt(k, row);
}

/* The numbers of a symbol: the pilots' sum, that as used (doubled once to be over 13 bits), how often it was doubled */
static void test_sums(void) {
    for (int k = 3; k < 27; k++) {
        const int32_t *of = g_st.num + FPVOS_BURST_SUMS + 4 * (k - 3);
        (void)doubted(k, DUE, 0u);
        CHECK(of[0] == SUM && of[1] == 0 && of[2] == 2 * 8001 && of[3] == 1);
        for (int i = FPVOS_BURST_SUMS; i < FPVOS_BURST_NUM_WORDS; i++) /* no other symbol's */
            if (i / 4 != (FPVOS_BURST_SUMS + 4 * (k - 3)) / 4) CHECK(g_st.num[i] == 0);
    }
}

/* Twice the power it should have, and twice the one before, both to the unit */
static void test_gate(void) {
    CHECK(doubted(10, DUE, 0u));
    CHECK(doubted(10, DUE, SIZE / 2));
    CHECK(!doubted(10, DUE, SIZE / 2 + 1));
    CHECK(!doubted(10, DUE, SIZE));
    CHECK(!doubted(10, DUE, UINT32_MAX));
    CHECK(doubted(10, 5657, 0u));  /* 5657^2 = 32001649 <= 32008000 */
    CHECK(!doubted(10, 5658, 0u)); /* 5658^2 = 32012964 */
    CHECK(doubted(3, DUE, UINT32_MAX));  /* before a burst's first there is none: what is there is the last burst's */
    CHECK(!doubted(4, DUE, SIZE));
    CHECK(!doubted(15, DUE, SIZE)); /* the second half's first has one before it */
    CHECK(!doubted(26, DUE, SIZE));
}

/* In doubt everything is a quarter here, the points, the borders and the soft values: which side of a border a point is on stays */
static void test_scaled_alike(void) {
    static int16_t soft[6][AR8030_BURST_TONES];
    ar8030_ci16 full[AR8030_BURST_TONES], less[AR8030_BURST_TONES];
    const int k = 10, s = k - 3;
    int64_t all = 0, some = 0;
    make_row(k, PILOT, POINT, full);
    memcpy(less, full, sizeof less);
    state(DUE, SIZE);
    ar8030_burst_symbol_eq(&g_tab, &g_st, k, full);
    for (int p = 0; p < 6; p++) memcpy(soft[p], g_st.soft[p][s], sizeof soft[p]);
    state(DUE, 0u);
    ar8030_burst_symbol_eq(&g_tab, &g_st, k, less);
    CHECK(!in_doubt(k, full) && in_doubt(k, less));
    for (int i = 0; i < g_tab.tones; i++) {
        CHECK(abs(4 * less[i].i - full[i].i) <= 4 && abs(4 * less[i].q - full[i].q) <= 4);
        for (int a = 0; a < 2; a++) {
            const int now = g_st.soft[a][s][i], was = soft[a][i];
            CHECK((now > 0) == (was > 0) && (now < 0) == (was < 0));
            CHECK((g_st.soft[2 + a][s][i] > 0) == (soft[2 + a][i] > 0));
            all += abs(was), some += abs(now);
        }
    }
    for (int j = 0; j < 2 * FPVOS_BURST_PILOTS; j++) CHECK(soft[2][g_tab.pilots[s][j]] > 0); /* these are over it, the others not */
    CHECK(some > 0 && 3 * some < all && 5 * some > all);
}

/* Quiet, then louder and so to the end: one symbol in doubt, or with one weight an antenna all of them */
static void test_jump(void) {
    static const uint32_t turns[FPVOS_BURST_TURN_WORDS]; /* a data symbol does not need them */
    ar8030_ci16 row[AR8030_BURST_TONES];
    state(DUE, 0u);
    for (int k = 3; k < 27; k++) {
        const int loud = k >= 10;
        make_row(k, loud ? PILOT : PILOT / 2, loud ? POINT : POINT / 2, row);
        ar8030_burst_symbol_eq(&g_tab, &g_st, k, row);
        if (loud) CHECK(in_doubt(k, row) == (k == 10));
        else CHECK(pilot_after(k, row) > 100);
    }
    state(DUE, 0u);
    for (int k = 3; k < 27; k++) {
        const int loud = k >= 10;
        make_row(k, loud ? 2 * PILOT : PILOT, loud ? 2 * POINT : POINT, row); /* the channel halves them */
        ar8030_burst_symbol(&g_tab, &g_st, turns, k, row);
        if (loud) CHECK(in_doubt(k, row));
        else CHECK(pilot_after(k, row) > 100);
    }
}

/* A symbol that is not there says nothing, and the next one of the usual size is taken as if nothing had been */
static void test_lost_and_back(void) {
    static int16_t soft[6][AR8030_BURST_TONES];
    ar8030_ci16 row[AR8030_BURST_TONES], kept[AR8030_BURST_TONES];
    state(DUE, 0u);
    make_row(12, PILOT / 2, POINT / 2, kept);
    g_st.was = 4000u * 4000u;
    ar8030_burst_symbol_eq(&g_tab, &g_st, 12, kept);
    for (int p = 0; p < 6; p++) memcpy(soft[p], g_st.soft[p][9], sizeof soft[p]);

    state(DUE, 0u);
    g_st.was = 4000u * 4000u;
    memset(g_st.soft, 0x55, sizeof g_st.soft);
    memset(row, 0, sizeof row);
    ar8030_burst_symbol_eq(&g_tab, &g_st, 11, row);
    CHECK(g_st.was == 0u);
    for (int p = 0; p < 6; p++) for (int i = 0; i < g_tab.tones; i++) CHECK(g_st.soft[p][8][i] == 0);
    make_row(12, PILOT / 2, POINT / 2, row);
    ar8030_burst_symbol_eq(&g_tab, &g_st, 12, row);
    for (int i = 0; i < g_tab.tones; i++) {
        CHECK(row[i].i == kept[i].i && row[i].q == kept[i].q);
        for (int p = 0; p < 6; p++) CHECK(g_st.soft[p][9][i] == soft[p][i]);
    }
}

/* The header symbols are not its business: nothing changes */
static void test_header_symbols(void) {
    static ar8030_burst_state before;
    ar8030_ci16 row[AR8030_BURST_TONES], same[AR8030_BURST_TONES];
    make_row(3, PILOT, POINT, row);
    memcpy(same, row, sizeof same);
    state(DUE, 1234u);
    memcpy(&before, &g_st, sizeof before);
    for (int k = 0; k < 3; k++) ar8030_burst_symbol_eq(&g_tab, &g_st, k, row);
    CHECK(memcmp(&before, &g_st, sizeof before) == 0);
    for (int i = 0; i < g_tab.tones; i++) CHECK(row[i].i == same[i].i && row[i].q == same[i].q);
}

int main(void) {
    signal(SIGALRM, hang_fail);
    alarm(180);
    CHECK(ar8030_burst_tables_make(&g_tab, 2) == 0);
    test_sums();
    test_gate();
    test_scaled_alike();
    test_jump();
    test_lost_and_back();
    test_header_symbols();
    printf("ar8030_burst_symbol_eq_test: ok\n");
    return 0;
}
