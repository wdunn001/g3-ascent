/*
 * ar8030_stream_edge_test.c — extra host paths for ar8030_stream.c (wrap, loss, limits).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_stream.h"
#include "ar8030_stream_test_util.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); return 1; } } while (0)

typedef struct {
    int aus;
    int keys;
    int damaged;
    size_t len;
    uint8_t au[256]; /* the last one */
} sink_t;

static void on_au(const uint8_t *au, size_t len, int is_key, void *v) {
    sink_t *s = v;
    assert(len >= 8u && au[0] == 0u && au[1] == 0u && au[2] == 0u && au[3] == 1u);
    s->aus++;
    s->keys += is_key;
    s->len = len;
    memcpy(s->au, au, len < sizeof s->au ? len : sizeof s->au);
}

#define AU_IS(ctx, ...) ((ctx).len == sizeof (const uint8_t[]){ __VA_ARGS__ } \
                         && memcmp((ctx).au, (const uint8_t[]){ __VA_ARGS__ }, (ctx).len) == 0)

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
    CHECK(ar8030_test_slice_payload(b, sizeof b, 0, 0x51u) == 12u);
    CHECK(ar8030_test_slice_payload(c, sizeof c, 0, 0x52u) == 12u);

    sink_t ctx = { 0 };
    ar8030_video_stream vs;
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);

    push_rec(&vs, wire, a, al, 2u, AR8030_SLICE_MORE | 0u);
    push_rec(&vs, wire, b, 12u, 2u, AR8030_SLICE_MORE | 1u);
    CHECK(ctx.aus == 0);
    push_rec(&vs, wire, c, 12u, 2u, AR8030_SLICE_LAST | 2u);
    CHECK(ctx.aus == 1 && ctx.keys == 1 && ctx.damaged == 0);
    CHECK(vs.slice_mask == 0u && vs.slices_n == 0u);
    CHECK(AU_IS(ctx, AR8030_TEST_KEY_AU, AR8030_TEST_LATER_AU(0x51), AR8030_TEST_LATER_AU(0x52)));
    ar8030_stream_free(&vs);
    return 0;
}

/* A slice of 11 bytes, so that the XOR ends in part of a word */
static int test_slice_of_odd_length(void) {
    static const uint8_t k_later[11] = { 0, 0, 0, 1, 2, 1, 0x40, 0x31, 0x32, 0x34, 0x38 };
    uint8_t wire[128], key[64];
    const size_t kp = ar8030_test_key_payload(key, sizeof key);
    CHECK(kp > 0u);

    sink_t ctx = { 0 };
    ar8030_video_stream vs;
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);
    push_rec(&vs, wire, key, kp, 1u, AR8030_SLICE_MORE | 0u);
    const size_t n = ar8030_test_wire_record(wire, wire + 3u, k_later, sizeof k_later, 1u, 6u, AR8030_SLICE_LAST | 1u, 0);
    /* 0x01000000 ^ 0x31400102, then 0x32, 0x34 and 0x38 into the low byte */
    ar8030_test_write_xor_tlv(wire + 3u + AR8030_REC_HEADER_LEN, 0x3040013cu);
    for (size_t i = 0u; i < n; i++) ar8030_stream_push(&vs, wire + i, 1u);
    CHECK(ctx.aus == 1 && ctx.damaged == 0 && vs.bad_records == 0u);
    CHECK(AU_IS(ctx, AR8030_TEST_KEY_AU, 0, 0, 0, 1, 2, 1, 0x40, 0x31, 0x32, 0x34, 0x38));
    ar8030_stream_free(&vs);
    return 0;
}

static int test_middle_slice_loss(void) {
    uint8_t wire[512], key[64], first[32], last[32];
    const size_t kp = ar8030_test_key_payload(key, sizeof key);
    CHECK(kp > 0u);
    CHECK(ar8030_test_slice_payload(first, sizeof first, 1, 0x50u) == 12u);
    CHECK(ar8030_test_slice_payload(last, sizeof last, 0, 0x52u) == 12u);

    sink_t ctx = { 0 };
    ar8030_video_stream vs;
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);

    /* In the first keyframe: nothing is shown yet, wait for the next one. */
    push_rec(&vs, wire, key, kp, 4u, AR8030_SLICE_MORE | 0u);
    push_rec(&vs, wire, last, 12u, 4u, AR8030_SLICE_LAST | 2u);
    CHECK(ctx.aus == 0);
    push_rec(&vs, wire, key, kp, 5u, AR8030_SLICE_MORE | 0u);
    CHECK(ctx.aus == 0 && ctx.damaged == 0 && vs.keys_bad == 1);
    push_rec(&vs, wire, last, 12u, 5u, AR8030_SLICE_LAST | 1u);
    CHECK(ctx.aus == 1 && ctx.keys == 1 && ctx.damaged == 0 && vs.keys_bad == 1);

    /* In a later picture: it is shown, and reported once. */
    push_rec(&vs, wire, first, 12u, 6u, AR8030_SLICE_MORE | 0u);
    push_rec(&vs, wire, last, 12u, 6u, AR8030_SLICE_LAST | 2u);
    CHECK(ctx.aus == 1 && ctx.damaged == 0);
    push_rec(&vs, wire, first, 12u, 7u, AR8030_SLICE_LAST | 0u);
    CHECK(ctx.aus == 3 && ctx.damaged == 1);
    ar8030_stream_free(&vs);
    return 0;
}

/* The window of 64 pictures is not in the header: this pins what the code does. */
static int test_counter_stale_threshold(void) {
    uint8_t wire[256], pay[32];
    const size_t pl = ar8030_test_key_payload(pay, sizeof pay);
    CHECK(pl > 0u);

    sink_t ctx = { 0 };
    ar8030_video_stream vs;
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);

    push_rec(&vs, wire, pay, pl, 1000u, 0u);
    push_rec(&vs, wire, pay, pl, 990u, 0u);
    push_rec(&vs, wire, pay, pl, 937u, 0u); /* 63 back: late */
    CHECK(vs.records == 3u && ctx.aus == 0);
    push_rec(&vs, wire, pay, pl, 1001u, 0u);
    CHECK(vs.records == 4u && ctx.aus == 1 && ctx.damaged == 0);
    push_rec(&vs, wire, pay, pl, 937u, 0u); /* 64 back: the counter started over */
    CHECK(vs.records == 5u && ctx.aus == 2 && ctx.damaged == 1);
    ar8030_stream_free(&vs);
    return 0;
}

/* Units that must not reach the decoder, behind a slice and ahead of the next picture */
static int test_units_left_out(void) {
    static const uint8_t k_bad[2] = { 0x80u | (1u << 1), 40u << 1 }; /* forbidden_zero_bit set; type 40, camera IMU */
    for (unsigned k = 0u; k < 2u; k++) {
        uint8_t wire[256], pay[32];
        const size_t pl = ar8030_test_key_payload(pay, sizeof pay);
        CHECK(pl > 0u);
        CHECK(ar8030_test_slice_payload(pay + pl, sizeof pay - pl, 0, 0x51u) == 12u);
        pay[pl + 4u] = k_bad[k];

        sink_t ctx = { 0 };
        ar8030_video_stream vs;
        CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);
        push_rec(&vs, wire, pay, pl + 12u, 1u, AR8030_SLICE_LAST | 0u);
        CHECK(ctx.aus == 1 && ctx.damaged == 0 && AU_IS(ctx, AR8030_TEST_KEY_AU));
        ar8030_stream_free(&vs);
    }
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
    ar8030_stream_push(&vs, scratch, AR8030_STREAM_MAX_BUF);
    CHECK(vs.in_len == AR8030_STREAM_MAX_BUF);
    ar8030_stream_push(&vs, scratch + AR8030_STREAM_MAX_BUF, 1u);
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
    push_rec(&vs, wire, pay, sizeof pay, 12u, 0u); /* the next one shows that it is over */
    CHECK(vs.records == 2u && vs.bad_records == 1u);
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
    if (test_slice_of_odd_length()) return 1;
    if (test_middle_slice_loss()) return 1;
    if (test_counter_stale_threshold()) return 1;
    if (test_units_left_out()) return 1;
    if (test_stream_max_buf_boundary_resets()) return 1;
    if (test_invalid_tlv_record_not_consumed()) return 1;
    if (test_air_times_when_tagged()) return 1;
    printf("ar8030_stream_edge_test: all tests passed\n");
    return 0;
}
