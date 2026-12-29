/*
 * dsp.c: the jobs of the CEVA DSP's two programs (dsp/ceva/build_fpvos_dsp.py, build_fpvos_burst.py), done by the C code that their own checks
 * compare them with to the bit: service/ar8030_dsp_rx.c, service/ar8030_burst.c, include/fpvos_combine.h, include/fpvos_reply_layout.h. Here is only
 * where each job finds its samples and leaves its numbers. How long a job takes is a guess by what the comments in ap_fpvos.c measured.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gog.h"
#include "ar8030_burst.h"
#include "ar8030_phy.h"
#include "ar8030_rx_wide.h"
#include "fpvos_bins_sched.h"
#include "fpvos_combine.h"
#include "fpvos_reply_layout.h"
#include "fpvos_search.h"
#include "fpvos_wide.h"
#include "tg_fpvos_contract.h"

#define MEM(a)  ((void *)(uintptr_t)(a))
#define DM(o)   (*(volatile uint32_t *)MEM((uint32_t)TG_S2DSP_DSP_DMEM_AXI + (o)))
#define DP(o)   MEM((uint32_t)TG_S2DSP_DSP_DMEM_AXI + (o))
#define ARG(i)  DM(0x108u + 4u * (i))
enum { BLOCK = 11200, HIST = AR8030_SLOT_HIST, PARTS = 4, IN = BLOCK / PARTS, STRIDE = 179200 };
_Static_assert(AR8030_SLOT_IN == BLOCK && STRIDE == TG_S2DSP_RXDFE_DOOR2_LANE_STRIDE, "a block");

/* ---- the 5 MHz program ---- */

static ar8030_ci16 g_raw[4][BLOCK], g_in[HIST + BLOCK], g_time[FPVOS_BINS_HIST + AR8030_SLOT_OUT];
static ar8030_soft_state g_soft;
static ar8030_slot_ddc g_ddc;

/* fpvos_comb_measure4() for samples of 16 bits, an antenna after the other */
static void measure(const ar8030_ci16 *const x[4], int ants, int n, int step, int all, int32_t *raw) {
    const int words = ants == 4 ? FPVOS_COMB_RAW4_WORDS : FPVOS_COMB_RAW_WORDS, sums = 1 + ants * ants;
    uint32_t seen = 0u;
    int32_t up = 3;
    int64_t p[4] = { 0 }, c[6][2] = { { 0 } };
    memset(raw, 0, (size_t)words * sizeof *raw);
    for (int a = 0; a < ants; a++) for (int k = 0; k < n; k++) {
        const ar8030_ci16 v = x[a][k * step];
        if (all || k % 32 < 16) seen |= (uint32_t)(v.i < 0 ? ~v.i : v.i) | (uint32_t)(v.q < 0 ? ~v.q : v.q);
    }
    while (up < 9 && seen < 1024u) up++, seen *= 2u;
    raw[0] = up;
    for (int k = 0; k < n; k++) {
        if (!all && k % 32 >= 16) continue;
        int32_t v[4][2];
        for (int a = 0; a < ants; a++) {
            const ar8030_ci16 s = x[a][k * step];
            v[a][0] = s.i * (1 << up), v[a][1] = s.q * (1 << up);
            raw[sums + 2 * a] += s.i, raw[sums + 2 * a + 1] += s.q;
            if (ants == 4 && ((uint32_t)(s.i < 0 ? ~s.i : s.i) >= FPVOS_COMB_CLIP_THR || (uint32_t)(s.q < 0 ? ~s.q : s.q) >= FPVOS_COMB_CLIP_THR)) raw[25 + a]++;
            p[a] += (v[a][0] * v[a][0] + v[a][1] * v[a][1]) >> 15;
        }
        for (int i = 0, m = 0; i < ants; i++) for (int j = i + 1; j < ants; j++, m++) {
            c[m][0] += (v[i][0] * v[j][0] + v[i][1] * v[j][1]) >> 15;
            c[m][1] += (v[i][1] * v[j][0] - v[i][0] * v[j][1]) >> 15;
        }
    }
    for (int a = 0; a < ants; a++) raw[1 + a] = (int32_t)p[a];
    for (int m = 0; m < ants * (ants - 1) / 2; m++) raw[1 + ants + 2 * m] = (int32_t)c[m][0], raw[1 + ants + 2 * m + 1] = (int32_t)c[m][1];
}

static void fetch(uint32_t src, int door2) {
    if (door2) for (int a = 0; a < 4; a++) memcpy(g_raw[a], MEM(src + (uint32_t)a * STRIDE), sizeof g_raw[a]);
    else {
        const ar8030_ci16 *s = MEM(src);
        for (int k = 0; k < BLOCK; k++) g_raw[0][k] = s[2 * k], g_raw[1][k] = s[2 * k + 1];
    }
}
static void gather(uint32_t src, int door2) {
    const int ants = door2 ? 4 : 2, words = door2 ? FPVOS_COMB_RAW4_WORDS : FPVOS_COMB_RAW_WORDS;
    fetch(src, door2);
    for (int p = 0; p < PARTS; p++) {
        const ar8030_ci16 *const x[4] = { g_raw[0] + p * IN, g_raw[1] + p * IN, g_raw[2] + p * IN, g_raw[3] + p * IN };
        measure(x, ants, IN, 1, 0, (int32_t *)DP(0x3c0u) + p * words);
    }
}
/* The block as one antenna's, AR8030_SLOT_DDC_GAIN times as large: added up by the bridge's weights, of which a half is once, or antenna 0's */
static void together(uint32_t src) {
    const uint32_t comb = DM(0x138u);
    memmove(g_in, g_in + BLOCK, HIST * sizeof *g_in);
    if (!comb) {
        fetch(src, 0);
        for (int k = 0; k < BLOCK; k++) g_in[HIST + k] = (ar8030_ci16){ (int16_t)(g_raw[0][k].i * AR8030_SLOT_DDC_GAIN), (int16_t)(g_raw[0][k].q * AR8030_SLOT_DDC_GAIN) };
        return;
    }
    const int ants = comb == 1u ? 2 : 4;
    for (int p = 0; p < PARTS; p++) {
        const int16_t *w = DP(0x5c0u + 20u * (uint32_t)p);
        for (int k = p * IN; k < (p + 1) * IN; k++) {
            int32_t re = -w[0], im = -w[1];
            for (int a = 0; a < ants; a++) {
                const int32_t i = g_raw[a][k].i * 16, q = g_raw[a][k].q * 16, c = w[2 + 2 * a], d = w[3 + 2 * a];
                re += (int32_t)(((int64_t)i * c - (int64_t)q * d) >> 15);
                im += (int32_t)(((int64_t)i * d + (int64_t)q * c) >> 15);
            }
            g_in[HIST + k] = (ar8030_ci16){ (int16_t)re, (int16_t)im };
        }
    }
}

/* ar8030_slot_ddc_run(), which makes its input so large itself: the program does that only for one antenna's (build_fpvos_dsp.py) */
static void resample(const ar8030_ci16 *in, ar8030_ci16 *out) {
    for (int t = 0; t < AR8030_SLOT_IN / AR8030_SLOT_PIECE; t++) for (int p = 0; p < AR8030_SLOT_PHASES; p++) for (int n = 0; n < AR8030_SLOT_LANES; n++, out++) {
        const ar8030_ci16 *x = in + t * AR8030_SLOT_PIECE + n * AR8030_SLOT_STEP + g_ddc.first[p];
        int re = 0, im = 0;
        for (int k = 0; k < AR8030_SLOT_TAPS; k++) {
            re += (x[k].i * g_ddc.c_re[p][k] + x[k].q * g_ddc.c_im[p][k]) >> 15;
            im += (x[k].q * g_ddc.c_re[p][k] - x[k].i * g_ddc.c_im[p][k]) >> 15;
        }
        *out = (ar8030_ci16){ (int16_t)re, (int16_t)im };
    }
}

static void reply_symbol(uint32_t msg, uint32_t to, uint32_t turns) {
    enum { N = 512, CP = 32 };
    const uint32_t *m = MEM(msg);
    const ar8030_ci16 *t = MEM(turns);
    ar8030_ci16 *out = MEM(to);
    ar8030_cf z[N];
    memset(z, 0, sizeof z);
    const int half = 108;
    for (int i = 0; i < 2 * half; i++) {
        const uint32_t v = m[0] + ((m[2 + i / 27] >> (31 - i % 27)) & 1u ? m[1] : 0u);
        const int c = i < half ? -1 - i : 2 * half - i;
        z[(c + N) % N] = (ar8030_cf){ (float)(int16_t)(v & 0xffffu), (float)((int32_t)v >> 16) };
    }
    ar8030_ifft(z, N); /* which divides by N */
    for (int k = 0; k < N + CP; k++) { /* 32 times too large in the message */
        const ar8030_cf v = z[(k + N - CP) % N];
        const float re = v.re * (N / 32), im = v.im * (N / 32), c = (float)t[k].i / 32767.0f, s = -(float)t[k].q / 32767.0f;
        out[k] = (ar8030_ci16){ (int16_t)lrintf(re * c - im * s), (int16_t)lrintf(re * s + im * c) };
    }
}

static sim_t narrow(uint32_t op) {
    static uint32_t tab[FPVOS_TAB_WORDS], maps[FPVOS_MAPS_WORDS];
    static ar8030_ci16 packed[AR8030_SLOT_OUT], bins[FPVOS_BINS_MAX * AR8030_FFT_5M];
    const uint32_t src = ARG(0), dst = ARG(1);
    switch (op) {
    case 1u: { /* antenna 0 of the ring's block as it is */
        fetch(src, 0);
        const uint32_t n0 = 0x8000u - 64u;
        memcpy(MEM(dst), g_raw[0], n0);
        memcpy(MEM(ARG(2)), (const uint8_t *)g_raw[0] + n0, sizeof g_raw[0] - n0);
        return 150 * SIM_US;
    }
    case 5u: gather(src, 0); return 45 * SIM_US;
    case 8u: gather(src, 1); return 80 * SIM_US;
    case 6u: reply_symbol(ARG(0), ARG(1), ARG(2)); return 9 * SIM_US;
    case 2u: case 3u: case 4u: {
        const int count = op == 3u ? (int)ARG(3) : 0, words = op == 3u && DM(0x124u) == 64u;
        together(src);
        resample(g_in + HIST, packed);
        memcpy(tab, DP(0x1e000u), sizeof tab);
        ar8030_slot_bins(tab, g_time, packed, (int32_t)ARG(2), count, (int)ARG(4), words, bins);
        if (op == 2u) { memcpy(MEM(dst), packed, sizeof packed); return 260 * SIM_US; }
        if (op == 4u) { ar8030_slot_seek(g_time, MEM(dst)); return 420 * SIM_US; }
        if (!words) { memcpy(MEM(dst), bins, (size_t)count * AR8030_FFT_5M * sizeof *bins); return 330 * SIM_US; }
        if (!count) return 280 * SIM_US;
        memcpy(maps, MEM((uint32_t)TG_S2DSP_DSP_MAPS_BASE), 4u * FPVOS_MAPS_FIRST);
        memcpy(maps + FPVOS_MAPS_FIRST, MEM((uint32_t)TG_S2DSP_DSP_MAPS2_BASE), sizeof maps - 4u * FPVOS_MAPS_FIRST);
        const int k = (int)DM(0x128u);
        ar8030_slot_soft(&g_soft, tab, maps, bins, k, count, (int)ARG(4), MEM(dst));
        if (k <= 2 && k + count > 2) memcpy(DP(FPVOS_AT_SAID), g_soft.said, sizeof g_soft.said);
        return (280 + 12 * count) * SIM_US;
    }
    default: sim_log("dsp: no job %u", op); return SIM_US;
    }
}

/* ---- the program for wide links ---- */

static ar8030_burst_tables g_tab;
static ar8030_burst_state g_st;
static ar8030_ci16 g_kept[27][4][2048], g_kept_dc[27][4];
static uint32_t g_kept_turns[27][FPVOS_BURST_TURN_WORDS4];
static int g_upto;

/* Its own part of the image: here one section, with symbol 0's two rows, whose head says for which width it is (gog/image.c) */
static void constants(void) {
    const uint32_t *h = MEM((uint32_t)TG_S2DSP_DSP_BURST_BASE);
    if (h[0] != 2u || h[2] != FPVOS_BURST_AT_SYM0 || (h[3] != 1u && h[3] != 2u && h[3] != 4u)) { sim_log("dsp: no image for wide links"); return; }
    if (g_tab.m != (int)h[3] && ar8030_burst_tables_make(&g_tab, (int)h[3]) != 0) abort();
    memcpy(DP(FPVOS_BURST_AT_SYM0), h + 8, h[1]);
    const int16_t *row = (const int16_t *)(const void *)(h + 8);
    for (int w = 0; w < 2; w++) for (int i = 0; i < g_tab.tones; i++, row += 2) g_tab.sym0[w][i] = (int8_t)((*row > 0) - (*row < 0));
    memset(&g_st, 0, sizeof g_st);
    g_st.follow = g_tab.m == 4;
}

static void ring(uint32_t at, uint32_t end, uint32_t size, int n, int ants, ar8030_ci16 (*to)[2048]) {
    const int each = ants == 4 ? 1 : 2;
    for (int a = 0; a < ants; a++) for (int k = 0; k < n; k++) {
        uint32_t p = at + 4u * (uint32_t)(k * each + (ants == 4 ? 0 : a));
        if (p >= end) p -= size;
        to[a][k] = *(const ar8030_ci16 *)MEM(p + (ants == 4 ? (uint32_t)a * STRIDE : 0u));
    }
}

static ar8030_ldpc_rate rate_code(uint32_t rate) { /* as ar8030_burst.c's */
    return rate == 7u ? AR8030_LDPC_R23 : rate == 2u || rate == 4u ? AR8030_LDPC_R34 : AR8030_LDPC_R12;
}

static sim_t correct(void) {
    const uint32_t p0 = ARG(1) & 0xffu, n = ARG(1) >> 8 & 0xffu, rate = (uint32_t)g_st.num[FPVOS_BURST_RATE], pairs = fpvos_burst_pairs(rate, (uint32_t)g_tab.m);
    const int hopeless = rate == 7u ? 330 : rate >= 5u ? 500 : rate % 2u == 0u ? 260 : 440, tries = rate == 5u || rate == 6u ? FPVOS_BURST_MOST_BASE : FPVOS_BURST_MOST;
    int passes = (int)ARG(3), all = 0;
    volatile uint32_t *head = &DM(FPVOS_BURST_AT_HEAD);
    const ar8030_ldpc_rate r = rate_code(rate);
    const int bits = AR8030_LDPC_N - ar8030_ldpc_checks(r), from = bits / 16, to = (from + 15) / 16;
    if (p0 == 0u) for (uint32_t i = 0; i < FPVOS_BURST_HEAD_WORDS; i++) head[i] = 0u;
    uint16_t (*out)[32] = MEM(ARG(2));
    if (to != (int)FPVOS_BURST_VECS(rate)) sim_log("dsp: rate %u has %d vectors, not %u", rate, to, FPVOS_BURST_VECS(rate));
    for (uint32_t p = p0; p < p0 + n && p < pairs; p++, out += to) {
        int16_t llr[2][AR8030_LDPC_N];
        uint8_t word[2][AR8030_LDPC_N];
        int fails[2], most = passes < tries ? passes : tries, took = 0;
        ar8030_burst_llr(&g_tab, &g_st, (int)p, llr);
        for (int v = 0; v < 2; v++) {
            for (int i = 0; i < AR8030_LDPC_N; i++) word[v][i] = llr[v][i] < 0;
            fails[v] = ar8030_ldpc_syndrome_at(r, word[v], NULL, NULL);
        }
        if (fails[0] > hopeless && fails[1] > hopeless) most = 0;
        /* (a decoder that begins anew with one pass more each time: what it did at last is what so many passes do) */
        for (; took < most && (fails[0] || fails[1]);) {
            took++;
            for (int v = 0; v < 2; v++) if (fails[v]) fails[v] = ar8030_ldpc_decode_word_at(r, llr[v], NULL, took, word[v], NULL);
        }
        passes -= took, all += took;
        head[FPVOS_BURST_H_FAILS + p] = (uint32_t)fails[0] | (uint32_t)took << 12 | (uint32_t)fails[1] << 16;
        memset(out, 0, (size_t)to * sizeof *out);
        for (int v = 0; v < 2; v++) for (int i = 0; i < bits; i++) {
            uint16_t *w = &out[i / 16 % to][2 * (i % 16) + v];
            *w = (uint16_t)(*w >> 1 | word[v][i] << 15);
        }
    }
    head[FPVOS_BURST_H_RATE] = rate;
    head[FPVOS_BURST_H_HALF] = g_upto == 27;
    head[FPVOS_BURST_H_PAIRS] = pairs;
    const uint32_t slot = ARG(4);
    if (slot) {
        memcpy(MEM(slot), DP(FPVOS_BURST_AT_NUM), 4u * FPVOS_BURST_NUM_WORDS);
        memcpy(MEM(slot + 4u * FPVOS_BURST_HEAD), DP(FPVOS_BURST_AT_HEAD), 4u * FPVOS_BURST_HEAD_WORDS);
    }
    return (12 * (sim_t)n + 13 * (sim_t)all) * SIM_US;
}

static sim_t windows(uint32_t ants) {
    const uint32_t k0 = ARG(1) & 0xffu, n = ARG(1) >> 8 & 0xffu, turns_n = ants == 4u ? FPVOS_BURST_TURN_WORDS4 : FPVOS_BURST_TURN_WORDS;
    static ar8030_ci16 x[4][2048];
    uint32_t *const bend = DP(FPVOS_BURST_AT_BEND);
    for (int i = 0; i < 2; i++) g_st.num[FPVOS_BURST_EASED + i] = (int32_t)DM(FPVOS_BURST_AT_NUM + 4u * (FPVOS_BURST_EASED + (uint32_t)i));
    g_st.num[FPVOS_BURST_BEND] = (int32_t)DM(FPVOS_BURST_AT_NUM + 4u * FPVOS_BURST_BEND);
    if (k0 == 0u) g_st.signs = (int)DM(FPVOS_BURST_AT_NUM + 4u * FPVOS_BURST_SIGNS);
    g_st.near = (int)((uint32_t)g_st.num[FPVOS_BURST_BEND] >> 24);
    for (uint32_t k = k0; k < k0 + n && k < 27u; k++) {
        uint32_t turns[FPVOS_BURST_TURN_WORDS4];
        ar8030_ci16 dc[4], (*from)[2048] = x;
        memcpy(turns, DP(FPVOS_BURST_AT_TURNS), 4u * turns_n);
        memcpy(dc, DP(FPVOS_BURST_AT_DC), sizeof dc);
        if (ARG(1) & FPVOS_BURST_KEPT) {
            from = g_kept[k];
            memcpy(turns, g_kept_turns[k], sizeof turns), memcpy(dc, g_kept_dc[k], sizeof dc);
        } else {
            uint32_t at = ARG(0) + (k - k0) * (uint32_t)g_tab.symbol * (ants == 4u ? 4u : 8u);
            if (at >= ARG(2)) at -= ARG(3);
            ring(at, ARG(2), ARG(3), g_tab.fft, (int)ants, x);
            if (ARG(1) & FPVOS_BURST_KEEP) {
                memcpy(g_kept[k], x, sizeof x);
                memcpy(g_kept_turns[k], turns, sizeof turns), memcpy(g_kept_dc[k], dc, sizeof dc);
                continue;
            }
        }
        static ar8030_ci16 row[AR8030_BURST_TONES];
        const ar8030_ci16 *const each[4] = { from[0], from[1], from[2], from[3] };
        ar8030_burst_row_bent(&g_tab, turns, dc, each, (int)ants, 1, (int)k, g_tab.m == 4 && (bend[FPVOS_BEND_HOW] & 0xffffu) ? bend : NULL, row);
        ar8030_burst_symbol(&g_tab, &g_st, turns, (int)k, row);
        if (k < 3u) memcpy(DP(FPVOS_BURST_PLANES), g_st.head[0], (size_t)g_tab.tones * sizeof **g_st.head);
        if (k == 2u) for (int s = 0; s < 3; s++) memcpy((uint8_t *)DP(FPVOS_BURST_AT_SAID) + 4 * s * g_tab.tones, g_st.said[s], (size_t)g_tab.tones * 4u);
        g_upto = (int)k + 1;
        memcpy(DP(FPVOS_BURST_AT_NUM), g_st.num, 4u * FPVOS_BURST_NUM_WORDS);
    }
    return (sim_t)n * (ARG(1) & FPVOS_BURST_KEEP ? 10 : g_tab.m == 4 ? 22 : 16) * SIM_US;
}

sim_t gog_dsp_job(uint32_t op, int wide) {
    if (!wide) return narrow(op);
    const uint32_t ants = DM(FPVOS_BURST_AT_QUAD) ? 4u : 2u;
    switch (op) {
    case 1u: {
        static ar8030_ci16 x[4][2048];
        const ar8030_ci16 *const each[4] = { x[0], x[1], x[2], x[3] };
        ring(ARG(0), ARG(2), ARG(3), FPVOS_WIDE_TAKEN, (int)ants, x);
        measure(each, (int)ants, FPVOS_WIDE_TAKEN, 1, 1, DP(ants == 4u ? FPVOS_BURST_AT_COV4 : FPVOS_BURST_AT_COV));
        return 14 * SIM_US;
    }
    case 2u: return windows(ants);
    case 3u: return correct();
    case 6u: reply_symbol(ARG(0), ARG(1), ARG(2)); return 9 * SIM_US;
    default: sim_log("dsp: no wide job %u", op); return SIM_US;
    }
}
void gog_dsp_wide(int wide) {
    if (wide) constants();
}
void gog_dsp_reset(void) {
    memset(DP(0), 0, 0x40000u);
    memset(&g_soft, 0, sizeof g_soft), memset(&g_st, 0, sizeof g_st);
    memset(g_in, 0, sizeof g_in), memset(g_time, 0, sizeof g_time);
    ar8030_slot_ddc_init(&g_ddc);
}
