/*
 * ar8030_stream_edge_test.c — extra host paths for ar8030_stream.c (wrap, loss, limits).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_stream.h"
#include "ar8030_stream_test_util.h"

#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); return 1; } } while (0)

typedef struct {
    int aus;
    int keys;
    int damaged;
    size_t last_len;
} sink_t;

static void on_au(const uint8_t *au, size_t len, int is_key, void *v) {
    sink_t *s = v;
    if (len >= 4u && au[0] == 0u && au[1] == 0u && au[2] == 0u && au[3] == 1u) {
        s->aus++;
        s->last_len = len;
        s->keys += is_key;
    }
}

static void on_damage(void *v) { ((sink_t *)v)->damaged++; }

static void push_rec(ar8030_video_stream *vs, uint8_t *wire, const uint8_t *pay, size_t pay_len,
                     uint16_t pic, uint8_t slice_byte) {
    uint8_t *h = wire + 3u;
    const size_t n = ar8030_test_wire_record(wire, h, pay, pay_len, pic, 6u, slice_byte, 1);
    for (size_t off = 0u; off < n; off += 5u)
        ar8030_stream_push(vs, wire + off, (n - off < 5u) ? (n - off) : 5u);
}

static int test_three_slice_reassembly(void) {
    uint8_t wire[512], a[64], b[32], c[32];
    const size_t al = ar8030_test_key_payload(a, sizeof a);
    CHECK(al > 0u);
    CHECK(ar8030_test_slice_payload(b, sizeof b, 0, 0) == 11u);
    CHECK(ar8030_test_slice_payload(c, sizeof c, 0, 0) == 11u);

    sink_t ctx = { 0 };
    ar8030_video_stream vs;
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);

    push_rec(&vs, wire, a, al, 2u, AR8030_SLICE_MORE | 0u);
    push_rec(&vs, wire, b, 11u, 2u, AR8030_SLICE_MORE | 1u);
    CHECK(ctx.aus == 0);
    push_rec(&vs, wire, c, 11u, 2u, AR8030_SLICE_LAST | 2u);
    CHECK(ctx.aus == 1 && ctx.keys == 1 && vs.slice_mask == 0u && vs.slices_n == 0u);
    const size_t want = ar8030_test_au_size_from_payload(a, al)
                      + ar8030_test_au_size_from_payload(b, 11u)
                      + ar8030_test_au_size_from_payload(c, 11u);
    CHECK(ctx.last_len == want);
    ar8030_stream_free(&vs);
    return 0;
}

static int test_middle_slice_loss(void) {
    uint8_t wire[512], key[64], mid[32], last[32];
    const size_t kp = ar8030_test_key_payload(key, sizeof key);
    CHECK(kp > 0u);
    CHECK(ar8030_test_slice_payload(mid, sizeof mid, 0, 0) == 11u);
    CHECK(ar8030_test_slice_payload(last, sizeof last, 0, 0) == 11u);

    sink_t ctx = { 0 };
    ar8030_video_stream vs;
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);

    push_rec(&vs, wire, key, kp, 4u, AR8030_SLICE_MORE | 0u);
    push_rec(&vs, wire, last, 11u, 4u, AR8030_SLICE_LAST | 2u);
    CHECK(ctx.aus == 0);
    push_rec(&vs, wire, key, kp, 5u, AR8030_SLICE_MORE | 0u);
    CHECK(ctx.damaged == 0 && vs.keys_bad == 1);
    CHECK(ctx.aus == 0 || ctx.keys == 0);
    ar8030_stream_free(&vs);
    return 0;
}

static int test_counter_stale_threshold(void) {
    uint8_t wire[256], pay[32];
    const size_t pl = ar8030_test_key_payload(pay, sizeof pay);
    CHECK(pl > 0u);

    sink_t ctx = { 0 };
    ar8030_video_stream vs;
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);

    push_rec(&vs, wire, pay, pl, 1000u, 0u);
    /* 990 is inside the stale-backward window (older than current by less than 64). */
    push_rec(&vs, wire, pay, pl, 990u, 0u);
    CHECK(vs.records == 2u && ctx.aus == 0);
    push_rec(&vs, wire, pay, pl, 1001u, 0u);
    CHECK(vs.records == 3u && ctx.aus == 1);
    ar8030_stream_free(&vs);
    return 0;
}

static int test_imu_nal_type_40_skipped(void) {
    uint8_t wire[256], pay[20];
    pay[0] = 0;
    pay[1] = 0;
    pay[2] = 1;
    pay[3] = (uint8_t)(40u << 1);
    pay[4] = 1;
    pay[5] = 0x12;
    pay[6] = 0x34;
    uint8_t *h = wire + 3u;
    const size_t n = ar8030_test_wire_record(wire, h, pay, 7u, 3u, 0u, 0u, 0);

    sink_t ctx = { 0 };
    ar8030_video_stream vs;
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);
    ar8030_stream_push(&vs, wire, n);
    CHECK(ctx.aus == 0);
    ar8030_stream_free(&vs);
    return 0;
}

static int test_ps_pending_blocks_flush(void) {
    uint8_t wire[512], s0[64], s1[32], vps_only[16];
    const size_t s0l = ar8030_test_slice_payload(s0, sizeof s0, 1, 1);
    CHECK(s0l == 11u);
    CHECK(ar8030_test_slice_payload(s1, sizeof s1, 0, 0) == 11u);
    vps_only[0] = 0;
    vps_only[1] = 0;
    vps_only[2] = 1;
    vps_only[3] = (uint8_t)(32u << 1);
    vps_only[4] = 1;
    vps_only[5] = 0x09;
    vps_only[6] = 0x08;

    sink_t ctx = { 0 };
    ar8030_video_stream vs;
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);

    push_rec(&vs, wire, s0, 11u, 6u, AR8030_SLICE_MORE | 0u);
    push_rec(&vs, wire, s1, 11u, 6u, AR8030_SLICE_MORE | 1u);
    CHECK(vs.slice_mask == ((1u << 0) | (1u << 1)));
    push_rec(&vs, wire, vps_only, 7u, 6u, 0u);
    CHECK(ctx.aus == 0 && vs.slice_mask == ((1u << 0) | (1u << 1)));
    push_rec(&vs, wire, s1, 11u, 6u, AR8030_SLICE_LAST | 1u);
    CHECK(ctx.aus == 1 && ctx.keys == 1);
    ar8030_stream_free(&vs);
    return 0;
}

static int test_stream_max_buf_boundary_resets(void) {
    uint8_t scratch[AR8030_STREAM_MAX_BUF + 64u];
    sink_t ctx = { 0 };
    ar8030_video_stream vs;
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);

    memset(scratch, 0x7eu, sizeof scratch);
    scratch[0] = 0u;
    scratch[1] = 0u;
    scratch[2] = 1u;
    ar8030_stream_push(&vs, scratch, AR8030_STREAM_MAX_BUF + 1u);
    CHECK(vs.in_len == 0u && vs.pic_counter == -1);
    ar8030_stream_free(&vs);
    return 0;
}

static int test_invalid_tlv_record_not_consumed(void) {
    uint8_t pay[8], wire[160];
    memset(pay, 0x5au, sizeof pay);
    uint8_t *h = wire + 3u;
    const size_t n = ar8030_test_wire_record(wire, h, pay, sizeof pay, 11u, 6u, 0u, 1);
    h[AR8030_REC_HEADER_LEN + 2] ^= 0xffu;

    sink_t ctx = { 0 };
    ar8030_video_stream vs;
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);
    ar8030_stream_push(&vs, wire, n);
    CHECK(ctx.aus == 0);
    CHECK(vs.records == 0u && vs.bad_records == 0u);
    ar8030_stream_free(&vs);
    return 0;
}

static int test_air_times_when_tagged(void) {
    uint8_t wire[256], pay[16];
    const size_t pl = ar8030_test_key_payload(pay, sizeof pay);
    CHECK(pl > 0u);
    uint8_t *h = wire + 3u;
    const size_t n = ar8030_test_wire_record(wire, h, pay, pl, 20u, 0u, 0u, 0);
    h[AR8030_REC_TAG] = 'K';
    h[AR8030_REC_FEATURES] = AR8030_FEATURE_TIMES;
    for (int i = 0; i < 8; i++) h[AR8030_REC_PTS + (unsigned)i] = (uint8_t)(0x10u + (unsigned)i);
    h[AR8030_REC_T_ENCODED] = 3u;
    h[AR8030_REC_T_ENCODED + 1] = 0u;
    h[AR8030_REC_T_QUEUED] = 5u;
    h[AR8030_REC_T_QUEUED + 1] = 0u;
    ar8030_test_header_checksum(h);

    sink_t ctx = { 0 };
    ar8030_video_stream vs;
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);
    ar8030_stream_push(&vs, wire, n);
    CHECK(vs.air.known == 1);
    CHECK(vs.air.capture_us == 0x1716151413121110ull);
    CHECK(vs.air.sent_us == 10u * (3u + 5u));
    ar8030_stream_free(&vs);
    return 0;
}

int main(void) {
    if (test_three_slice_reassembly()) return 1;
    if (test_middle_slice_loss()) return 1;
    if (test_counter_stale_threshold()) return 1;
    if (test_imu_nal_type_40_skipped()) return 1;
    if (test_ps_pending_blocks_flush()) return 1;
    if (test_stream_max_buf_boundary_resets()) return 1;
    if (test_invalid_tlv_record_not_consumed()) return 1;
    if (test_air_times_when_tagged()) return 1;
    printf("ar8030_stream_edge_test: all tests passed\n");
    return 0;
}