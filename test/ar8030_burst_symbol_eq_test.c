/*
 * ar8030_burst_symbol_eq_test.c — symbol_eq loud-jump: st->was so only the first step is doubted.
 *
 * symbol_eq expects per-tone MRC-combined rows (ar8030_burst.h); synthesize coherent pilots here
 * rather than feeding pre-channel FFT rows from burst_test_row().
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

int  burst_test_make(const ar8030_burst_tables *t, int mcs, int which, double snr_db, double carrier, double loud, uint32_t seed,
                    ar8030_ci16 (*x)[2], uint8_t (*sent)[L]);
void burst_test_turns(double carrier, double loud, const int32_t w[2][2], int symbol, uint32_t *turns, ar8030_ci16 dc[2]);

static int32_t soft_energy(const ar8030_burst_state *st, int k) {
    const int s = (k - 3) % FPVOS_BURST_HALF;
    int32_t e = 0;
    for (int p = 0; p < 2; p++)
        for (int i = 0; i < AR8030_BURST_TONES; i++) e += abs(st->soft[p][s][i]);
    return e;
}

/* Build a combined row with a strong, signed pilot sum (already equalized). */
static void loud_eq_row(const ar8030_burst_tables *t, int k, int scale, ar8030_ci16 *row) {
    const int d = k - 3, np = t->m * FPVOS_BURST_PILOTS;
    for (int i = 0; i < t->tones; i++) row[i] = (ar8030_ci16){ (int16_t)(64 * scale), (int16_t)(32 * scale) };
    for (int j = 0; j < np; j++) {
        const int at = t->pilots[d][j], sgn = t->signs[d][j];
        row[at] = (ar8030_ci16){ (int16_t)(sgn * 5000 * scale), (int16_t)(sgn * 3800 * scale) };
    }
}

static void test_plateau_was_rule_on_symbol_eq_path(void) {
    static ar8030_burst_tables t;
    static ar8030_ci16 x[LEN][2], row[AR8030_BURST_TONES], quiet_src[AR8030_BURST_TONES], loud_src[AR8030_BURST_TONES], buf[AR8030_BURST_TONES];
    static uint8_t sent[2 * WORDS][L];
    static ar8030_burst_state st;
    const int32_t w[2][2] = { { 16384, 0 }, { 0, 0 } };
    uint32_t turns[FPVOS_BURST_TURN_WORDS];
    ar8030_ci16 dc[2];
    int sym0, k = 10;
    int32_t e_quiet, e_first_loud, e_plateau;
    uint32_t was_quiet, was_loud;

    CHECK(ar8030_burst_tables_make(&t, 2) == 0);
    sym0 = LEAD + 8 + t.fft / 32;
    CHECK(burst_test_make(&t, 6, 0, 28.0, 0.0, 300.0, 41u, x, sent) > LEAD);
    burst_test_turns(0.0, 300.0, w, t.symbol, turns, dc);
    memset(&st, 0, sizeof st);
    for (int ki = 0; ki < 3; ki++) {
        ar8030_burst_row(&t, turns, dc, (const ar8030_ci16 (*)[2])x + sym0 + ki * t.symbol, row);
        ar8030_burst_symbol(&t, &st, turns, ki, row);
    }
    CHECK(st.num[FPVOS_BURST_DUE] > 0);
    CHECK(st.num[FPVOS_BURST_RATE] > 0);
    for (int i = 0; i < t.tones; i++) CHECK(st.power[i] > 0);

    /* Quiet row must stay below 2*DUE^2; loud row must clear DUE^2 after the /2 in the gate (scale 2 was not enough). */
    loud_eq_row(&t, k, 1, quiet_src);
    loud_eq_row(&t, k, 4, loud_src);

    memcpy(buf, quiet_src, sizeof buf);
    memset(&st.soft[0][0][0], 0, sizeof st.soft);
    st.was = 0u;
    ar8030_burst_symbol_eq(&t, &st, k, buf);
    e_quiet = soft_energy(&st, k);
    was_quiet = st.was;
    CHECK(was_quiet > 0u);
    CHECK(e_quiet > 0);

    memcpy(buf, loud_src, sizeof buf);
    memset(&st.soft[0][0][0], 0, sizeof st.soft);
    st.was = was_quiet;
    ar8030_burst_symbol_eq(&t, &st, k, buf);
    e_first_loud = soft_energy(&st, k);
    was_loud = st.was;
    CHECK(was_loud > was_quiet);
    CHECK(e_first_loud > 0);

    memcpy(buf, loud_src, sizeof buf);
    memset(&st.soft[0][0][0], 0, sizeof st.soft);
    st.was = was_loud;
    ar8030_burst_symbol_eq(&t, &st, k, buf);
    e_plateau = soft_energy(&st, k);
    CHECK(e_plateau > 0);
    /* First loud symbol after a smaller one is /8 gated; the same loud size again is not. */
    CHECK(e_plateau > e_first_loud);
}

int main(void) {
    signal(SIGALRM, hang_fail);
    alarm(180);
    test_plateau_was_rule_on_symbol_eq_path();
    printf("ar8030_burst_symbol_eq_test: ok\n");
    return 0;
}