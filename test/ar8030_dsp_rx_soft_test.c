/*
 * The DSP's soft values and code words in C (slot_soft, slot_words, soft_words) on silence, on the largest values there are and on noise.
 * What they make of a burst is in ar8030_dsp_rx_test.c; here nothing may overflow (this runs under UBSan) or leave its place.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_dsp_rx.h"
#include "ar8030_dsp_rx_harness.h"

#include <string.h>

enum { N = AR8030_TONES_5M, L = AR8030_LDPC_N, S = AR8030_HALF_SYMS };
static uint32_t g_tab[FPVOS_TAB_WORDS], g_maps[FPVOS_MAPS_WORDS];

/* The table as the host makes it: every rate's places, the header's marks, two symbols 0 */
static void tables(void) {
    static const struct { int mcs, rate, bits; } k[FPVOS_WORDS_RATES] = { /* in the order of FPVOS_MAPS_WORDS */
        { 3, AR8030_LDPC_R12, 2 }, { 5, AR8030_LDPC_R34, 2 }, { 6, AR8030_LDPC_R12, 4 }, { 8, AR8030_LDPC_R34, 4 },
        { 10, AR8030_LDPC_R23, 6 }, { 0, AR8030_LDPC_R12, 1 }, { -1, AR8030_LDPC_R12, 1 } };
    static ar8030_words_tab w;
    int8_t sign[N];
    int at = 0;
    ar8030_slot_table(0, g_tab);
    for (int r = 0; r < FPVOS_WORDS_RATES; r++) {
        ar8030_ldpc_map m;
        EXPECT_EQ(ar8030_ldpc_map_make(&m, k[r].mcs), 0);
        EXPECT_EQ(ar8030_words_table(&w, m.map, m.words, k[r].rate, k[r].bits), 0);
        const int have = w.pairs + w.twice;
        memcpy(&g_maps[at * AR8030_PAIR_IDX], w.idx, (size_t)have * AR8030_PAIR_IDX * sizeof *g_maps);
        at += have;
        ar8030_ldpc_map_free(&m);
    }
    EXPECT_EQ(at * AR8030_PAIR_IDX, FPVOS_MAPS_WORDS);
    g_tab[FPVOS_TAB_MAPS] = 1u;
    for (int m = 0; m < FPVOS_MARKS; m++)
        g_tab[FPVOS_TAB_MARKS + m] = ar8030_rate_marks[m].at * 4u | (uint32_t)(~ar8030_rate_marks[m].positive & 31) << 16;
    for (int i = 0; i < 2; i++) {
        for (int t = 0; t < N; t++) sign[t] = (int8_t)(t % 2 ? (ar8030_harness_random() >> 31 ? 1 : -1) : 0);
        ar8030_sym0_words(sign, &g_tab[FPVOS_TAB_SYM0 + i * N]);
    }
}

/* What a half burst's head may hold (include/fpvos_bins_sched.h) */
static void check_head(const uint8_t *out, int half) {
    static const uint32_t k_pairs[8] = { 0, 2, 2, 4, 4, 6, 1, 1 }, k_checks[8] = { 0, 1152, 576, 1152, 576, 768, 1152, 1152 };
    uint32_t w[FPVOS_WORDS_HEAD / 4], took = 0u;
    memcpy(w, out + FPVOS_WORDS_AT, sizeof w);
    EXPECT(w[0] >= 1u && w[0] <= FPVOS_WORDS_RATES && w[1] == (uint32_t)half);
    if (w[0] < 1u || w[0] > FPVOS_WORDS_RATES) return;
    EXPECT_EQ(w[2], k_pairs[w[0]]);
    for (uint32_t p = 0u; p < FPVOS_WORDS_PAIRS; p++) {
        const uint32_t f = w[FPVOS_WORDS_FAILS + p], n = w[FPVOS_WORDS_TOOK + p];
        EXPECT((f & 0xffffu) <= k_checks[w[0]] && f >> 16 <= k_checks[w[0]]);
        if (p >= w[2]) EXPECT(!f && !n);
        took += n;
    }
    EXPECT(took <= (w[0] == 5u ? FPVOS_WORDS_PASSES6 : FPVOS_WORDS_PASSES));
}

static void test_silent(void) {
    static ar8030_soft_state st;
    static ar8030_ci16 bins[11 * 512];
    static uint8_t out[FPVOS_WORDS_END];
    int32_t num[FPVOS_NUM_BYTES / 4];
    memset(&st, 0, sizeof st);
    for (int k = 0, count = 5; k < 27; k += count, count = 11) {
        memset(out, 0xff, sizeof out);          /* the block before's */
        ar8030_slot_soft(&st, g_tab, g_maps, bins, k, count, 0, out);
        memcpy(num, out, sizeof num);
        for (int i = 0; i < FPVOS_NUM_UP; i++) EXPECT_EQ(num[i], 0);
        EXPECT_EQ(num[FPVOS_NUM_UP], 6);        /* as far up as it goes */
        for (int i = FPVOS_NUM_HEAD; i < FPVOS_NUM_SIGNS; i++) EXPECT_EQ(num[i], 0);
        if (k == 0) for (int i = FPVOS_WORDS_AT; i < FPVOS_WORDS_END; i++) EXPECT_EQ(out[i], 0); /* no half burst ends here: no head */
        else check_head(out, k > 5);
    }
    for (int s = 0; s < S; s++) for (int t = 0; t < N; t++) EXPECT(!st.kept[s][t].i && !st.kept[s][t].q);
}

/* Without the code words' tables, or a header, the job stops at the soft values */
static void test_no_words(void) {
    static ar8030_soft_state st;
    static uint8_t out[FPVOS_WORDS_END], was[FPVOS_WORDS_END];
    memset(out, 0x5a, sizeof out);
    memset(was, 0x5a, sizeof was);
    memset(&st, 0, sizeof st);
    st.rate = 1;
    g_tab[FPVOS_TAB_MAPS] = 0u;
    ar8030_slot_words(&st, g_tab, g_maps, 14, out);
    g_tab[FPVOS_TAB_MAPS] = 1u;
    ar8030_slot_words(&st, g_tab, g_maps, 13, out);  /* a symbol too early */
    ar8030_slot_words(&st, g_tab, g_maps, 25, out);
    st.rate = 0;
    ar8030_slot_words(&st, g_tab, g_maps, 14, out);
    EXPECT(memcmp(out, was, sizeof out) == 0);
    st.rate = 1;
    ar8030_slot_words(&st, g_tab, g_maps, 14, out);
    EXPECT(memcmp(out, was, FPVOS_WORDS_AT) == 0 && memcmp(out + FPVOS_WORDS_AT, was, FPVOS_WORDS_HEAD) != 0);
}

/* Bursts of noise at any size, the header fainter or louder than the rest, up to the ends of 16 bits */
static void test_noise(void) {
    static const int k_size[] = { 1, 90, 3000, 32767 };
    static ar8030_soft_state st;
    static ar8030_ci16 bins[11 * 512];
    static uint8_t out[FPVOS_WORDS_END + 16];
    for (int turn = 0; turn < 32; turn++) {
        const int first = k_size[turn % 4], later = k_size[turn / 4 % 4], ends = turn >= 16;
        memset(out + FPVOS_WORDS_END, 0x5a, 16);
        for (int k = 0, count = 5; k < 27; k += count, count = 11) {
            for (int n = 0; n < count * 512; n++) {
                const int size = k + n / 512 < 1 ? first : later;
                const uint32_t a = ar8030_harness_random(), b = ar8030_harness_random();
                bins[n].i = (int16_t)(ends ? (a >> 31 ? -size - 1 : size) : (int)(a % (2u * (uint32_t)size + 2u)) - size - 1);
                bins[n].q = (int16_t)(ends ? (b >> 31 ? -size - 1 : size) : (int)(b % (2u * (uint32_t)size + 2u)) - size - 1);
            }
            ar8030_slot_soft(&st, g_tab, g_maps, bins, k, count, (int)(ar8030_harness_random() % 35u), out);
            int32_t num[FPVOS_NUM_BYTES / 4];
            memcpy(num, out, sizeof num);
            EXPECT(num[FPVOS_NUM_UP] >= -2 && num[FPVOS_NUM_UP] <= 6);
            if (k == 0) EXPECT(num[FPVOS_NUM_SIGNS] == 0 || num[FPVOS_NUM_SIGNS] == 1);
            if (k) check_head(out, k > 5);
            for (int i = 0; i < 16; i++) EXPECT_EQ(out[FPVOS_WORDS_END + i], 0x5a);
        }
    }
}

/* Every value at the lower end of 16 bits, channel and pilots too: |-32768 - 32768 j|^2 is 2^31. No soft value is over the limit. */
static void test_soft_words_ends(void) {
    static ar8030_words_tab w;
    static ar8030_ci16 z[S][N], h[N];
    static int16_t llr[2 * AR8030_PAIRS_MAX][L];
    static const struct { int mcs, rate, bits; } k[] = { { 0, AR8030_LDPC_R12, 1 }, { 3, AR8030_LDPC_R12, 2 }, { 8, AR8030_LDPC_R34, 4 },
                                                       { 10, AR8030_LDPC_R23, 6 } };
    ar8030_ci16 by[S];
    int twice[S];
    for (unsigned r = 0; r < sizeof k / sizeof k[0]; r++) {
        ar8030_ldpc_map m;
        EXPECT_EQ(ar8030_ldpc_map_make(&m, k[r].mcs), 0);
        EXPECT_EQ(ar8030_words_table(&w, m.map, m.words, k[r].rate, k[r].bits), 0);
        for (int kind = 0; kind < 4; kind++) {
            for (int t = 0; t < N; t++) h[t].i = h[t].q = (int16_t)(kind & 1 ? -32768 : 0);
            for (int s = 0; s < S; s++) {
                by[s].i = by[s].q = (int16_t)(kind & 2 ? -32768 : 0);
                twice[s] = 0;
                for (int t = 0; t < N; t++) z[s][t] = (ar8030_ci16){ -32768, (t + s) & 1 ? 32767 : -32768 };
            }
            memset(llr, 0x5a, sizeof llr);
            for (int half = 0; half < 2; half++) {
                ar8030_soft_words(&w, half, (const ar8030_ci16 (*)[N])z, by, twice, h, llr);
                int most = 0;
                for (int v = 0; v < m.words; v++) for (int i = 0; i < L; i++) most = abs(llr[v][i]) > most ? abs(llr[v][i]) : most;
                EXPECT(most <= AR8030_SOFT_LIMIT);
                if (!(kind & 2)) EXPECT_EQ(most, 0); /* no pilots, so no scale: nothing is known */
                else if (!(kind & 1)) EXPECT(most > 0);
            }
        }
        ar8030_ldpc_map_free(&m);
    }
}

int main(void) {
    tables();
    test_silent();
    test_no_words();
    test_noise();
    test_soft_words_ends();
    return ar8030_harness_exit();
}
