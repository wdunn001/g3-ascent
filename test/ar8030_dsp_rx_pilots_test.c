/*
 * Pilots: their places and signs, the channel, the drift and the demodulator that go by them; the header's rate marks.
 *
 * Expectations: include/ar8030_dsp_rx.h and docs/architecture.md ("Tones", "Bit order"). The signals are made here from those.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_dsp_rx.h"
#include "ar8030_dsp_rx_harness.h"

#include <math.h>
#include <string.h>

#define PI_D 3.14159265358979323846

enum { N = AR8030_TONES_5M, SYMS = AR8030_DL_DATA_SYMBOLS, P = AR8030_WIDE_PILOTS, D = AR8030_WIDE_DATA_TONES };
static uint16_t g_pilots[SYMS * P], g_data[SYMS * D];
static int8_t g_signs[SYMS * P];

static int carrier(int i) { return i < N / 2 ? i - N / 2 : i - N / 2 + 1; } /* -216 .. 216 without 0 */
static int index_of(int c) { return c == 0 || c < -216 || c > 216 ? -1 : c < 0 ? c + 216 : c + 215; }
static float coin(void) { return ar8030_harness_random() >> 31 ? 1.0f : -1.0f; }
static ar8030_cf turned(double re, double im, double a) {
    return (ar8030_cf){ (float)(re * cos(a) - im * sin(a)), (float)(re * sin(a) + im * cos(a)) };
}

static void test_tones(void) {
    for (int i = 0; i < N; i++) EXPECT_EQ(ar8030_tone_5m(i), carrier(i));
}

/* 24 pilots, 384 data tones and 24 empty ones a symbol; the pilots 18 apart, at the same places again six symbols later. The signs are taken
 * from x^11 + x^10 + x^3 + x^2 + 1, every other one: that is a sequence of the same polynomial. */
static void test_comb(void) {
    int ones = 0;
    for (int s = 0; s < SYMS; s++) {
        uint8_t seen[N] = { 0 };
        for (int j = 0; j < P; j++) {
            const int i = g_pilots[s * P + j];
            EXPECT(i < N && !seen[i]);
            seen[i] = 1u;
            EXPECT(g_signs[s * P + j] == 1 || g_signs[s * P + j] == -1);
            ones += g_signs[s * P + j] > 0;
            if (j) EXPECT_EQ(carrier(i) - carrier(g_pilots[s * P + j - 1]), 18);
            if (s >= 6) EXPECT_EQ(i, g_pilots[(s - 6) * P + j]);
            if (j >= 11) {
                const int8_t *b = &g_signs[s * P + j];
                EXPECT_EQ(b[0] > 0, (b[-2] > 0) ^ (b[-3] > 0) ^ (b[-10] > 0) ^ (b[-11] > 0));
            }
        }
        for (int j = 0; j < D; j++) {
            const int i = g_data[s * D + j];
            EXPECT(i < N && !seen[i]);
            EXPECT(!j || i > g_data[s * D + j - 1]);
            seen[i] = 1u;
        }
    }
    EXPECT(ones > SYMS * P * 2 / 5 && ones < SYMS * P * 3 / 5);
    /* each of the three is optional */
    static uint16_t again[SYMS * P];
    ar8030_gen_pilots_5m(NULL, NULL, NULL);
    ar8030_gen_pilots_5m(again, NULL, NULL);
    EXPECT(memcmp(again, g_pilots, sizeof again) == 0);
}

/* Two antennas, each with a channel that turns and tilts; the tones come `shift` carriers from their places */
static void test_equalize(int shift) {
    static ar8030_cf rx[2][N], sent[N], y[N];
    const ar8030_cf *ants[AR8030_MAX_ANT] = { rx[0], rx[1] };
    for (int s = 0; s < SYMS; s += 5) {
        for (int i = 0; i < N; i++) sent[i] = (ar8030_cf){ coin(), coin() };
        for (int j = 0; j < P; j++) {
            const int i = index_of(carrier(g_pilots[s * P + j]) + shift);
            if (i >= 0) sent[i] = (ar8030_cf){ g_signs[s * P + j], 0.0f };
        }
        for (int a = 0; a < 2; a++) for (int i = 0; i < N; i++) {
            const double size = a ? 0.3 : 4.0, at = (a ? 2.9 : -1.0) + (a ? 0.03 : -0.05) * carrier(i);
            rx[a][i] = turned(size * sent[i].re, size * sent[i].im, at);
        }
        ar8030_pilot_equalize_symbol_5m(ants, 2, &g_pilots[s * P], &g_signs[s * P], shift, y);
        for (int i = 0; i < N; i++) {
            if (abs(carrier(i)) > 190) continue;  /* beyond the outer pilots the channel is taken to stay as it is */
            EXPECT(hypot(y[i].re - sent[i].re, y[i].im - sent[i].im) < 0.01);
        }
    }
}

/* One pilot tells no slope: nothing comes out, not what was there before. Two do. */
static void test_equalize_few_pilots(void) {
    ar8030_cf sym[N], y[N];
    const ar8030_cf *ants[AR8030_MAX_ANT] = { sym };
    uint16_t at[P];
    int8_t sign[P];
    for (int i = 0; i < N; i++) sym[i] = (ar8030_cf){ 0.0f, 2.0f };
    for (int j = 0; j < P; j++) at[j] = (uint16_t)index_of(-1), sign[j] = 1; /* one up is DC, which is no tone */
    at[7] = (uint16_t)index_of(-50);
    memset(y, 0x5a, sizeof y);
    ar8030_pilot_equalize_symbol_5m(ants, 1, at, sign, 1, y);
    for (int i = 0; i < N; i++) EXPECT(y[i].re == 0.0f && y[i].im == 0.0f);
    at[3] = (uint16_t)index_of(60);              /* (not in order either) */
    ar8030_pilot_equalize_symbol_5m(ants, 1, at, sign, 1, y);
    for (int i = 0; i < N; i++) EXPECT(hypot(y[i].re - 1.0, y[i].im) < 1e-3);
    /* and past either end of the used tones there is none at all */
    ar8030_pilot_equalize_symbol_5m(ants, 1, g_pilots, g_signs, 500, y);
    for (int i = 0; i < N; i++) EXPECT(y[i].re == 0.0f && y[i].im == 0.0f);
    memset(sym, 0, sizeof sym);
    memset(y, 0x5a, sizeof y);
    ar8030_pilot_equalize_symbol_5m(ants, 1, g_pilots, g_signs, 0, y);
    for (int i = 0; i < N; i++) EXPECT(y[i].re == 0.0f && y[i].im == 0.0f); /* silence stays that, and is no division by 0 */
}

/* A burst `late` samples late, its carrier `eps` tones off after a whole one for the base rates: both come back */
static void test_drift(double late, double eps, int shift, int first, int have) {
    static ar8030_cf x[SYMS * N];
    float delay = 99.0f, found = 99.0f;
    for (int s = 0; s < have; s++) {
        for (int i = 0; i < N; i++) {
            const double a = 2.0 * PI_D * (-carrier(i) * late / 512.0 + (eps + shift) * s * 544.0 / 512.0) + 0.4;
            x[s * N + i] = turned(coin(), coin(), a);
        }
        for (int j = 0; s + first < SYMS && s + first >= 0 && j < P; j++) {
            const int i = index_of(carrier(g_pilots[(s + first) * P + j]) + shift);
            if (i < 0) continue;
            const double a = 2.0 * PI_D * (-carrier(i) * late / 512.0 + (eps + shift) * s * 544.0 / 512.0) + 0.4;
            x[s * N + i] = turned(g_signs[(s + first) * P + j], 0.0, a);
        }
    }
    ar8030_pilot_drift_5m(x, have, g_pilots, g_signs, shift, first, &delay, &found);
    EXPECT_NEAR(delay, late, 0.01);
    EXPECT_NEAR(found, eps, 1e-4);
}

static void test_drift_of_nothing(void) {
    static ar8030_cf x[SYMS * N];
    float delay = 9.0f, eps = 9.0f;
    ar8030_pilot_drift_5m(x, SYMS, g_pilots, g_signs, 0, 0, &delay, &eps);
    EXPECT(delay == 0.0f && eps == 0.0f);
    delay = eps = 9.0f;
    ar8030_pilot_drift_5m(x, 0, g_pilots, g_signs, 0, 0, &delay, &eps); /* no symbols, and none that is a data symbol */
    EXPECT(delay == 0.0f && eps == 0.0f);
    delay = eps = 9.0f;
    ar8030_pilot_drift_5m(x, 3, g_pilots, g_signs, 0, SYMS, &delay, &eps);
    EXPECT(delay == 0.0f && eps == 0.0f);
}

/* An axis: its sign (1: up), then its size: < 2 of 1, 3 at 16-QAM; < 4 and | size - 4 | < 2 of 1, 3, 5, 7 at 64-QAM */
static double axis(int each, const uint8_t *b) {
    const double size = each == 1 ? 1.0 : each == 2 ? (b[1] ? 1.0 : 3.0) : b[1] ? (b[2] ? 3.0 : 1.0) : (b[2] ? 5.0 : 7.0);
    return b[0] ? size : -size;
}

/* Every tone's bits, first the in-phase axis', a byte's highest bit first; soft values of the same sign, 1: positive. One symbol fades to
 * a third of the others: that is less than 0.6 of the usual power, and it is erased. */
static void test_demod(int bits) {
    enum { BLOCK = 12 * D * 6 };
    static ar8030_cf y[AR8030_DL_SYMBOLS * N];
    static uint8_t want[2][BLOCK], got[2][BLOCK / 8 + 1];
    static int8_t soft[2][BLOCK + 1];
    float sure[N];
    uint8_t *b[2] = { got[0], got[1] };
    int8_t *f[2] = { soft[0], soft[1] };
    int bad[2] = { -1, -1 };
    const int each = bits / 2, faded = 17;
    const double unit = each == 1 ? sqrt(0.5) : each == 2 ? sqrt(0.1) : sqrt(1.0 / 42.0);
    memset(y, 0, sizeof y);
    memset(got, 0x5a, sizeof got);
    memset(soft, 0x5a, sizeof soft);
    for (int i = 0; i < N; i++) sure[i] = i < N / 2 ? 1.0f : 3.0f;
    for (int s = 0; s < SYMS; s++) {
        const double size = s == faded ? 1.0 : 3.0, at = 0.5 - 0.05 * s, tilt = 0.003 * sin(s / 5.0);
        ar8030_cf *row = &y[(s + 3) * N];
        for (int j = 0; j < P; j++) {
            const int i = g_pilots[s * P + j];
            row[i] = turned(size * g_signs[s * P + j], 0.0, at + tilt * carrier(i));
        }
        for (int j = 0; j < D; j++) {
            uint8_t *w = &want[s / 12][(s % 12 * D + j) * bits];
            for (int k = 0; k < bits; k++) w[k] = (uint8_t)(ar8030_harness_random() >> 31);
            const int i = g_data[s * D + j];
            row[i] = turned(size * unit * axis(each, w), size * unit * axis(each, w + each), at + tilt * carrier(i));
        }
    }
    ar8030_demod_wide_5m(y, sure, g_data, g_pilots, g_signs, bits, b, f, bad);
    EXPECT(bad[0] == 0 && bad[1] == 0);
    int wrong = 0, limit = 0;
    double faint = 0.0, clear = 0.0;           /* mean sizes of soft values where `sure` is 1 and 3 */
    for (int h = 0; h < 2; h++) {
        for (int i = 0; i < 12 * D * bits; i++) {
            const int s = h * 12 + i / (D * bits), tone = g_data[s * D + i / bits % D], v = soft[h][i];
            wrong += (got[h][i / 8] >> (7 - i % 8) & 1) != want[h][i];
            wrong += s == faded ? v != 0 : (v > 0) != want[h][i] || v == 0;
            limit += v == 127 || v == -127;
            EXPECT(v >= -127);
            *(tone < N / 2 ? &faint : &clear) += abs(v);
        }
        EXPECT(got[h][12 * D * bits / 8] == 0x5au && soft[h][12 * D * bits] == 0x5a); /* no more than that */
    }
    EXPECT_EQ(wrong, 0);
    EXPECT(clear > (bits == 6 ? 1.5 : 1.9) * faint); /* 1.5 and 0.5 of the mean, but held at 127 */
    EXPECT((limit > 0) == (bits > 2));          /* 7 * 32 * 1.5 and 3 * 32 * 1.5 are over it, 1 * 32 * 1.5 is not */

    for (int j = 0; j < 40; j++) {              /* 40 tones of the first half on the border between two values */
        ar8030_cf *v = &y[(4 + 3) * N + g_data[4 * D + 9 * j]];
        const double at = 0.5 - 0.05 * 4 + 0.003 * sin(4 / 5.0) * carrier(g_data[4 * D + 9 * j]);
        *v = turned(3.0 * unit * (bits == 2 ? 0.05 : bits == 4 ? 2.05 : 4.05), 3.0 * unit, at);
    }
    ar8030_demod_wide_5m(y, NULL, g_data, g_pilots, g_signs, bits, b, f, bad);
    EXPECT_EQ(bad[0], 40);
    EXPECT_EQ(bad[1], 0);
}

static void test_demod_silent(void) {
    static ar8030_cf y[AR8030_DL_SYMBOLS * N];
    static uint8_t got[2][12 * D * 6 / 8];
    static int8_t soft[2][12 * D * 6];
    uint8_t *b[2] = { got[0], got[1] };
    int8_t *f[2] = { soft[0], soft[1] };
    int bad[2] = { -1, -1 };
    for (int bits = 2; bits <= 6; bits += 2) {
        memset(soft, 0x5a, sizeof soft);
        ar8030_demod_wide_5m(y, NULL, g_data, g_pilots, g_signs, bits, b, f, bad);
        EXPECT(bad[0] == 12 * D && bad[1] == 12 * D);          /* not one tone is clear */
        for (int h = 0; h < 2; h++) for (int i = 0; i < 12 * D * bits; i += bits / 2) EXPECT_EQ(soft[h][i], 0); /* no sign is known */
    }
}

/* The marks come from recordings: what can be said of them is that MCS 8's are those of 3, 5 and 6 multiplied, and that one that is wrong
 * does not make a rate another. */
static void test_header_rate(void) {
    ar8030_cf y[2 * N];
    for (int m = 0; m < FPVOS_MARKS; m++) {
        const int on = ar8030_rate_marks[m].positive;
        EXPECT(ar8030_rate_marks[m].at < 2 * N && (!m || ar8030_rate_marks[m].at > ar8030_rate_marks[m - 1].at));
        EXPECT_EQ(on >> 3 & 1, !(((on & 1) + (on >> 1 & 1) + (on >> 2 & 1)) % 2 == 0));
        EXPECT(on > 0 && on < 31);              /* else it tells nothing */
    }
    for (int r = 0; r < AR8030_WIDE_RATES; r++) {
        for (int sign = 1; sign >= -1; sign -= 2) {
            for (int i = 0; i < 2 * N; i++) y[i] = (ar8030_cf){ 5.0f * coin(), 5.0f * coin() }; /* the others do not count */
            for (int m = 0; m < FPVOS_MARKS; m++) y[ar8030_rate_marks[m].at].re = (float)sign * (ar8030_rate_marks[m].positive >> r & 1 ? 1.0f : -1.0f);
            int found = 0;
            EXPECT_EQ(ar8030_header_rate(y, 0, &found), r);
            EXPECT_EQ(found, sign);
            EXPECT(ar8030_header_rate(y, 0, NULL) == r);
            if (sign > 0) EXPECT_EQ(ar8030_header_rate(y, 1, &found), r);
            else EXPECT(ar8030_header_rate(y, 1, &found) != r); /* not turned round if the sign is known */
            for (int m = 0; m < FPVOS_MARKS; m++) {
                ar8030_cf *v = &y[ar8030_rate_marks[m].at], *u = &y[ar8030_rate_marks[(m + 1) % FPVOS_MARKS].at];
                v->re *= -0.5f;                  /* one is wrong, by noise and so not as clearly as the others are right */
                found = 0;
                EXPECT_EQ(ar8030_header_rate(y, 0, &found), r);
                EXPECT_EQ(found, sign);
                v->re *= 2.0f;                   /* as clearly: some rates turned round differ in two marks only, but not with the sign known */
                if (sign > 0) EXPECT_EQ(ar8030_header_rate(y, 1, NULL), r);
                u->re = -u->re;                  /* two are too many */
                if (sign > 0) EXPECT_EQ(ar8030_header_rate(y, 1, NULL), -1);
                u->re = -u->re;
                v->re = -v->re;
            }
        }
    }
}

int main(void) {
    ar8030_gen_pilots_5m(g_pilots, g_signs, g_data);
    test_tones();
    test_comb();
    for (int shift = -1; shift <= 1; shift++) test_equalize(shift);
    test_equalize_few_pilots();
    test_drift(0.0, 0.0, 0, 0, SYMS);
    test_drift(3.25, 0.05, 0, 0, SYMS);
    test_drift(-6.5, -0.06, -1, 0, SYMS);
    test_drift(1.0, 0.01, -1, 8, 12);
    test_drift(1.0, 0.01, 0, 15, SYMS);        /* more symbols than the burst has left */
    test_drift_of_nothing();
    for (int bits = 2; bits <= 6; bits += 2) test_demod(bits);
    test_demod_silent();
    test_header_rate();
    return ar8030_harness_exit();
}
