/*
 * fpvos_join_threads_test.c: cmd_join() whole, with all its threads, for a thread sanitizer to watch (test/lane-a-tsan.sh).
 *
 * The receiver, the reader, the control thread, the decoder's thread and the session's status and files are the real ones. In place of the
 * radio is a thread-free stand-in for s2_bridge_stream_*(): it makes an air unit's 5 MHz bursts with the simulator's transmitter and channel
 * (test/sitl), hands over one slot a millisecond, and then slots of a wide link with an air unit's packets in them. It takes the
 * orders as the modem does, and checks them. Nothing here transmits: join runs without --live-tx, against samples in memory.
 *
 * Each case runs in a process of its own, for the join command ends with one. A case checks what came out besides the sanitizer's word:
 * the pictures, the orders' order, the kept samples, the recorded ring, the status file, the exit code.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#define _GNU_SOURCE
#undef NDEBUG
#include <assert.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "ar8030_dsp_rx.h"
#include "ar8030_osd_util.h"
#include "ar8030_stream_test_util.h"
#include "ar8030_tx.h"
#include "chan.h"
#include "fpvos_burst.h"
#include "fpvos_peek.h"
#include "fpvos_reply_loop.h"
#include "fpvos_rx.h"
#include "fpvos_session.h"
#include "fpvos_tx_cal.h"
#include "fpvos_view_internal.h"
#include "open8030_mac.h"
#include "s2_loader.h"
#include "video_out.h"

volatile sig_atomic_t g_stop;
static void on_signal(int s) { (void)s; fpvos_stop(); }
const char *fpvos_run_root(void) { return getenv("TG_RUN_ROOT"); }

static const uint8_t k_ground[4] = { 0x1a, 0x2b, 0x3c, 0x4d }, k_air[4] = { 0x12, 0x9e, 0x44, 0x07 };
#define STRIPS       3
#define RING         24
#define WARM_UP      60   /* slots of samples at the beginning of a duplex stream: the rhythm goes on, the receiver plans */
#define MIN_SLOTS    1200u
#define RUSH_MS      1200u /* longer than from one status line to the next */
#define BURST_CYCLE  5633963000ll /* ps */

/* what a case does with the duplex stream */
static struct {
    uint32_t ends_ms;    /* after so long, and MIN_SLOTS, SIGTERM; 0: the command ends by itself */
    uint32_t stop_ms;    /* the ring's stop file comes after so long, 0: never */
    uint32_t rush_ms;    /* from then on RUSH_MS of slots without a pause, more than the receiver can take, 0: never */
    uint32_t starts;     /* and after so many streams */
    int      strips;
    int      narrow;     /* the link stays at 5 MHz: samples only, and the receiver tells the modem again and again where the bursts are */
} g_case;

static uint64_t now_us(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

/* ---- the air unit: samples ---- */

/* (the simulator's own, without its clock and its threads: here they are real) */
uint32_t sim_rand(void) { static uint32_t r = 0x2545f491u; return r ^= r << 13, r ^= r >> 17, r ^= r << 5; }
double sim_uniform(void) { return sim_rand() / 4294967296.0; }

static uint32_t g_ms, g_ring_no;
static _Alignas(16) uint8_t g_slot[S2_FIQ_SLOT_BYTES]; /* one buffer for all slots, as the loader has it: it is the callback's until it returns */

static void put32(size_t at, uint32_t v) { memcpy(g_slot + at, &v, 4u); }

/* The next millisecond of bursts, as the radio delivers it, or as the DSP has resampled it. Word 4 counts them.
 * (What it works with is its own, and most of a slot's time: the sanitizer need not watch it. The slot it does) */
__attribute__((no_sanitize_thread)) static void samples_slot(int resampled) {
    enum { MORE = AR8030_SLOT_HIST, MOST = 15360 };
    static uint8_t block[2][SITL_BLOCK_MOST];
    static ar8030_cf x[MOST][4];
    static ar8030_ci16 y[MOST], out[AR8030_SLOT_OUT];
    static ar8030_slot_ddc ddc;
    static sim_t next = 300 * SIM_US;
    static uint32_t frame;
    if (!frame) {
        chan_usual();
        ar8030_slot_ddc_init(&ddc);
        for (int h = 0; h < 2; h++) for (int i = 0; i < SITL_BLOCK_MOST; i++) block[h][i] = (uint8_t)(i * 37 + h + (i >> 5));
    }
    const sim_t from = g_ms * SIM_MS;
    if (from > next) next += (from - next) / BURST_CYCLE * BURST_CYCLE; /* time went on without samples */
    for (; next < from + SIM_MS; next += BURST_CYCLE) {
        const air_burst b = { .at = next, .khz = 5839000, .dbm = 13, .mhz = 5, .mcs = 0, .block = { block[0], block[1] }, .frame = frame++ };
        chan_down(&b);
    }
    const double fs = resampled ? 11.2e6 : 15.36e6;
    const int n = resampled ? MORE + AR8030_SLOT_IN : MOST;
    chan_take(from - (resampled ? (sim_t)(MORE / fs * 1e12) : 0), fs, 5839500e3, n, x);
    const double up = 300.0 / pow(10.0, (13.0 - 70.0) / 20.0), hiss = chan_noise(fs) * 0.7071;
    for (int i = 0; i < n; i++)
        y[i] = (ar8030_ci16){ (int16_t)lround((x[i][0].re + hiss * chan_gauss()) * up), (int16_t)lround((x[i][0].im + hiss * chan_gauss()) * up) };
    if (resampled) ar8030_slot_ddc_run(&ddc, y + MORE, out);
    g_ms++;
    fpvos_rx_pack_slot(g_slot, g_ms, (g_ms & 0xfffu) << 20 | 5560u, 0, resampled ? NULL : y);
    if (resampled) {
        memcpy(g_slot + 64u, out, sizeof out);
        put32(28u, S2_FIQ_DDC_BYTES);
    }
    put32(16u, g_ring_no++);
}

/* ---- the air unit: packets of a wide link ---- */

static size_t beacon(uint8_t *b, unsigned slot0) {
    memset(b, 0, 64u);
    b[3] = 0x40u; b[4] = 1u; b[6] = b[7] = 15u;
    memcpy(b + 8, k_air, 4u);
    b[12] = (uint8_t)slot0; b[13] = (uint8_t)(slot0 >> 8);
    size_t n = 32u;
    if ((slot0 & 7u) == 5u) { /* it has taken us */
        b[28] = 1u;
        b[n] = 1u; b[n + 1] = (uint8_t)(slot0 >> 8);
        memcpy(b + n + 3, k_ground, 4u);
        n += 11u;
    } else {                  /* it waits for its ground */
        b[28] = 4u;
        b[n] = 1u;
        memcpy(b + n + 1, k_ground, 4u);
        n += 5u;
    }
    b[28] |= 8u;
    b[n++] = 1u; b[n++] = 0x50u;
    b[0] = (uint8_t)n;
    uint8_t c = 0u;
    for (size_t i = 0; i < n; i++) c = open8030_crc8_step((uint8_t)(c ^ b[i]));
    b[2] = c;
    return n;
}

#define PICTURE 700u /* bytes of a slice's filling */
static uint8_t filling(uint32_t no, uint32_t strip, uint32_t i) { return (uint8_t)(1u + (no * 7u + strip * 31u + i) % 250u); }

/* A record: a keyframe, or one strip of it. Picture and strip can be read back from the access unit: in_picture() */
static size_t record(uint8_t *out, uint32_t no, unsigned strip, unsigned strips) {
    static const uint8_t k_head[] = { 0, 0, 0, 1, 32u << 1, 1, 0x0c, 0, 0, 0, 1, 19u << 1, 1, 0x80 };
    uint8_t *h = out + 3;
    const uint32_t len = (uint32_t)sizeof k_head + 4u + PICTURE;
    memset(out, 0, 3u);
    out[2] = 1u;
    ar8030_test_write_header(h, len, (uint16_t)no, 0u, strips > 1u ? (uint8_t)(AR8030_SLICE_STRIP | (strip + 1u == strips ? AR8030_SLICE_LAST : AR8030_SLICE_MORE) | strip) : 0u);
    h[AR8030_REC_FPS] = 60u;
    h[AR8030_REC_WIDTH] = 1920u & 0xffu; h[AR8030_REC_WIDTH + 1] = 1920u >> 8;
    h[AR8030_REC_HEIGHT] = 1080u & 0xffu; h[AR8030_REC_HEIGHT + 1] = 1080u >> 8;
    h[AR8030_REC_TAG] = 'K';
    h[AR8030_REC_FEATURES] = AR8030_FEATURE_TIMES;
    h[AR8030_REC_PTS + 1] = (uint8_t)no; h[AR8030_REC_PTS + 2] = (uint8_t)(no >> 8);
    ar8030_test_header_checksum(h);
    uint8_t *p = h + AR8030_REC_HEADER_LEN;
    memcpy(p, k_head, sizeof k_head);
    p += sizeof k_head;
    *p++ = (uint8_t)(0x10u + strip);
    for (int i = 0; i < 3; i++) *p++ = (uint8_t)(0x10u | (no >> (4 * i) & 15u));
    for (uint32_t i = 0; i < PICTURE; i++) *p++ = filling(no, strip, i);
    memcpy(p, "\xee\x29\x55\x9f", 4u);
    return (size_t)(p + 4 - out);
}

/* The picture's number, having checked that all of its bytes are its own */
static uint32_t in_picture(const uint8_t *au, size_t len, uint32_t strip) {
    size_t at = 0;
    while (at + 4u < len && !(au[at] == 0 && au[at + 1] == 0 && au[at + 2] == 1 && au[at + 3] == 19u << 1)) at++;
    const uint8_t *p = au + at + 6u;
    assert(at + 6u + 4u + PICTURE <= len && p[0] == 0x10u + strip);
    const uint32_t no = (p[1] & 15u) | (p[2] & 15u) << 4 | (p[3] & 15u) << 8;
    for (uint32_t i = 0; i < PICTURE; i++) assert(p[4 + i] == filling(no, strip, i));
    return no;
}

static size_t osd_screen(uint8_t *out, uint32_t no) {
    uint8_t dp[16] = { 0x35u, 0u, 0u, 7u, (uint8_t)(no % 20u), 5u, 0u, 'F', 'P', 'V' }, msp[64];
    return test_tel_type2(out, msp, test_msp_osd_pack(msp, dp, 10u)) + 1u;
}

/* The inverse of ar8030_words_bits() */
static void words_pack(const uint8_t *data, int rate, int pairs, uint8_t *packed) {
    const int bits = AR8030_LDPC_N - ar8030_ldpc_checks((ar8030_ldpc_rate)rate), from = bits / 16, to = (from + 15) / 16;
    for (int p = 0; p < pairs; p++, packed += to * 64) {
        uint16_t w[7 * 32] = { 0 };
        for (int q = 0; q < from; q++) {
            const int row = q % to, bit = 16 - (from - row + to - 1) / to + q / to;
            for (int i = 0; i < 16; i++) {
                w[row * 32 + 2 * i] |= (uint16_t)(data[p * bits + q * 16 + i] << bit);
                w[row * 32 + 2 * i + 1] |= (uint16_t)(data[(p + pairs) * bits + q * 16 + i] << bit);
            }
        }
        memcpy(packed, w, (size_t)to * 64u);
    }
}

static uint32_t kept_word(uint32_t seq, uint32_t i) { return seq * 2654435761u + i * 40503u; }

/* Half a burst at MCS 6 and 40 MHz, as the DSP and the bridge leave it. Every sixteenth has samples for the session's file (fpvos_peek.h) */
static void wide_slot(uint32_t n) {
    enum { PAIRS = 16, PARTS = 8, BITS = 2 * PAIRS * (AR8030_LDPC_N / 2), BYTES = BITS / 8, PART = BYTES / PARTS, HEAD = 5, BODY = PART - HEAD - 2 };
    static uint8_t raw[BYTES], packet[PARTS * BODY], bits[BITS], white[BITS];
    static uint8_t seq;
    static uint32_t picture;
    if (!white[0] && !white[1] && !white[2] && !white[3]) ar8030_data_scrambler(white, sizeof white);

    /* the packet: an idle one with the air unit's control message, or video and now and then the OSD */
    size_t len;
    memset(packet, 0, sizeof packet);
    packet[0] = OPEN8030_MAC_MAGIC;
    if (n < 8u || n % 32u == 0u) {
        const size_t b = beacon(packet + 8, n < 4u ? 1u : 0x4205u);
        packet[4] = seq;
        packet[6] = (uint8_t)b;
        len = 8u + ((b + 3u) & ~(size_t)3u);
    } else {
        static uint8_t body[2][4096];
        size_t size[2] = { 0u, 0u };
        packet[4] = seq++;
        packet[7] = 2u;
        for (unsigned k = 0; k < (g_case.strips ? STRIPS : 1u); k++) size[0] += record(body[0] + size[0], picture, k, g_case.strips ? STRIPS : 1u);
        picture++;
        size[1] = osd_screen(body[1], n);
        len = 16u;
        for (int i = 0; i < 2; i++) {
            const uint32_t d = (i ? 3u : 4u) | (uint32_t)size[i] << 12;
            memcpy(packet + 8 + 4 * i, &d, 4u);
            assert(len + size[i] <= sizeof packet);
            memcpy(packet + len, body[i], size[i]);
            len += size[i];
        }
    }
    const uint16_t crc = open8030_crc16(packet, 8u + 4u * packet[7]); /* (bytes 2 and 3 are 0 yet) */
    packet[2] = (uint8_t)crc; packet[3] = (uint8_t)(crc >> 8);

    memset(raw, 0, sizeof raw);
    for (unsigned k = 0; k < PARTS; k++) {
        uint8_t *p = raw + k * PART;
        p[0] = (uint8_t)(len >> 8); p[1] = (uint8_t)len;
        memcpy(p + HEAD, packet + k * BODY, BODY);
        const uint16_t c = open8030_crc16(p, PART - 2u);
        p[PART - 2] = (uint8_t)(c >> 8); p[PART - 1] = (uint8_t)c;
    }
    for (int i = 0; i < BITS; i++) bits[i] = (uint8_t)((raw[i >> 3] >> (7 - (i & 7)) & 1u) ^ white[i]);

    memset(g_slot, 0, sizeof g_slot);
    g_ms++;
    put32(0u, g_ms); put32(4u, S2_FIQ_MAGIC); put32(8u, g_ms); put32(12u, (g_ms & 0xfffu) << 20 | 5560u);
    put32(20u, 1u);     /* bursts taken */
    put32(24u, 40u);    /* MHz */
    put32(28u, S2_FIQ_BURST_BYTES);
    put32(64u + 4u * FPVOS_BURST_RATE, FPVOS_PEEK_RATE);
    put32(64u + 4u * (FPVOS_BURST_HEAD + FPVOS_BURST_H_RATE), 1u);
    put32(64u + 4u * (FPVOS_BURST_HEAD + FPVOS_BURST_H_HALF), n & 1u);
    put32(64u + 4u * (FPVOS_BURST_HEAD + FPVOS_BURST_H_PAIRS), PAIRS);
    words_pack(bits, AR8030_LDPC_R12, PAIRS, g_slot + 64u + FPVOS_BURST_BITS);
    if (n % 16u == 15u) {
        for (uint32_t i = 1u; i < FPVOS_PEEK_INFO + FPVOS_PEEK_SAMPLES; i++) put32(64u + 4u * (FPVOS_PEEK_AT + i), kept_word(g_ms, i));
        put32(64u + 4u * FPVOS_PEEK_AT, FPVOS_PEEK_MAGIC ^ g_ms);
    }
}

/* The last slot under the next number: more come than the receiver can take */
static void same_again(void) {
    g_ms++;
    put32(0u, g_ms); put32(8u, g_ms); put32(12u, (g_ms & 0xfffu) << 20 | 5560u);
    put32(S2_FIQ_SLOT_BYTES - 4u, g_ms);
}

/* ---- the modem ---- */

static struct {
    uint32_t said, taken;                /* orders about the replies: the last number that came, and that the slots report */
    uint32_t says, again, turns, bins, last_bin, anchors, gains, low_gain, back, hb, starts;
} g_modem;

static void telemetry(void) {
    static uint32_t fires;
    fires++;
    put32(S2_FIQ_TLM_OFF + 4u, (g_ms & 0xfffu) * 122880u);  /* the next reply */
    put32(S2_FIQ_TLM_OFF + 16u, fires);
    put32(S2_FIQ_TLM_OFF + 56u, 0x31535854u);               /* enabled */
    put32(S2_FIQ_SAY_OFF, FPVOS_SAY_REPORT(g_modem.taken, g_ms & 0xffu, g_ms >> 9 & 0xffu));
    put32(S2_FIQ_RATE_OFF, FPVOS_RATE_REPORT(g_ms >> 9 & 3u, g_ms >> 9 & 3u, g_ms >> 6, 1u));
    put32(S2_FIQ_KEYS_OFF, g_ms >> 10 & 0xffu);
    put32(S2_FIQ_WIDTH_OFF, 40u | 20u << 8 | (g_ms >> 10) << 24);
    put32(S2_FIQ_PWR_OFF, 20u + (g_ms >> 10 & 3u));
    for (uint32_t a = 0; a < 2u; a++) put32(S2_FIQ_RXGAIN_OFF + 4u * a, 1u << 31 | (g_ms >> 4 & 31u) << 24);
    put32(S2_FIQ_COMB_OFF, g_ms & 0x7fffu);
    put32(S2_FIQ_CORRECT_OFF, g_ms * 100u);
    put32(S2_FIQ_CORRECT_OFF + 4u, (g_ms & 0xfffu) << 20 | (g_ms * 3u & 0xfffffu));
    put32(S2_FIQ_SLOT_BYTES - 4u, g_ms);
}

static void take(const s2_duplex_pkt *p) {
    assert(p->len <= S2_DUPLEX_MAX_CHUNK);
    switch (p->op) {
    case S2_DUPLEX_OP_SAY: {
        const uint32_t no = p->a0 >> 16;
        if (no == g_modem.said) {
            g_modem.again++;
        } else {
            assert(no == ((g_modem.said + 1u) & 0xffffu) && g_modem.taken == g_modem.said); /* one at a time, none left out */
        }
        if (p->len) assert(((const uint32_t *)p->data)[FPVOS_LOOP_WORDS] == fpvos_loop_check(p->a0, p->data));
        g_modem.said = no;
        g_modem.says++;
        break;
    }
    case S2_DUPLEX_OP_TURN: {
        uint32_t d[FPVOS_ORDER_WORDS];
        assert(p->len == sizeof d && p->data);
        memcpy(d, p->data, sizeof d);
        assert(d[FPVOS_ORDER_PERIOD] != 0u);
        g_modem.turns++;
        break;
    }
    case S2_DUPLEX_OP_BINS:
        assert(p->a0 == 0u || (int32_t)(p->a0 - g_modem.last_bin) > 0); /* the receiver's plans, in the order in which it made them */
        if (p->a0) g_modem.last_bin = p->a0, g_modem.bins++;
        break;
    case S2_DUPLEX_OP_ANCHOR:
        assert(p->a0 < AR8030_BB28_PERIOD_TICKS);
        g_modem.anchors++;
        break;
    case S2_DUPLEX_OP_RXGAIN: /* the control thread's, FPVOS_FADE: down, then back */
        assert(p->a1 == 43u || p->a1 == S2_RXGAIN_AUTO);
        g_modem.gains++;
        if (p->a1 == 43u) g_modem.low_gain++;
        else if (g_modem.low_gain) g_modem.back++;
        break;
    case S2_DUPLEX_OP_HB: g_modem.hb++; break;
    case S2_DUPLEX_OP_WRITE: case S2_DUPLEX_OP_WIDE: break;
    default: assert(!"an order the modem does not know");
    }
}

int __wrap_s2_radio_load_volatile(const s2_load_plan *p, const volatile int *stop) { (void)p; (void)stop; return 0; }
int __wrap_s2_radio_stock(int wait) { (void)wait; return 0; }
int __wrap_s2_bridge_tune_5g(uint32_t mhz, uint32_t bw, s2_rx_stats *out, int ms) { (void)mhz; (void)bw; (void)out; (void)ms; return 0; }
uint32_t __wrap_s2_bridge_dsp_maps(const uint32_t *maps, size_t words) { (void)maps; (void)words; return g_case.narrow ? 0u : 0x73000000u; }
uint32_t __wrap_s2_bridge_burst_sym0(const uint32_t *row, size_t words) { (void)row; (void)words; return 0x73000000u; }
int __wrap_s2_bridge_tx_stage_at(uint32_t to, const void *data, size_t len, int ms) { (void)to; (void)data; (void)len; (void)ms; return 0; }
int __wrap_s2_bridge_sched_ready(uint32_t slot, uint32_t seq, s2_sched_tlm *out, int ms) { (void)slot; (void)seq; (void)out; (void)ms; return 0; }
int __wrap_s2_bridge_sched_stop(s2_sched_tlm *out, int ms) { (void)out; (void)ms; return 0; }
int __wrap_s2_bridge_sched_config(const s2_sched_cfg *c, s2_sched_tlm *out, int ms) {
    (void)out; (void)ms;
    assert(!(c->flags & S2_SCHED_F_LIVE)); /* nothing here may ask for the transmitter */
    return 0;
}
int __wrap_s2_bridge_sched_start(uint32_t tx, uint32_t frac, uint32_t seq, s2_sched_tlm *out, int ms) {
    (void)tx; (void)frac; (void)seq; (void)out; (void)ms;
    g_modem.said = g_modem.taken = 0u; /* it begins anew */
    g_modem.starts++;
    return 0;
}
int __wrap_s2_bridge_tx_info(s2_tx_info *out, int ms) {
    (void)ms;
    memset(out, 0, sizeof *out);
    out->bb_now = (g_ms & 0xfffu) << 20;
    return 0;
}

/* The lock phase: samples */
int __wrap_s2_bridge_stream_fiq_cb(uint32_t ant, uint32_t n, s2_fiq_slot_cb cb, void *ctx, const volatile int *stop, uint32_t *got, int ms) {
    (void)ant; (void)ms;
    const int breaks = getenv("TEST_BREAKS") != NULL;
    for (*got = 0; *got < n && !__atomic_load_n(stop, __ATOMIC_ACQUIRE); ++*got) {
        if (breaks && *got == 190u) return -1; /* with slots still waiting for the receiver */
        if (breaks && *got >= 40u) same_again();
        else samples_slot(0);
        put32(S2_FIQ_SLOT_BYTES - 4u, g_ms);
        if (cb(g_slot, ctx) != 0) break;
    }
    return 0;
}

int __wrap_s2_bridge_stream_duplex(uint32_t ant, uint32_t n, s2_fiq_slot_cb cb, void *ctx, s2_duplex_pull_cb pull, void *pull_ctx, const volatile int *stop,
                                   uint32_t *got, int ms) {
    (void)ant; (void)ms;
    static uint32_t wide, slots;
    static uint64_t t0;
    uint64_t due = now_us();
    if (!t0) t0 = due;
    uint32_t left_out = 0u;
    for (*got = 0; *got < n && !__atomic_load_n(stop, __ATOMIC_ACQUIRE); ++*got) {
        /* samples now and then all the time, for the ring */
        const uint64_t at = (now_us() - t0) / 1000u;
        const int rush = g_case.rush_ms && wide > 100u && at >= g_case.rush_ms && at < g_case.rush_ms + RUSH_MS;
        if (rush) same_again();
        else if (g_case.narrow || *got < WARM_UP || *got % 4u == 0u) samples_slot(1);
        else wide_slot(wide++);
        telemetry();
        if (cb(g_slot, ctx) != 0) break;
        /* An order counts as taken with the next slot; every 64th only 25 ms later, so that it comes again */
        if (g_modem.said % 64u != 63u || ++left_out > 25u) g_modem.taken = g_modem.said, left_out = 0u;
        for (int k = 0; k < 4; k++) {
            s2_duplex_pkt p = { 0 };
            if (!pull(pull_ctx, &p)) break;
            take(&p);
        }
        const uint64_t ran = now_us() - t0;
        slots++;
        if (g_case.stop_ms && ran >= g_case.stop_ms * 1000u && slots >= MIN_SLOTS / 2u) {
            g_case.stop_ms = 0u;
            char path[320];
            snprintf(path, sizeof path, "%s.stop", getenv("FPVOS_JOIN_RING"));
            const int fd = open(path, O_WRONLY | O_CREAT, 0600);
            assert(fd >= 0 && close(fd) == 0);
        }
        if (g_case.ends_ms && ran >= g_case.ends_ms * 1000u && slots >= MIN_SLOTS && g_modem.starts >= g_case.starts) assert(raise(SIGTERM) == 0);
        if (rush) {
            if (*got % 16u == 0u) usleep(500);
            continue;
        }
        due += 1000u;
        const uint64_t now = now_us();
        if (now < due) usleep((useconds_t)(due - now));
        else due = now; /* a slow machine: no rush after it */
    }
    return 0;
}

/* ---- the rest of the goggles ---- */

static uint8_t *image(size_t *len) { *len = 16u; return calloc(1u, 16u); }
uint8_t *fpvos_load_ap_image(size_t *len) { return image(len); }
uint8_t *fpvos_load_l1c_image(size_t *len) { return image(len); }
uint8_t *fpvos_load_cp_image(size_t *len) { *len = 0u; return NULL; }
int fpvos_dsp_image_load(void) { return 0; }
int fpvos_burst_image_load(int m) { (void)m; return 0; }
int fpvos_tx_cal_run(uint8_t lane, int32_t gain, int verbose, fpvos_tx_cal_result *out) { (void)lane; (void)gain; (void)verbose; (void)out; abort(); }
void fpvos_tx_fmt_reject(uint32_t rej, char *buf, size_t cap) { (void)rej; (void)buf; (void)cap; abort(); }

int fpvos_tx_parse_region(const char *s, uint32_t *blk, int *is_auto, char cc[4]) { (void)s; *blk = 1u; *is_auto = 1; memset(cc, 0, 4u); return 0; }

/* The decoder: slower than the receiver at times. It checks each picture after its work, when the receiver has long gone on */
struct fpvos_video_out { pthread_mutex_t mu; uint32_t pictures, last, joined; uint64_t pts; int timed; };
static fpvos_video_out g_video = { .mu = PTHREAD_MUTEX_INITIALIZER };

static int decode(fpvos_video_out *v, unsigned strip, const uint8_t *au, size_t len, uint64_t pts, int last) {
    usleep(v->pictures % 200u == 199u ? 30000u : 100u);
    const uint32_t no = in_picture(au, len, strip);
    pthread_mutex_lock(&v->mu);
    if (v->pictures) assert(((no - v->last) & 0xfffu) < 0x800u); /* never back */
    if (v->pictures && !strip) assert(no != v->last);
    v->last = no;
    v->pictures++;
    if (last) v->joined++, v->pts = pts, v->timed = 1;
    pthread_mutex_unlock(&v->mu);
    return 0;
}
fpvos_video_out *fpvos_video_open(int codec, int w, int h, int hide, int strips) { (void)hide; assert(codec == FPVOS_CODEC_HEVC && w == 1920 && h == 1080 && strips == (g_case.strips ? STRIPS : 1)); return &g_video; }
void fpvos_video_show_ui(fpvos_video_out *v, int show) { (void)v; (void)show; }
int fpvos_video_submit_au(fpvos_video_out *v, const uint8_t *au, size_t len, uint64_t pts) { assert(!g_case.strips); return decode(v, 0u, au, len, pts, 1); }
int fpvos_video_submit_strip(fpvos_video_out *v, unsigned k, unsigned overlap, const uint8_t *au, size_t len, uint64_t pts) {
    (void)overlap;
    assert(g_case.strips);
    return decode(v, k, au, len, pts, k + 1u == STRIPS);
}
int fpvos_video_strips_failed(const fpvos_video_out *v) { (void)v; return 0; }
uint32_t fpvos_video_strips_joined(const fpvos_video_out *cv) {
    fpvos_video_out *v = (fpvos_video_out *)cv;
    pthread_mutex_lock(&v->mu);
    const uint32_t n = v->joined;
    pthread_mutex_unlock(&v->mu);
    return n;
}
void fpvos_video_close(fpvos_video_out *v) { (void)v; }
void fpvos_video_stats(const fpvos_video_out *cv, uint32_t *decoded, uint32_t *pushed, uint32_t *skipped, uint32_t *errors) {
    const uint32_t n = fpvos_video_strips_joined(cv);
    if (decoded) *decoded = n;
    if (pushed) *pushed = n;
    if (skipped) *skipped = 0u;
    if (errors) *errors = 0u;
}
int fpvos_video_follow(fpvos_video_out *v, unsigned fps) { (void)v; (void)fps; return 0; }
void fpvos_video_lead_camera(fpvos_video_out *v, double hz) { (void)v; (void)hz; }
uint32_t fpvos_video_lead(fpvos_video_out *v, uint32_t *period, uint32_t *anchor) { (void)v; *period = *anchor = 0u; return 0u; }
void fpvos_video_captured(fpvos_video_out *v, uint64_t pts, uint64_t at) { (void)v; (void)pts; (void)at; }
int fpvos_video_timing(fpvos_video_out *v, uint64_t *pts, uint32_t *decoder, uint32_t *panel) {
    pthread_mutex_lock(&v->mu);
    const int some = v->timed;
    *pts = v->pts, *decoder = 1000u, *panel = 1000u;
    v->timed = 0;
    pthread_mutex_unlock(&v->mu);
    return some;
}

/* ---- the cases ---- */

static char g_dir[200];
static const char *in_dir(const char *name) {
    static char path[4][300];
    static int k;
    k = (k + 1) % 4;
    snprintf(path[k], sizeof path[k], "%s/%s", g_dir, name);
    return path[k];
}

static void write_file(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    assert(f && fputs(text, f) >= 0 && fclose(f) == 0);
}

static char *read_file(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) { fprintf(stderr, "%s is not there\n", path); abort(); }
    char *text = calloc(1u, 1u << 20);
    assert(text);
    (void)!fread(text, 1u, (1u << 20) - 1u, f);
    fclose(f);
    return text;
}

static void need(const char *text, const char *what) {
    if (strstr(text, what)) return;
    fprintf(stderr, "\"%s\" is not in:\n%.6000s\n", what, text);
    abort();
}

/* The recorded slots: whole, and none left out between two of them. Returns the first one's number */
static uint32_t check_ring(void) {
    static uint8_t slot[S2_FIQ_SLOT_BYTES];
    uint32_t w[8], tail, n = 0u, last = 0u;
    FILE *f = fopen(getenv("FPVOS_JOIN_RING"), "rb");
    assert(f);
    for (; fread(slot, 1u, sizeof slot, f) == sizeof slot; n++) {
        memcpy(w, slot, sizeof w);
        memcpy(&tail, slot + sizeof slot - 4u, 4u);
        assert(w[0] == tail && w[7] == S2_FIQ_DDC_BYTES);
        assert(!n || w[4] == last + 1u);
        last = w[4];
    }
    fclose(f);
    assert(n == RING);
    return last + 1u - RING;
}

/* samples.bin, as join_peek_write() makes it */
static void check_kept(void) {
    static uint32_t w[FPVOS_PEEK_FILE / 4];
    uint32_t n = 0u, last = 0u;
    FILE *f = fopen(in_dir("fpvos/samples.bin"), "rb");
    assert(f);
    for (; fread(w, 1u, sizeof w, f) == sizeof w; n++) {
        assert(w[0] > last && w[7] == S2_FIQ_BURST_BYTES && w[3] <= 1u && w[16 + FPVOS_PEEK_AT] == (FPVOS_PEEK_MAGIC ^ w[0]));
        for (uint32_t i = 1u; i < FPVOS_PEEK_INFO + FPVOS_PEEK_SAMPLES; i++) assert(w[16u + FPVOS_PEEK_AT + i] == kept_word(w[0], i));
        last = w[0];
    }
    fclose(f);
    assert(n >= 10u);
}

static void check_orders(void) {
    printf("modem: %u orders about replies, %u again, turns %u, blocks %u, anchors %u, gains %u, down %u, back %u, heartbeats %u\n", g_modem.says, g_modem.again,
           g_modem.turns, g_modem.bins, g_modem.anchors, g_modem.gains, g_modem.low_gain, g_modem.back, g_modem.hb);
    assert(g_modem.says > 50u && g_modem.turns >= 1u && g_modem.low_gain >= 1u && g_modem.back >= 1u);
}

static int join(const char *a, const char *b) {
    char assets[260];
    snprintf(assets, sizeof assets, "--assets=%s", g_dir);
    char *av[10] = { (char *)"x", (char *)"join", (char *)"--session", assets, (char *)"--no-seek", (char *)"--channel=15", (char *)a, (char *)b, NULL };
    const char *why = NULL;
    assert(fpvos_radio_claim(&why) == 0);
    fpvos_session_status_on();
    assert(fpvos_unit_done(k_air) == 0); /* the settings are this air unit's already */
    return cmd_join(b ? 8 : a ? 7 : 6, av);
}

/* A flight: login, pictures in strips, orders, a ring that is written while slots come, samples kept, SIGTERM */
static void flight(void) {
    g_case.ends_ms = 4500u, g_case.stop_ms = 2000u, g_case.strips = 1;
    write_file(in_dir("settings"), "strips=3\n");
    setenv("FPVOS_FADE", "700:0", 1);
    assert(join("--video=1920x1080@60", "--width=auto:40") == FPVOS_END_STOPPED);
    check_orders();
    (void)check_ring();
    check_kept();
    assert(g_video.joined > 100u);
    char *s = read_file(in_dir("fpvos/status"));
    need(s, "value=CH 15"), need(s, "detail=Video"), need(s, "short=Video");
    free(s);
}

/* Whole pictures; the ring begins by itself when blocks fail, and is full a moment later, both while slots come: it keeps the first ones. Then the
 * receiver falls behind, and what it cannot take is counted */
static void bad_blocks(void) {
    g_case.ends_ms = 5000u, g_case.rush_ms = 3000u;
    write_file(in_dir("settings"), "strips=Off\n");
    setenv("FPVOS_FADE", "700:0", 1);
    setenv("FPVOS_JOIN_RING_BAD", "0", 1); /* 0 %: with the first second's blocks */
    assert(join(NULL, NULL) == FPVOS_END_STOPPED);
    check_orders();
    assert(check_ring() > WARM_UP);
    assert(g_video.pictures > 100u);
}

/* Short streams: the control thread ends and starts again with each, the receiver and the decoder go on */
static void epochs(void) {
    g_case.ends_ms = 3000u, g_case.starts = 4u;
    write_file(in_dir("settings"), "strips=Off\n");
    setenv("FPVOS_FADE", "300:0", 1);
    setenv("FPVOS_JOIN_EPOCH", "600", 1);
    unsetenv("FPVOS_JOIN_RING");
    assert(join(NULL, NULL) == FPVOS_END_STOPPED);
    check_orders();
    assert(g_modem.starts >= 4u && g_video.pictures > 100u);
}

/* --seconds=: the control thread ends it all */
static void seconds(void) {
    write_file(in_dir("settings"), "strips=Off\n");
    unsetenv("FPVOS_JOIN_RING");
    assert(join("--seconds=2", NULL) == FPVOS_END_STOPPED && g_modem.starts == 1u);
}

/* A 5 MHz link of which only samples come: the receiver's orders go to the modem all the time, the control thread corrects when the replies are due */
static void narrow(void) {
    g_case.ends_ms = 4000u, g_case.narrow = 1;
    write_file(in_dir("settings"), "strips=Off\n");
    setenv("FPVOS_FADE", "700:0", 1);
    assert(join(NULL, NULL) == FPVOS_END_STOPPED);
    check_orders();
    assert(g_modem.bins >= 10u && g_modem.anchors >= 1u);
    (void)check_ring();
}

/* The radio fails while the receiver still has slots to go through */
static void breaks(void) {
    write_file(in_dir("settings"), "");
    setenv("TEST_BREAKS", "1", 1);
    unsetenv("FPVOS_JOIN_RING");
    assert(join(NULL, NULL) == FPVOS_END_STREAM);
}

static const struct { const char *name; void (*run)(void); const char *log[6]; } k_case[] = {
    { "flight", flight, { "took us", "keeping samples in", "ring (stop file): wrote", "LINK", "join: wide: 40 MHz", "join: fade ends" } },
    { "bad blocks", bad_blocks, { "took us", "recording", "slots, to be written at the end", "ring (exit): wrote 24 of 24 slots", "LINK", NULL } },
    { "epochs", epochs, { "took us", "join: done epochs=", NULL } },
    { "seconds", seconds, { "join: done epochs=1 ", NULL } },
    { "narrow", narrow, { "LINK", "ring (exit): wrote", "corrected", NULL } },
    { "breaks", breaks, { "stream BROKEN", NULL } },
};

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    for (size_t i = 0; i < sizeof k_case / sizeof k_case[0]; i++) {
        if (argc > 1 && strcmp(argv[1], k_case[i].name) != 0) continue;
        snprintf(g_dir, sizeof g_dir, "%s/fpvos_join_XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
        assert(mkdtemp(g_dir));
        assert(mkdir(in_dir("fpvos"), 0700) == 0);
        setenv("TG_RUN_ROOT", g_dir, 1);
        setenv("TG_DATA_DIR", g_dir, 1);
        setenv("FPVOS_SETTINGS", in_dir("settings"), 1);
        setenv("FPVOS_TGD", "/bin/true", 1);
        setenv("FPVOS_JOIN_RING", in_dir("ring.bin"), 1);
        char n[16];
        snprintf(n, sizeof n, "%d", RING);
        setenv("FPVOS_JOIN_RING_N", n, 1);
        write_file(in_dir("pair"), "ground 1a2b3c4d\nair 129e4407\n");
        fflush(NULL);
        const uint64_t t0 = now_us();
        const pid_t pid = fork();
        assert(pid >= 0);
        if (pid == 0) {
            assert(freopen(in_dir("log"), "w", stdout));
            setvbuf(stdout, NULL, _IOLBF, 0);
            signal(SIGTERM, on_signal);
            k_case[i].run();
            exit(0); /* (not _exit(): the sanitizer speaks up here) */
        }
        int st = 0;
        assert(waitpid(pid, &st, 0) == pid);
        char *log = read_file(in_dir("log"));
        if (st != 0) {
            fprintf(stderr, "case \"%s\" ended with status 0x%x; its log ends:\n%s\n", k_case[i].name, st, strlen(log) > 4000u ? log + strlen(log) - 4000u : log);
            return 1;
        }
        for (int k = 0; k < 6 && k_case[i].log[k]; k++) need(log, k_case[i].log[k]);
        if (k_case[i].run == bad_blocks) assert(!strstr(log, " rxq_ovf=0 "));
        free(log);
        char cmd[260];
        snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_dir);
        assert(system(cmd) == 0);
        printf("join threads: %s: OK, %u ms\n", k_case[i].name, (unsigned)((now_us() - t0) / 1000u));
    }
    return 0;
}
