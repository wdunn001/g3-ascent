/*
 * ar8030_burst_symbol_eq_test.c — symbol_eq loud-jump gate/scale rules.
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

static int32_t mag16(ar8030_ci16 z) { return abs(z.i) + abs(z.q); }

static void test_symbol_eq_loud_gate_and_scaling(void) {
    static ar8030_burst_tables t;
    static ar8030_ci16 x[LEN][2], row[AR8030_BURST_TONES], src[AR8030_BURST_TONES], buf[AR8030_BURST_TONES];
    static uint8_t sent[2 * WORDS][L];
    static ar8030_burst_state seeded, st;
    const int32_t w[2][2] = { { 16384, 0 }, { 0, 0 } };
    uint32_t turns[FPVOS_BURST_TURN_WORDS];
    ar8030_ci16 dc[2];
    int sym0, k = 10, pilot;
    int16_t soft_mid[2][AR8030_BURST_TONES], soft_plateau[2][AR8030_BURST_TONES];
    ar8030_ci16 row_mid[AR8030_BURST_TONES], row_plateau[AR8030_BURST_TONES];
    int32_t m_doubt, m_plateau;
    uint32_t size;
    const int slot = (k - 3) % FPVOS_BURST_HALF;

    CHECK(ar8030_burst_tables_make(&t, 2) == 0);
    sym0 = LEAD + 8 + t.fft / 32;
    CHECK(burst_test_make(&t, 6, 0, 28.0, 0.0, 300.0, 41u, x, sent) > LEAD);
    burst_test_turns(0.0, 300.0, w, t.symbol, turns, dc);
    memset(&seeded, 0, sizeof seeded);
    for (int ki = 0; ki < 3; ki++) {
        ar8030_burst_row(&t, turns, dc, (const ar8030_ci16 (*)[2])x + sym0 + ki * t.symbol, row);
        ar8030_burst_symbol(&t, &seeded, turns, ki, row);
    }
    CHECK(seeded.num[FPVOS_BURST_DUE] > 0);
    CHECK(seeded.num[FPVOS_BURST_RATE] > 0);
    for (int i = 0; i < t.tones; i++) CHECK(seeded.power[i] > 0);
    /* Keep gate-on deterministic: this test targets the previous-size rule and shared scaling rule. */
    seeded.num[FPVOS_BURST_DUE] = 1;
    /* Keep scaled below the renormalization loop so the doubt path's shift change is observable. */
    seeded.num[FPVOS_BURST_SHIFT] = 0;
    loud_eq_row(&t, k, 2, src);
    pilot = t.pilots[k - 3][0];

    memcpy(buf, src, sizeof buf);
    memcpy(&st, &seeded, sizeof st);
    st.was = 0u;
    ar8030_burst_symbol_eq(&t, &st, k, buf);
    size = st.was;
    CHECK(size > 0u);

    /* 1x..2x rise must not be doubted: results match plateau exactly. */
    memcpy(buf, src, sizeof buf);
    memcpy(&st, &seeded, sizeof st);
    st.was = size * 3u / 4u;
    ar8030_burst_symbol_eq(&t, &st, k, buf);
    memcpy(row_mid, buf, sizeof row_mid);
    memcpy(soft_mid[0], st.soft[0][slot], sizeof soft_mid[0]);
    memcpy(soft_mid[1], st.soft[1][slot], sizeof soft_mid[1]);

    memcpy(buf, src, sizeof buf);
    memcpy(&st, &seeded, sizeof st);
    st.was = size;
    ar8030_burst_symbol_eq(&t, &st, k, buf);
    memcpy(row_plateau, buf, sizeof row_plateau);
    memcpy(soft_plateau[0], st.soft[0][slot], sizeof soft_plateau[0]);
    memcpy(soft_plateau[1], st.soft[1][slot], sizeof soft_plateau[1]);
    for (int i = 0; i < t.tones; i++) {
        CHECK(row_mid[i].i == row_plateau[i].i && row_mid[i].q == row_plateau[i].q);
        CHECK(soft_mid[0][i] == soft_plateau[0][i] && soft_mid[1][i] == soft_plateau[1][i]);
    }

    /* A doubted symbol is scaled with its borders/limit, so transformed samples are reduced too. */
    memcpy(buf, src, sizeof buf);
    memcpy(&st, &seeded, sizeof st);
    st.was = 0u;
    ar8030_burst_symbol_eq(&t, &st, k, buf);
    CHECK(soft_energy(&st, k) > 0);
    m_doubt = mag16(buf[pilot]);

    memcpy(buf, src, sizeof buf);
    memcpy(&st, &seeded, sizeof st);
    st.was = size;
    ar8030_burst_symbol_eq(&t, &st, k, buf);
    CHECK(soft_energy(&st, k) > 0);
    m_plateau = mag16(buf[pilot]);

    CHECK(m_doubt < m_plateau);
}

int main(void) {
    signal(SIGALRM, hang_fail);
    alarm(180);
    test_symbol_eq_loud_gate_and_scaling();
    printf("ar8030_burst_symbol_eq_test: ok\n");
    return 0;
}
