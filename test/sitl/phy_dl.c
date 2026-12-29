/* phy_dl.c: an air unit's burst. See phy.h.
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#include "phy.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ar8030_burst.h"
#include "ar8030_rx_wide.h"
#include "fpvos_wide.h"

enum { L = AR8030_LDPC_N, Z = AR8030_LDPC_Z, D5 = AR8030_WIDE_DATA_TONES };

static ar8030_ldpc_rate code_of(int mcs) { return mcs == 10 ? AR8030_LDPC_R23 : mcs == 5 || mcs == 8 ? AR8030_LDPC_R34 : AR8030_LDPC_R12; }
static int rate_of(int mcs) {
    for (int r = 0; r < FPVOS_BURST_RATES; r++) if (ar8030_rates_wide[r] == mcs) return r + 1;
    return 0;
}
static const ar8030_burst_tables *tables(int m) {
    static ar8030_burst_tables *t[3];
    const int i = m >> 1;
    if (!t[i]) {
        t[i] = malloc(sizeof **t);
        if (!t[i] || ar8030_burst_tables_make(t[i], m)) abort();
    }
    return t[i];
}
static int words_of(int mhz, int mcs) {
    fpvos_wide_shape s;
    if (fpvos_wide_shape_of((uint32_t)mhz, &s) || !rate_of(mcs)) return 0;
    if (mhz == 5 && mcs <= 0) return mcs < 0 ? 1 : 2;
    return 2 * (int)fpvos_burst_pairs((uint32_t)rate_of(mcs), s.m);
}

int sitl_dl_bytes(int mhz, int mcs) { return words_of(mhz, mcs) * (L - ar8030_ldpc_checks(code_of(mcs))) / 8; }
int sitl_dl_before(int mhz) { return mhz >= 20 ? 128 * 31 : 64 * 31; }
int sitl_dl_hz(int mhz) { return mhz == 40 ? 44800000 : mhz == 20 ? 22400000 : 11200000; }

/* The first parity column from the sum of all rows, the others row after row (802.16e, clause 8.4.9.2.5) */
static void encode(ar8030_ldpc_rate rate, uint8_t *word) {
    static int left_of[3] = { -1, -1, -1 };
    static uint8_t unit_of[3][AR8030_LDPC_CHECKS];
    const int checks = ar8030_ldpc_checks(rate), rows = checks / Z, k = L - checks;
    uint8_t sum[AR8030_LDPC_CHECKS];
    if (left_of[rate] < 0) {
        uint8_t one[L] = { 0 };
        one[k] = 1u;
        (void)ar8030_ldpc_syndrome_at(rate, one, NULL, unit_of[rate]);
        for (int i = 0; i < Z; i++) {
            int odd = 0;
            for (int r = 0; r < rows; r++) odd ^= unit_of[rate][r * Z + i];
            if (odd) left_of[rate] = i;
        }
    }
    const int left = left_of[rate];
    memset(word + k, 0, (size_t)checks);
    (void)ar8030_ldpc_syndrome_at(rate, word, NULL, sum);
    for (int i = 0; i < Z; i++) for (int r = 0; r < rows; r++) word[k + (i - left + Z) % Z] ^= sum[r * Z + i];
    (void)ar8030_ldpc_syndrome_at(rate, word, NULL, sum);
    for (int r = 0; r + 1 < rows; r++)
        for (int i = 0; i < Z; i++) word[k + (r + 1) * Z + i] = sum[r * Z + i] ^ (r ? word[k + r * Z + i] : 0u);
}

static float g_point[24][AR8030_BURST_TONES][2];
static uint8_t g_high[24][AR8030_BURST_TONES][2];

/* MCS 0 and -1 at 5 MHz: a bit a tone, on I alone. The wide links' tables do not have them. */
static void base_half(int half, int words, uint8_t (*word)[L]) {
    static uint16_t map[2][2 * L], data[24 * D5], pilots[24 * AR8030_WIDE_PILOTS];
    static uint8_t in_phase[24 * D5], quadrature[24 * D5], made;
    static int8_t signs[24 * AR8030_WIDE_PILOTS];
    if (!made) {
        ar8030_gen_pilots_5m(pilots, signs, data);
        ar8030_tone_signs(data, D5, in_phase, quadrature);
        if (ar8030_interleaver(0, map[0]) != 2 || ar8030_interleaver(-1, map[1]) != 1) abort();
        made = 1;
    }
    const int used = D5 * words / 2;
    for (int i = 0; i < words * L; i++) {
        const int at = map[words == 1][i], row = at / used, bit = word[i / L][i % L] ^ (i % L < L / 2);
        for (int j = at % used; j < D5; j += used) {
            const int p = (half * 12 + row) * D5 + j;
            g_point[half * 12 + row][data[p]][0] = bit != in_phase[p] ? 1.0f : -1.0f;
        }
    }
}

int sitl_dl_make(const sitl_dl *b, const uint8_t *const block[2], ar8030_cf air[SITL_DL_MOST]) {
    static uint8_t word[48][L], white[48 * 1728], white_made;
    static ar8030_cf bins[2048];
    const int words = words_of(b->mhz, b->mcs), rate = rate_of(b->mcs);
    fpvos_wide_shape sh;
    if (!words || fpvos_wide_shape_of((uint32_t)b->mhz, &sh)) return 0;
    const ar8030_burst_tables *t = tables((int)sh.m);
    const int n = t->tones, fft = t->fft, cp = fft / 16, before = (int)sh.before, base = b->mhz == 5 && b->mcs <= 0;
    const int data = L - ar8030_ldpc_checks(code_of(b->mcs)), mcs = b->mcs, r = rate - 1;
    if (!white_made) ar8030_data_scrambler(white, sizeof white), white_made = 1;
    int turn[AR8030_LDPC_COLS];
    ar8030_ldpc_turns(code_of(mcs), turn);
    memset(g_high, 0, sizeof g_high);
    for (int d = 0; d < 24; d++) for (int i = 0; i < n; i++) g_point[d][i][0] = 1.0f, g_point[d][i][1] = mcs > 0 ? 1.0f : 0.0f;
    for (int half = 0; half < 2; half++) {
        for (int w = 0; w < words; w++) {
            for (int i = 0; i < data; i++) {
                const int at = w * data + i;
                word[w][i] = (block[half][at >> 3] >> (7 - (at & 7)) & 1) ^ white[at];
            }
            encode(code_of(mcs), word[w]);
        }
        if (base) { base_half(half, words, word); continue; }
        const int pairs = words / 2;
        for (int w = 0; w < words; w++) for (int i = 0; i < L; i++) for (int again = 0; again <= (mcs == -1); again++) {
            const int at = ar8030_burst_cell(t, rate, w % pairs, again, i), bit = i / Z * Z + (i % Z + turn[i / Z]) % Z;
            const int plane = at / (12 * n), d = half * 12 + (at / n + (w < pairs ? 0 : 6)) % 12, tone = at % n, a = plane % 2;
            const int up = word[w][bit] ^ (bit >= data);
            float *p = &g_point[d][tone][a];
            if (plane < 2) *p *= (up ^ t->turned[d][tone] ^ (a == 0 && d % 2 == 0)) ? 1.0f : -1.0f;
            else if (mcs == 10) g_high[d][tone][a] |= (uint8_t)(up << (plane / 2 - 1));
            else *p *= up ? 3.0f : 1.0f;
        }
    }
    static const float k_size6[4] = { 3.0f, 5.0f, 1.0f, 7.0f };
    const float scale = mcs <= 0 ? 1.0f : mcs <= 5 ? 0.70710678f : mcs == 10 ? 0.15430335f : 0.31622777f;
    for (int d = 0; d < 24; d++) for (int i = 0; i < n; i++) for (int a = 0; a < 2; a++)
        g_point[d][i][a] *= mcs == 10 ? scale * k_size6[g_high[d][i][a]] : scale;

    uint8_t u[FPVOS_BURST_PERIOD], v[FPVOS_BURST_PERIOD];
    fpvos_burst_seq(u, v);
    uint32_t rng = b->seed * 2654435761u | 1u;
    const float size = 1.0f / sqrtf((float)n);
    for (int s = 0; s < 27; s++) {
        float re[AR8030_BURST_TONES], im[AR8030_BURST_TONES];
        for (int i = 0; i < n; i++) {
            if (s == 0) re[i] = 1.5f * (float)fpvos_burst_sym0(u, v, t->m, b->id, i), im[i] = 0.0f;
            else if (s < 3) {
                rng ^= rng << 13, rng ^= rng >> 17, rng ^= rng << 5;
                re[i] = rng >> 31 ? 1.0f : -1.0f, im[i] = 0.0f;
            } else re[i] = g_point[s - 3][i][0], im[i] = g_point[s - 3][i][1];
        }
        for (int j = 0; s >= 3 && j < 24 * t->m; j++) re[t->pilots[s - 3][j]] = t->signs[s - 3][j], im[t->pilots[s - 3][j]] = 0.0f;
        if (s == 1 || s == 2) {
            for (int m = 0; m < t->marks; m++)
                if (t->mark[m].at / n == s - 1) re[t->mark[m].at % n] = !base && t->mark[m].positive >> r & 1 ? 1.0f : -1.0f;
            const int says = b->mhz == 5 ? 6 : b->mhz == 10 ? 0 : 32;
            for (int k = 0; k < says; k++) {
                const uint16_t w = (b->mhz == 5 ? k_fpvos_says5 : k_fpvos_says20)[k];
                if ((w & 0x7fff) / n == s - 1) re[(w & 0x7fff) % n] = (w >> 15) ^ (b->announce != 0) ? -1.0f : 1.0f;
            }
        }
        memset(bins, 0, (size_t)fft * sizeof *bins);
        const float c = b->mhz > 5 && s < 3 ? 0.83271f : 1.0f, q = b->mhz > 5 && s < 3 ? 0.55368f : 0.0f; /* 33.6 degrees */
        for (int i = 0; i < n; i++) {
            const int k = i < n / 2 ? i - n / 2 : i - n / 2 + 1;
            const double a = -2.0 * 3.14159265358979323846 * k * b->late / fft;
            const float x = re[i] * c - im[i] * q, y = re[i] * q + im[i] * c, tc = (float)cos(a) * size, ts = (float)sin(a) * size;
            bins[k & (fft - 1)] = (ar8030_cf){ x * tc - y * ts, x * ts + y * tc };
        }
        ar8030_ifft(bins, fft);
        ar8030_cf *to = air + before + s * t->symbol;
        /* ar8030_ifft() divides by its length: back to a power of 1 */
        for (int i = s ? 0 : -before; i < t->symbol; i++) {
            const ar8030_cf y = bins[(i - cp + 2 * fft) & (fft - 1)];
            to[i] = (ar8030_cf){ y.re * (float)fft, y.im * (float)fft };
        }
    }
    return before + 27 * t->symbol;
}
