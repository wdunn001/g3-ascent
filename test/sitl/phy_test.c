/*
 * phy_test.c: the two directions of phy.h against the mod's own receiver and transmitter, before the loop is built on them.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ar8030_burst.h"
#include "ar8030_rx_wide.h"
#include "fpvos_reply.h"
#include "fpvos_wide.h"
#include "open8030_mac.h"
#include "chan.h"
#include "fpvos_rx.h"
#include "phy.h"

#define PI 3.14159265358979323846
enum { L = AR8030_LDPC_N, LEAD = 5000 };

static uint32_t g_rng = 77u;
static uint32_t rnd(void) { return g_rng ^= g_rng << 13, g_rng ^= g_rng >> 17, g_rng ^= g_rng << 5; }
static double noise(void) {
    double s = -6.0;
    for (int i = 0; i < 12; i++) s += rnd() / 4294967296.0;
    return s;
}

static void down(int mhz, int mcs, uint8_t id, double snr, double carrier, double late, int announce) {
    static ar8030_burst_tables t;
    static ar8030_burst_state st;
    static ar8030_cf air[SITL_DL_MOST];
    static ar8030_ci16 x[LEAD + SITL_DL_MOST + 3000][2], row[AR8030_BURST_TONES];
    static uint8_t block[2][SITL_BLOCK_MOST], white[48 * 1728], packed[FPVOS_BURST_PAIRS * 7 * 64], bits[48 * L];
    fpvos_wide_shape s;
    assert(fpvos_wide_shape_of((uint32_t)mhz, &s) == 0);
    if (t.m != (int)s.m) assert(ar8030_burst_tables_make(&t, (int)s.m) == 0);
    const int bytes = sitl_dl_bytes(mhz, mcs), n = LEAD + SITL_DL_MOST + 3000;
    for (int h = 0; h < 2; h++) for (int i = 0; i < bytes; i++) block[h][i] = (uint8_t)(rnd() >> 24);
    const uint8_t *const blocks[2] = { block[0], block[1] };
    const sitl_dl b = { .mhz = mhz, .mcs = mcs, .id = id, .late = late, .seed = 5, .announce = announce };
    const int len = sitl_dl_make(&b, blocks, air);
    assert(len == (int)(s.before + 27u * s.symbol));
    double power = 0.0;
    for (int i = (int)s.before; i < len; i++) power += air[i].re * air[i].re + air[i].im * air[i].im;
    power /= len - (int)s.before;
    assert(power > 0.9 && power < 1.12);
    const double loud = 300.0, hiss = loud * pow(10.0, -snr / 20.0) * sqrt((double)t.fft / t.tones / 2.0);
    for (int i = 0; i < n; i++) for (int a = 0; a < 2; a++) {
        const double w = 2.0 * PI * carrier * i / t.fft + a, c = cos(w) * (a ? 0.7 : 1.0) * loud, d = sin(w) * (a ? 0.7 : 1.0) * loud;
        const ar8030_cf v = i >= LEAD && i < LEAD + len ? air[i - LEAD] : (ar8030_cf){ 0 };
        x[i][a] = (ar8030_ci16){ (int16_t)lround(v.re * c - v.im * d + hiss * noise()), (int16_t)lround(v.re * d + v.im * c + hiss * noise()) };
    }
    const int32_t weight[2][2] = { { 11000, 0 }, { (int32_t)(5300 * cos(1.0)), (int32_t)(-5300 * sin(1.0)) } };
    uint32_t turns[FPVOS_BURST_TURN_WORDS], head[FPVOS_BURST_HEAD_WORDS];
    const ar8030_ci16 dc[2] = { { 0, 0 }, { 0, 0 } };
    fpvos_burst_turns((int32_t)llround(carrier / t.fft * 4294967296.0), weight, s.symbol, fpvos_burst_times(90000u), turns);
    /* the DSP looks for the air unit's own symbol 0 and for that without a link */
    uint8_t u[FPVOS_BURST_PERIOD], v[FPVOS_BURST_PERIOD];
    fpvos_burst_seq(u, v);
    for (int i = 0; i < t.tones; i++) t.sym0[0][i] = (int8_t)fpvos_burst_sym0(u, v, t.m, id ? id : 0x33, i);
    memset(&st, 0, sizeof st);
    st.follow = mhz >= 20;
    ar8030_data_scrambler(white, sizeof white);
    const int data = L - ar8030_ldpc_checks(mcs == 10 ? AR8030_LDPC_R23 : mcs == 5 || mcs == 8 ? AR8030_LDPC_R34 : AR8030_LDPC_R12);
    for (int k = 0; k < 27; k++) {
        ar8030_burst_row(&t, turns, dc, (const ar8030_ci16 (*)[2])x + LEAD + s.before + s.fft / 32u + (uint32_t)k * s.symbol, row);
        ar8030_burst_symbol(&t, &st, turns, k, row);
        if (k == 2) {
            uint32_t said[2 * AR8030_BURST_TONES];
            assert(ar8030_rates_wide[st.num[FPVOS_BURST_RATE] - 1] == mcs && st.num[FPVOS_BURST_SIGNS] == (id == 0));
            memcpy(said, st.said[1], (size_t)t.tones * 4u);
            memcpy(said + t.tones, st.said[2], (size_t)t.tones * 4u);
            assert(fpvos_wide_says((uint32_t)mhz, said) == (announce && mhz != 10));
        }
        if (k != 14 && k != 26) continue;
        const int half = k == 26, pairs = (int)fpvos_burst_pairs((uint32_t)st.num[FPVOS_BURST_RATE], s.m);
        assert(ar8030_burst_decode(&t, &st, half, 12 * pairs, head, packed) == 0);
        ar8030_words_bits(packed, mcs == 10 ? AR8030_LDPC_R23 : data == 1728 ? AR8030_LDPC_R34 : AR8030_LDPC_R12, pairs, bits);
        assert(2 * pairs * data == 8 * bytes);
        for (int i = 0; i < 8 * bytes; i++) assert((bits[i] ^ white[i]) == (block[half][i >> 3] >> (7 - (i & 7)) & 1));
    }
    printf("down %d MHz MCS %d at %.0f dB: both blocks whole\n", mhz, mcs, snr);
}

static int up(double hz, double snr, int from, uint32_t seed, int expect) {
    static ar8030_ci16 wave[FPVOS_REPLY_OUT_SAMPLES];
    static ar8030_cf x[12000];
    const uint8_t addr[4] = { 0x12, 0x9e, 0x44, 0x07 };
    const open8030_dev_report r = { .state = 2, .slot = 0, .rx_channel = 7, .slot_value = 3, .local_id = { 1, 2, 3, 4 } };
    uint8_t packet[256], ctl[7], bits[FPVOS_REPLY_SYMBOLS * FPVOS_REPLY_TONES], pay[40];
    g_rng = seed;
    for (int i = 0; i < 40; i++) pay[i] = (uint8_t)(rnd() >> 24);
    const uint8_t seq = (uint8_t)(rnd() & 15u);
    const int n = open8030_encode_dev_packet(seq, &r, 2, pay, sizeof pay, packet, sizeof packet);
    assert(n > 0);
    fpvos_reply_ctl_rate(ctl, 6, 1);
    assert(fpvos_reply_bits(seq, ctl, packet, (size_t)n, bits) == 0);
    assert(fpvos_reply_wave(fpvos_reply_identity(addr), bits, hz, 300.0f, wave, FPVOS_REPLY_OUT_SAMPLES) == FPVOS_REPLY_OUT_SAMPLES);
    const double hiss = 300.0 * pow(10.0, -snr / 20.0) * sqrt(512.0 / 216.0 / 2.0);
    for (int i = 0; i < 12000; i++) {
        x[i] = i >= from && i < from + (int)FPVOS_REPLY_OUT_SAMPLES ? (ar8030_cf){ wave[i - from].i, wave[i - from].q } : (ar8030_cf){ 0 };
        x[i].re += (float)(hiss * noise()), x[i].im += (float)(hiss * noise());
    }
    sitl_ul got;
    const int found = sitl_ul_take(x, 12000, fpvos_reply_identity(addr), &got);
    if (!expect) return found && got.data_ok;
    assert(found && fabs(got.hz - hz) < 200.0 && abs(got.at - from - 540) <= 1);
    assert(got.head_ok && got.seq == seq);
    for (int i = 0; i < 52; i++) assert((got.info[(28 + i) / 8] >> ((28 + i) % 8) & 1) == (ctl[i >> 3] >> (i & 7) & 1));
    assert(got.data_ok && (got.block[0] << 8 | got.block[1]) == n && memcmp(got.block + 5, packet, (size_t)n) == 0);
    assert(sitl_ul_take(x, 12000, 0x55, &got) == 0 || !got.head_ok || got.match < 0.4); /* another air unit's */
    return 1;
}

/* 5 MHz: whole samples as the goggles have them before they know the air unit, through chan.c, into fpvos_rx.c */
static void narrow(int mcs, double ppm, double loss, int want) {
    static uint8_t block[2][SITL_BLOCK_MOST], slot[S2_FIQ_SLOT_BYTES];
    static ar8030_cf x[15360][4];
    static ar8030_ci16 y[15360];
    enum { MS = 200 };
    fpvos_rx_config cfg = { 0 };
    fpvos_rx *rx = fpvos_rx_create(&cfg);
    fpvos_rx_stats st;
    chan_usual();
    chan.ppm = ppm, chan.loss_db = loss;
    for (int h = 0; h < 2; h++) for (int i = 0; i < SITL_BLOCK_MOST; i++) block[h][i] = (uint8_t)(rnd() >> 24);
    sim_t next = 300 * SIM_US;
    uint32_t frame = 0;
    for (int ms = 0; ms < MS; ms++) {
        const sim_t from = ms * SIM_MS;
        for (; next < from + SIM_MS; next += 5633963 * 1000ll) {
            const air_burst b = { .at = next, .khz = 5839000, .dbm = 13, .mhz = 5, .mcs = mcs, .block = { block[0], block[1] }, .frame = frame++ };
            chan_down(&b);
        }
        chan_take(from, 15.36e6, 5839500e3, 15360, x);
        const double up = 300.0 / pow(10.0, (13.0 - 70.0) / 20.0), hiss = chan_noise(15.36e6) * 0.7071;
        for (int i = 0; i < 15360; i++) y[i] = (ar8030_ci16){ (int16_t)lround((x[i][0].re + hiss * chan_gauss()) * up), (int16_t)lround((x[i][0].im + hiss * chan_gauss()) * up) };
        fpvos_rx_pack_slot(slot, (uint32_t)ms + 1u, (uint32_t)(ms + 1) << 20 | 5560u, 0, y);
        (void)fpvos_rx_push_slot(rx, slot);
    }
    fpvos_rx_get_stats(rx, &st);
    printf("5 MHz MCS %d, %.2f ppm, %.0f dB: slots %llu, bursts %llu, locked %llu, rhythm %d, cycle %.2f us\n", mcs, ppm, loss, (unsigned long long)st.slots_ok, (unsigned long long)st.bursts_detected,
           (unsigned long long)st.bursts_locked, st.rhythm_locked, st.cycle_us);
    if (want < 0) assert(!st.rhythm_locked && st.bursts_locked == 0);
    else if (want) assert(st.rhythm_locked && st.bursts_locked > MS / 6 - 6);
    fpvos_rx_destroy(rx);
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    narrow(0, 1.145, 70.0, 1);
    /* Two crystals of 10 ppm, or a little less and some Doppler: any air unit has to be found, as nobody knows how far off it is */
    for (int ppm = -10; ppm <= 12; ppm++) narrow(0, ppm + 0.03 * ppm, 70.0, 1);
    narrow(3, -9.3, 95.0, 1), narrow(3, 11.6, 95.0, 1);
    narrow(0, 1.145, 140.0, -1);
    static const int k_mcs[] = { -1, 0, 3, 5, 6, 8, 10 };
    static const double k_snr[] = { 2, 5, 8, 12, 16, 20, 26 };
    for (int mhz = 10; mhz <= 40; mhz *= 2) for (int i = 0; i < 7; i++) down(mhz, k_mcs[i], i % 2 ? 0x8c : 0, k_snr[i], 0.013 * i - 0.03, 0.17 * i, i % 3 == 0);
    for (int i = 0; i < 12; i++) assert(up(-9000.0 + 1700.0 * i, i % 2 ? 6.0 : 25.0, 100 + 150 * i, 900u + (uint32_t)i, 1));
    assert(up(-65000.0, 10.0, 300, 77u, 1) && up(65000.0, 10.0, 900, 78u, 1));
    int through = 0;
    for (int i = 0; i < 20; i++) through += up(0.0, -12.0, 500, 40u + (uint32_t)i, 0);
    assert(through == 0);
    printf("up: replies are read at 6 dB, with their carriers off, and not at -12 dB\n");
    return 0;
}
