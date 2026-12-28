/*
 * ota_fuzz.c — deterministic fuzz of the parsers of what comes over the air, to run with ASan and UBSan.
 *
 * Random bytes alone never get past a magic or a CRC, so each input is built as a well formed message with random
 * fields, then sometimes damaged or cut short. Every input is handed over in a heap block of exactly its length, so that
 * a read past its end is seen. The counts at the end fail the run if a parser was never got into.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ar8030_osd.h"
#include "ar8030_stream.h"
#include "fpvos_link.h"
#include "fpvos_sps.h"
#include "open8030_dev.h"
#include "open8030_mac.h"

#define ROUNDS 20000u

static uint32_t g_rng;
static const uint8_t k_ground[4] = { 0xaa, 0xbb, 0xcc, 0xdd };
static const uint8_t k_air[4] = { 0x11, 0x22, 0x33, 0x44 };

static struct {
    unsigned mac, full, compact, port0, ext, tail, heard, records, strips, aus, screens, reports, infos, sps;
} g_hit;

static uint32_t rnd(uint32_t n) { /* 0..n-1 */
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng % n;
}

static void fill(uint8_t *b, size_t n) {
    for (size_t i = 0; i < n; i++) b[i] = (uint8_t)rnd(256);
}

static void le16w(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8); }
static void le32w(uint8_t *p, uint32_t v) { le16w(p, v), le16w(p + 2, v >> 16); }

/* Sometimes flip a few bytes and cut it short: returns the new length, at least 1 */
static size_t damage(uint8_t *b, size_t n) {
    if (!rnd(4))
        for (unsigned k = 1u + rnd(4); k; k--) b[rnd((uint32_t)n)] = (uint8_t)rnd(256);
    if (!rnd(4)) n = 1u + rnd((uint32_t)n);
    return n;
}

static uint8_t *exact(const uint8_t *b, size_t n) {
    uint8_t *p = malloc(n);
    assert(p);
    memcpy(p, b, n);
    return p;
}

static volatile unsigned g_sink;
static void touch(const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; i++) g_sink += p[i];
}

/* TLVs behind an AP control message: a bitmap, then what it says follows */
static size_t make_ap_ext(uint8_t *b) {
    const uint32_t bmp = rnd(8) ? rnd(16) : rnd(256);
    size_t n = 4;
    le32w(b, bmp);
    for (unsigned bit = 0; bit < 4; bit++) {
        if (!(bmp >> bit & 1u)) continue;
        const unsigned cnt = rnd(12), bytes = bit == 2 ? cnt * 4u : cnt;
        b[n++] = (uint8_t)(rnd(8) ? cnt : rnd(256));
        if (bit == 2 && cnt && rnd(2)) {
            fill(b + n, bytes);
            memcpy(b + n, k_ground, 4);
        } else fill(b + n, bytes);
        n += bytes;
    }
    return n;
}

static size_t make_ap_full(uint8_t *b) {
    fill(b, 200);
    if (rnd(4)) memcpy(b + 8, k_air, 4);
    le16w(b + 12, (rnd(2) ? 1u : 5u) | (rnd(2) << 3));
    size_t n = 28 + make_ap_ext(b + 28);
    if (rnd(2)) { /* the offer of slot 5: our address at byte 35 */
        le32w(b + 28, 1u);
        b[32] = 1u;
        memcpy(b + 35, k_ground, 4);
        n = 43 + rnd(20);
    }
    if (n < 32) n = 32;
    b[0] = (uint8_t)(rnd(8) ? n : rnd(256));
    b[2] = 0;
    const size_t covered = b[0] <= n ? b[0] : n;
    b[2] = open8030_crc8_update(0u, b, covered);
    return n;
}

static size_t make_ap_compact(uint8_t *b) {
    fill(b, 6);
    b[0] = open8030_crc8_update(0u, b + 1, 5u);
    return 6;
}

static size_t make_mac(uint8_t *b, size_t cap) {
    uint8_t out[256];
    size_t outlen = 0;
    if (rnd(4)) outlen = rnd(4) ? make_ap_full(out) : make_ap_compact(out);
    else if (rnd(2)) fill(out, outlen = rnd(64));
    const unsigned count = rnd(8) ? rnd(4) : rnd(20);
    const size_t hdr = 8u + 4u * count, aligned = (outlen + 3u) & ~(size_t)3u;
    fill(b, cap);
    b[0] = OPEN8030_MAC_MAGIC, b[1] = 0;
    b[6] = (uint8_t)(rnd(8) ? outlen : rnd(256));
    b[7] = (uint8_t)count;
    size_t pos = hdr + aligned;
    for (unsigned i = 0; i < count; i++) {
        const uint32_t plen = rnd(8) ? rnd(100) : rnd(1u << 20);
        le32w(b + 8 + 4 * i, plen << 12 | rnd(4096));
        pos += plen;
    }
    memcpy(b + hdr, out, outlen);
    b[2] = b[3] = 0;
    const uint16_t crc = open8030_crc16(b, hdr);
    le16w(b + 2, crc);
    size_t n = pos < cap ? pos : cap;
    if (!rnd(8)) n = 1u + rnd((uint32_t)cap);
    return n;
}

static void fuzz_control(void) {
    uint8_t b[2048];
    open8030_dev_fsm fsm;
    fpvos_link link;
    open8030_dev_init(&fsm, k_ground, 15u, 0);

    for (unsigned r = 0; r < ROUNDS; r++) {
        size_t n = damage(b, make_mac(b, sizeof b));
        uint8_t *p = exact(b, n);
        open8030_mac_packet mp;
        if (open8030_mac_parse(p, n, &mp) == 0) {
            g_hit.mac++;
            assert(mp.wire_len <= n);
            touch(mp.outband, mp.outband ? mp.outband_len : 0);
            for (unsigned i = 0; i < mp.payload_count; i++) touch(mp.payloads[i].data, mp.payloads[i].length);
            fpvos_link_init(&link, k_ground, 15u, (int)rnd(2), 1u);
            link.have_air = (int)rnd(2);
            memcpy(link.air, k_air, 4);
            link.login = (int)rnd(2);
            if (fpvos_link_heard(&link, &mp)) g_hit.heard++;
            open8030_dev_on_mac(&fsm, &mp, r);
        }
        free(p);

        n = damage(b, make_ap_full(b));
        p = exact(b, n);
        open8030_ap_full_ctrl full;
        if (open8030_parse_ap_full(p, n, &full) == 0) g_hit.full++;
        free(p);

        n = damage(b, make_ap_compact(b));
        p = exact(b, n);
        open8030_ap_compact_ctrl compact;
        if (open8030_parse_ap_compact(p, n, &compact) == 0) g_hit.compact++;
        free(p);

        const uint8_t plen = (uint8_t)rnd(130);
        uint8_t pay[130];
        fill(pay, sizeof pay);
        int len = open8030_port0_encode((uint8_t)rnd(256), pay, plen <= 128 ? plen : 128, b, sizeof b);
        assert(len > 0);
        n = damage(b, (size_t)len);
        p = exact(b, n);
        open8030_port0_cmd p0;
        size_t used = 0;
        if (open8030_port0_parse(p, n, &p0, &used) == 0) {
            g_hit.port0++;
            assert(used <= n);
            touch(p0.payload, p0.payload ? p0.length : 0);
        }
        free(p);

        n = damage(b, make_ap_ext(b));
        p = exact(b, n);
        open8030_ap_ext ext;
        if (open8030_parse_ap_ext(p, n, (uint16_t)rnd(65536), &ext) == 0) g_hit.ext++;
        free(p);

        fill(b, 16);
        n = damage(b, 16u + make_ap_ext(b + 16));
        p = exact(b, n);
        if (open8030_is_beacon_tail(p, n)) g_hit.tail++;
        open8030_dev_on_beacon_tail(&fsm, p, n, r);
        free(p);
    }
}

static void on_au(const uint8_t *au, size_t len, int key, void *ctx) {
    (void)key, (void)ctx;
    touch(au, len);
    g_hit.aus++;
}

static void on_strip(const ar8030_strip *s, const uint8_t *au, size_t len, void *ctx) {
    (void)s, (void)ctx;
    touch(au, len);
    g_hit.strips++;
}

/* A record behind its start code */
static size_t make_record(uint8_t *b, uint16_t picture) {
    static const uint8_t k_types[] = { 1, 19, 32, 33, 34, 35, 39, 40 };
    const size_t ext = rnd(2) ? 0u : rnd(4) ? 6u * (1u + rnd(3)) : rnd(256);
    uint8_t pay[600];
    size_t n = 0;
    for (unsigned units = rnd(4); units; units--) {
        const uint8_t head[] = { 0, 0, 1, (uint8_t)(k_types[rnd(sizeof k_types)] << 1), 1, (uint8_t)rnd(256) };
        const size_t cut = rnd(8) ? sizeof head : rnd(sizeof head), more = rnd(40);
        memcpy(pay + n, head, cut), n += cut;
        fill(pay + n, more), n += more;
    }
    uint8_t *h = b + 3;
    b[0] = b[1] = 0, b[2] = 1;
    fill(h, AR8030_REC_HEADER_LEN);
    h[0] = AR8030_REC_HEADER_MAGIC;
    le32w(h + 4, (uint32_t)(rnd(16) ? n : rnd(1u << 24)));
    le16w(h + 12, picture);
    h[31] = (uint8_t)ext;
    if (rnd(2)) h[AR8030_REC_TAG] = 'K';
    unsigned sum = 0;
    for (size_t i = 2; i < AR8030_REC_HEADER_LEN; i++) sum += h[i];
    h[1] = (uint8_t)sum;

    uint8_t *x = h + AR8030_REC_HEADER_LEN;
    fill(x, ext);
    for (size_t at = 0; at + 6u <= ext && rnd(8);) {
        uint32_t want = 0;
        for (size_t i = 0; i < n; i++) want ^= (uint32_t)pay[i] << (i < (n & ~(size_t)3u) ? 8u * (i & 3u) : 0u);
        x[at] = (uint8_t)(rnd(8) ? 6u : rnd(12)), x[at + 1] = 2;
        le32w(x + at + 2, rnd(8) ? want : g_rng);
        at += 6;
    }
    memcpy(x + ext, pay, n);
    memcpy(x + ext + n, "\xee\x29\x55\x9f", 4);
    return 3u + AR8030_REC_HEADER_LEN + ext + n + 4u;
}

static void fuzz_stream(void) {
    uint8_t b[2048];
    ar8030_video_stream vs;
    assert(ar8030_stream_init(&vs, on_au, NULL, NULL) == 0);
    vs.on_strip = on_strip;
    uint16_t picture = 0;

    for (unsigned r = 0; r < ROUNDS; r++) {
        if (!rnd(4)) picture = (uint16_t)(picture + (rnd(8) ? 1u : rnd(65536)));
        size_t n = damage(b, make_record(b, picture));
        if (n > 3) {
            uint8_t *p = exact(b + 3, n - 3);
            if (ar8030_record_validate(p, n - 3) == 0) g_hit.records++;
            free(p);
        }
        for (size_t at = 0; at < n;) { /* as the radio would: in pieces */
            const size_t take = rnd(3) ? n - at : 1u + rnd((uint32_t)(n - at));
            uint8_t *p = exact(b + at, take);
            ar8030_stream_push(&vs, p, take);
            free(p);
            at += take;
        }
        if (!rnd(256)) ar8030_stream_reset(&vs);
    }
    ar8030_stream_free(&vs);
}

static uint8_t crc_d5(const uint8_t *p, size_t n) {
    uint8_t c = 0;
    while (n--) {
        c ^= *p++;
        for (int i = 0; i < 8; i++) c = (uint8_t)(c & 0x80 ? (c << 1) ^ 0xd5 : c << 1);
    }
    return c;
}

/* FE A5 chk seq len(12 bit) type body; chk covers seq and len */
static size_t fe_a5(uint8_t *b, uint8_t type, size_t len) {
    b[0] = 0xfe, b[1] = 0xa5, b[3] = (uint8_t)rnd(256), b[6] = type;
    le16w(b + 4, (uint32_t)len << 4);
    b[2] = (uint8_t)(b[3] + b[4] + b[5]);
    return 7u + len;
}

static size_t make_msp(uint8_t *b) { /* a full screen, DisplayPort */
    size_t n = 3;
    b[0] = 0x35, b[1] = b[2] = 0;
    for (unsigned rows = rnd(8); rows; rows--) {
        const unsigned chars = rnd(40);
        b[n] = (uint8_t)(rnd(8) ? 4 + chars : rnd(256));
        fill(b + n + 1, 3 + chars);
        n += 4 + chars;
    }
    uint8_t m[700] = { '$', 'X', '>', 0 };
    le16w(m + 4, 182);
    le16w(m + 6, (uint32_t)(rnd(16) ? n : rnd(65536)));
    memcpy(m + 8, b, n);
    m[8 + n] = crc_d5(m + 3, 5 + n);
    memcpy(b, m, 9 + n);
    return 9 + n;
}

static size_t make_info(uint8_t *b) {
    static const char *const k_lines[] = { "model=BETAFPV P1 Air", "cam_ctrl=rotate,ev,wb,,focus", "run=1a2b", "strips=2/4",
                                           "camlock=120.5", "radiofw=stock", "modes=1280x720@90", "4x3=", "50fps=1",
                                           "model=", "=", "maxexp=1" };
    size_t body = 0;
    for (unsigned lines = rnd(9); lines; lines--) {
        const char *l = k_lines[rnd(sizeof k_lines / sizeof *k_lines)];
        const size_t n = rnd(8) ? strlen(l) : rnd((uint32_t)strlen(l) + 1u);
        memcpy(b + 7 + body, l, n), body += n;
        if (rnd(8)) b[7 + body++] = '\n';
    }
    (void)fe_a5(b, 0x50, rnd(16) ? body : rnd(4096));
    le32w(b + 7 + body, ar8030_crc32c_raw(b, 7 + body));
    return 11 + body;
}

static void fuzz_osd(void) {
    uint8_t b[2048];
    ar8030_osd_parser *o = malloc(sizeof *o);
    assert(o);
    ar8030_osd_init(o);

    for (unsigned r = 0; r < ROUNDS; r++) {
        size_t n = 0;
        const unsigned kind = rnd(4);
        if (kind == 0) {
            n = make_info(b);
        } else if (kind == 1) {
            uint8_t m[700];
            const size_t len = make_msp(m), split = rnd((uint32_t)len);
            n = fe_a5(b, 2, split + 1);
            memcpy(b + 7, m, split);
            n += fe_a5(b + n, 2, len - split + 1);
            memcpy(b + n - (len - split), m + split, len - split);
        } else {
            fill(b, 64);
            const size_t len = rnd(8) ? rnd(48) : rnd(4096);
            (void)fe_a5(b, kind == 2 ? 4 : 5, len);
            n = 7u + (len < 57u ? len : 57u);
        }
        n = damage(b, n);
        for (size_t at = 0; at < n;) {
            const size_t take = rnd(3) ? n - at : 1u + rnd((uint32_t)(n - at));
            uint8_t *p = exact(b + at, take);
            const uint64_t reports = o->air.count, infos = o->air.infos;
            if (ar8030_osd_push(o, p, take)) g_hit.screens++;
            g_hit.reports += o->air.count != reports;
            g_hit.infos += o->air.infos != infos;
            free(p);
            at += take;
        }
        if (!rnd(256)) ar8030_osd_init(o);
    }
    free(o);
}

static void fuzz_sps(void) {
    /* a sequence parameter set of 1280x720 up to the size, from fpvos_sps_test.c's kind of stream, then random */
    uint8_t b[256];
    for (unsigned r = 0; r < ROUNDS; r++) {
        const uint8_t head[] = { 0, 0, 1, 0x42, 0x01 };
        fill(b, sizeof b);
        memcpy(b, head, sizeof head);
        if (rnd(2)) {
            b[5] = 0x01;
            memset(b + 6, 0xff, 12);
            b[18] = 0xa0, b[19] = 0x02, b[20] = 0x80, b[21] = 0x80, b[22] = 0x2d;
        }
        const size_t n = damage(b, 6u + rnd(sizeof b - 6u));
        uint8_t *p = exact(b, n);
        int w, h;
        if (fpvos_hevc_size(p, n, &w, &h)) g_hit.sps++;
        free(p);
    }
}

/* Length checks that are there: each of these must stay refused */
static void boundaries(void) {
    uint8_t mac[64] = { OPEN8030_MAC_MAGIC };
    mac[7] = 2;
    le32w(mac + 8, 30u << 12);
    le32w(mac + 12, 30u << 12);
    le16w(mac + 2, open8030_crc16(mac, 16));
    open8030_mac_packet mp;
    assert(open8030_mac_parse(mac, sizeof mac, &mp) == -7); /* 16 + 30 + 30 > 64 */

    uint8_t ext[128] = { 0x04 };
    ext[4] = 200;
    open8030_ap_ext out;
    assert(open8030_parse_ap_ext(ext, sizeof ext, 0u, &out) == -3); /* 200 peers of 4 B */
}

int main(void) {
    static const uint32_t k_seeds[] = { 1u, 0xc0ffee00u, 0xdeadbeefu };
    boundaries();
    for (size_t s = 0; s < sizeof k_seeds / sizeof *k_seeds; s++) {
        g_rng = k_seeds[s];
        fuzz_control();
        fuzz_stream();
        fuzz_osd();
        fuzz_sps();
    }
    printf("ota_fuzz: got in: mac %u, full %u, compact %u, port0 %u, ext %u, tail %u, heard %u, records %u, strips %u, "
           "aus %u, screens %u, reports %u, infos %u, sps %u\n", g_hit.mac, g_hit.full, g_hit.compact, g_hit.port0,
           g_hit.ext, g_hit.tail, g_hit.heard, g_hit.records, g_hit.strips, g_hit.aus, g_hit.screens, g_hit.reports,
           g_hit.infos, g_hit.sps);
    assert(g_hit.mac && g_hit.full && g_hit.compact && g_hit.port0 && g_hit.ext && g_hit.tail && g_hit.heard);
    assert(g_hit.records && g_hit.strips && g_hit.aus && g_hit.screens && g_hit.reports && g_hit.infos && g_hit.sps);
    puts("ota_fuzz: ok");
    return 0;
}
