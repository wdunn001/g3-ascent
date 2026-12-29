/*
 * ar8030_stream_slices_test.c — slice reassembly, loss, reorder, duplicate, oversize.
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
    assert(len >= 8u);
    assert(au[0] == 0 && au[1] == 0 && au[2] == 0 && au[3] == 1);
    assert(len <= sizeof s->au);
    memcpy(s->au, au, len);
    s->len = len;
    s->aus++;
    s->keys += is_key;
}

#define AU_IS(ctx, ...) ((ctx).len == sizeof (const uint8_t[]){ __VA_ARGS__ } \
                         && memcmp((ctx).au, (const uint8_t[]){ __VA_ARGS__ }, (ctx).len) == 0)

static void on_damage(void *v) { ((sink_t *)v)->damaged++; }

static void push_record(ar8030_video_stream *vs, uint8_t *wire, const uint8_t *pay, size_t pay_len,
                        uint16_t pic, uint8_t slice_flags) {
    uint8_t *h = wire + 3u;
    const size_t n = ar8030_test_wire_record(wire, h, pay, pay_len, pic, 6u, slice_flags, 1);
    ar8030_stream_push(vs, wire, n);
}

static int test_two_slice_key_then_p(void) {
    uint8_t wire[512], key[64], first[16], later[16];
    const size_t kp = ar8030_test_key_payload(key, sizeof key);
    const size_t n = ar8030_test_slice_payload(first, sizeof first, 1, 0x50u);
    CHECK(kp == 16u && n == 12u && ar8030_test_slice_payload(later, sizeof later, 0, 0x51u) == n);

    sink_t ctx = { 0 };
    ar8030_video_stream vs;
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);

    push_record(&vs, wire, key, kp, 1u, AR8030_SLICE_MORE | 0u);
    CHECK(ctx.aus == 0);
    push_record(&vs, wire, later, n, 1u, AR8030_SLICE_LAST | 1u);
    CHECK(ctx.aus == 1 && ctx.keys == 1 && ctx.damaged == 0);
    CHECK(AU_IS(ctx, AR8030_TEST_KEY_AU, AR8030_TEST_LATER_AU(0x51)));
    /* flush_au clears reassembly once the access unit is delivered */
    CHECK(vs.slices_n == 0u && vs.slice_mask == 0u);

    push_record(&vs, wire, first, n, 2u, AR8030_SLICE_MORE | 0u);
    push_record(&vs, wire, later, n, 2u, AR8030_SLICE_LAST | 1u);
    CHECK(ctx.aus == 2 && ctx.keys == 1 && ctx.damaged == 0);
    CHECK(AU_IS(ctx, AR8030_TEST_FIRST_AU(0x50), AR8030_TEST_LATER_AU(0x51)));
    ar8030_stream_free(&vs);
    return 0;
}

/* The last slice ahead of the first: the picture is not put together in the wrong order and passed off as whole. */
static int test_last_slice_before_first(void) {
    uint8_t wire[512], key[64], first[16], later[16];
    const size_t kp = ar8030_test_key_payload(key, sizeof key);
    const size_t n = ar8030_test_slice_payload(first, sizeof first, 1, 0x50u);
    CHECK(kp && n && ar8030_test_slice_payload(later, sizeof later, 0, 0x51u) == n);

    sink_t ctx = { 0 };
    ar8030_video_stream vs;
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);
    push_record(&vs, wire, key, kp, 4u, 0u);
    push_record(&vs, wire, later, n, 5u, AR8030_SLICE_LAST | 1u);
    CHECK(ctx.aus == 1 && ctx.damaged == 0);
    push_record(&vs, wire, first, n, 5u, AR8030_SLICE_MORE | 0u);
    CHECK(ctx.aus == 2 && ctx.damaged == 1);
    CHECK(AU_IS(ctx, AR8030_TEST_LATER_AU(0x51)));
    push_record(&vs, wire, key, kp, 6u, 0u);
    CHECK(ctx.aus == 3 && ctx.damaged == 2);
    CHECK(AU_IS(ctx, AR8030_TEST_FIRST_AU(0x50)));
    ar8030_stream_free(&vs);
    return 0;
}

/* Slices 0, 2, 1: all of them are there, but the decoder cannot use them in that order. */
static int test_middle_slice_after_last(void) {
    uint8_t wire[512], key[64], first[16], mid[16], last[16];
    const size_t kp = ar8030_test_key_payload(key, sizeof key);
    const size_t n = ar8030_test_slice_payload(first, sizeof first, 1, 0x50u);
    CHECK(kp && n && ar8030_test_slice_payload(mid, sizeof mid, 0, 0x51u) == n);
    CHECK(ar8030_test_slice_payload(last, sizeof last, 0, 0x52u) == n);

    sink_t ctx = { 0 };
    ar8030_video_stream vs;
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);
    push_record(&vs, wire, key, kp, 1u, AR8030_SLICE_LAST | 0u);
    CHECK(ctx.aus == 1 && ctx.damaged == 0);
    push_record(&vs, wire, first, n, 2u, AR8030_SLICE_MORE | 0u);
    push_record(&vs, wire, last, n, 2u, AR8030_SLICE_LAST | 2u);
    push_record(&vs, wire, mid, n, 2u, AR8030_SLICE_MORE | 1u);
    push_record(&vs, wire, first, n, 3u, AR8030_SLICE_LAST | 0u);
    CHECK(ctx.aus == 3 && ctx.damaged == 1);
    ar8030_stream_free(&vs);

    /* A keyframe in that state is not one to start on. */
    memset(&ctx, 0, sizeof ctx);
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);
    push_record(&vs, wire, key, kp, 1u, AR8030_SLICE_MORE | 0u);
    push_record(&vs, wire, last, n, 1u, AR8030_SLICE_LAST | 2u);
    push_record(&vs, wire, mid, n, 1u, AR8030_SLICE_MORE | 1u);
    push_record(&vs, wire, first, n, 2u, AR8030_SLICE_LAST | 0u);
    CHECK(ctx.aus == 0 && vs.keys_bad == 1u);
    ar8030_stream_free(&vs);
    return 0;
}

static int test_duplicate_slice_ignored(void) {
    uint8_t wire[512], key[64], later[16], first[16];
    const size_t kp = ar8030_test_key_payload(key, sizeof key);
    const size_t n = ar8030_test_slice_payload(later, sizeof later, 0, 0x51u);
    CHECK(kp && n && ar8030_test_slice_payload(first, sizeof first, 1, 0x50u) == n);

    sink_t ctx = { 0 };
    ar8030_video_stream vs;
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);

    push_record(&vs, wire, key, kp, 8u, AR8030_SLICE_MORE | 0u);
    push_record(&vs, wire, key, kp, 8u, AR8030_SLICE_MORE | 0u);
    CHECK(ctx.aus == 0);
    push_record(&vs, wire, later, n, 8u, AR8030_SLICE_LAST | 1u);
    CHECK(ctx.aus == 1 && ctx.damaged == 0);
    CHECK(AU_IS(ctx, AR8030_TEST_KEY_AU, AR8030_TEST_LATER_AU(0x51)));

    /* Again when the picture has been handed over: not the start of another one */
    push_record(&vs, wire, later, n, 8u, AR8030_SLICE_LAST | 1u);
    push_record(&vs, wire, key, kp, 8u, AR8030_SLICE_MORE | 0u);
    CHECK(ctx.aus == 1);
    push_record(&vs, wire, first, n, 9u, AR8030_SLICE_LAST | 0u);
    CHECK(ctx.aus == 2 && ctx.keys == 1 && ctx.damaged == 0);
    CHECK(AU_IS(ctx, AR8030_TEST_FIRST_AU(0x50)));

    /* A slice in the middle, and the first one behind it */
    push_record(&vs, wire, first, n, 10u, AR8030_SLICE_MORE | 0u);
    push_record(&vs, wire, later, n, 10u, AR8030_SLICE_MORE | 1u);
    push_record(&vs, wire, later, n, 10u, AR8030_SLICE_MORE | 1u);
    push_record(&vs, wire, first, n, 10u, AR8030_SLICE_MORE | 0u);
    CHECK(ctx.aus == 2);
    push_record(&vs, wire, later, n, 10u, AR8030_SLICE_LAST | 2u);
    CHECK(ctx.aus == 3 && ctx.damaged == 0);
    CHECK(AU_IS(ctx, AR8030_TEST_FIRST_AU(0x50), AR8030_TEST_LATER_AU(0x51), AR8030_TEST_LATER_AU(0x51)));

    /* After a reset the same number is a new picture. */
    ar8030_stream_reset(&vs);
    push_record(&vs, wire, key, kp, 10u, AR8030_SLICE_LAST | 0u);
    CHECK(ctx.aus == 4 && ctx.keys == 2);
    ar8030_stream_free(&vs);
    return 0;
}

/* An intact record without a slice in it does not stand in for the picture. */
static int test_empty_record_then_the_slice(void) {
    static const uint8_t k_nothing[8] = { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88 };
    uint8_t wire[512], key[64];
    const size_t kp = ar8030_test_key_payload(key, sizeof key);
    CHECK(kp > 0u);

    sink_t ctx = { 0 };
    ar8030_video_stream vs;
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);
    push_record(&vs, wire, k_nothing, sizeof k_nothing, 1u, AR8030_SLICE_LAST | 0u);
    CHECK(vs.records == 1u && ctx.aus == 0);
    push_record(&vs, wire, key, kp, 1u, AR8030_SLICE_LAST | 0u);
    CHECK(ctx.aus == 1 && ctx.keys == 1 && ctx.damaged == 0 && AU_IS(ctx, AR8030_TEST_KEY_AU));
    ar8030_stream_free(&vs);
    return 0;
}

static int test_loss_last_slice_and_gap_counter(void) {
    uint8_t wire[2048], key_pay[64], p_pay[32];
    const size_t kp = ar8030_test_key_payload(key_pay, sizeof key_pay);
    const size_t pp = ar8030_test_slice_payload(p_pay, sizeof p_pay, 1, 0x50u);

    sink_t ctx = { 0 };
    ar8030_video_stream vs;
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);

    push_record(&vs, wire, key_pay, kp, 1u, AR8030_SLICE_MORE | 0u);
    CHECK(ctx.aus == 0 && vs.keys_bad == 0);
    push_record(&vs, wire, p_pay, pp, 3u, AR8030_SLICE_LAST | 0u);
    CHECK(ctx.aus == 0 && vs.keys_bad == 1);
    /* on_damage runs only once stream_open; keys_bad covers pre-bootstrap loss */
    CHECK(ctx.damaged == 0 && vs.stream_open == 0);

    memset(&ctx, 0, sizeof ctx);
    ar8030_stream_free(&vs);
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);
    push_record(&vs, wire, key_pay, kp, 10u, AR8030_SLICE_MORE | 0u);
    CHECK(ar8030_test_slice_payload(p_pay, sizeof p_pay, 0, 0x51u) == pp);
    push_record(&vs, wire, p_pay, pp, 12u, AR8030_SLICE_LAST | 1u);
    CHECK(ctx.damaged == 0 && vs.keys_bad == 1);
    ar8030_stream_free(&vs);
    return 0;
}

static int test_stale_picture_counter(void) {
    uint8_t wire[512], key_pay[64];
    const size_t kp = ar8030_test_key_payload(key_pay, sizeof key_pay);
    CHECK(kp > 0u);

    sink_t ctx = { 0 };
    ar8030_video_stream vs;
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);

    push_record(&vs, wire, key_pay, kp, 100u, 0u);
    push_record(&vs, wire, key_pay, kp, 101u, 0u);
    CHECK(vs.records == 2u && ctx.aus == 1);
    push_record(&vs, wire, key_pay, kp, 50u, 0u);
    CHECK(vs.records == 3u && ctx.aus == 1);

    ar8030_stream_free(&vs);
    memset(&ctx, 0, sizeof ctx);
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);
    push_record(&vs, wire, key_pay, kp, 0xfffeu, 0u);
    push_record(&vs, wire, key_pay, kp, 0xffffu, 0u);
    CHECK(vs.records == 2u && ctx.aus == 1);
    push_record(&vs, wire, key_pay, kp, 0u, 0u);
    CHECK(vs.records == 3u && ctx.aus == 2);
    ar8030_stream_free(&vs);
    return 0;
}

static int test_truncated_record_then_next(void) {
    uint8_t wire[1024], tail[256], pay[24];
    memset(pay, 0x33, sizeof pay);
    uint8_t *h = wire + 3u;
    const size_t full = ar8030_test_wire_record(wire, h, pay, sizeof pay, 4u, 6u, 0u, 1);

    sink_t ctx = { 0 };
    ar8030_video_stream vs;
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);

    ar8030_stream_push(&vs, wire, full - 10u);
    push_record(&vs, tail, pay, sizeof pay, 5u, 0u);
    CHECK(vs.bad_records == 1u);
    CHECK(vs.records == 2u);

    ar8030_stream_free(&vs);
    return 0;
}

static int test_bad_header_skips_payload(void) {
    uint8_t wire[256], pay[16];
    CHECK(ar8030_test_slice_payload(pay, sizeof pay, 1, 0x50u) == 12u);
    uint8_t *h = wire + 3u;
    const size_t n = ar8030_test_wire_record(wire, h, pay, 12u, 1u, 0u, 0u, 0);
    h[1] ^= 0x55u;

    sink_t ctx = { 0 };
    ar8030_video_stream vs;
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);
    ar8030_stream_push(&vs, wire, n);
    CHECK(ctx.aus == 0 && vs.skipping == 1u);
    ar8030_stream_free(&vs);
    return 0;
}

static int test_oversize_input_buffer_resets(void) {
    uint8_t header_wire[128], pay[1];
    pay[0] = 0u;
    uint8_t *h = header_wire + 3u;
    ar8030_test_write_header(h, 200000u, 1u, 0u, 0u);
    ar8030_stream_push(NULL, pay, 0u);
    header_wire[0] = 0;
    header_wire[1] = 0;
    header_wire[2] = 1;

    sink_t ctx = { 0 };
    ar8030_video_stream vs;
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);
    ar8030_stream_push(&vs, header_wire, 3u + AR8030_REC_HEADER_LEN);

    static uint8_t chunk[4096];
    memset(chunk, 0x42, sizeof chunk);
    for (int i = 0; i < 70; i++) ar8030_stream_push(&vs, chunk, sizeof chunk);
    /* Once in_len passes AR8030_STREAM_MAX_BUF the stream resets; later chunks can refill in_buf. */
    CHECK(vs.pic_counter == -1);
    CHECK(vs.in_len > 0u && vs.in_len <= AR8030_STREAM_MAX_BUF);
    ar8030_stream_free(&vs);
    return 0;
}

static int test_no_slice_flags_single_record(void) {
    uint8_t wire[512], key_pay[64];
    const size_t kp = ar8030_test_key_payload(key_pay, sizeof key_pay);
    sink_t ctx = { 0 };
    ar8030_video_stream vs;
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);
    push_record(&vs, wire, key_pay, kp, 1u, 0u);
    CHECK(ctx.aus == 0);
    push_record(&vs, wire, key_pay, kp, 2u, 0u);
    CHECK(ctx.aus == 1 && ctx.keys == 1 && AU_IS(ctx, AR8030_TEST_KEY_AU));
    ar8030_stream_free(&vs);
    return 0;
}

static int test_reset_clears_reassembly(void) {
    uint8_t wire[512], key_pay[64], p_pay[16];
    const size_t kp = ar8030_test_key_payload(key_pay, sizeof key_pay);
    CHECK(kp > 0u);
    CHECK(ar8030_test_slice_payload(p_pay, sizeof p_pay, 0, 0x51u) == 12u);
    sink_t ctx = { 0 };
    ar8030_video_stream vs;
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);
    push_record(&vs, wire, key_pay, kp, 1u, AR8030_SLICE_MORE | 0u);
    ar8030_stream_reset(&vs);
    push_record(&vs, wire, key_pay, kp, 1u, AR8030_SLICE_MORE | 0u);
    push_record(&vs, wire, p_pay, 12u, 1u, AR8030_SLICE_LAST | 1u);
    CHECK(ctx.aus == 1 && ctx.damaged == 0);
    CHECK(AU_IS(ctx, AR8030_TEST_KEY_AU, AR8030_TEST_LATER_AU(0x51)));
    ar8030_stream_free(&vs);
    return 0;
}

static int test_start_code_alignment_and_leading_garbage(void) {
    uint8_t pay[16];
    CHECK(ar8030_test_slice_payload(pay, sizeof pay, 1, 0x50u) == 12u);
    uint8_t blob[128];
    memset(blob, 0x99, 11u);
    blob[11] = 0;
    blob[12] = 0;
    blob[13] = 1;
    uint8_t *h = blob + 14;
    const size_t n = ar8030_test_wire_record(blob + 11, h, pay, 12u, 7u, 0u, 0u, 0);
    (void)n;

    sink_t ctx = { 0 };
    ar8030_video_stream vs;
    CHECK(ar8030_stream_init(&vs, on_au, on_damage, &ctx) == 0);
    ar8030_stream_push(&vs, blob, 11u + n);
    /* One P-slice record is assembled but not emitted until a later boundary flushes it. */
    CHECK(ctx.aus == 0 && vs.records == 1u && vs.has_slice == 1u);
    ar8030_stream_free(&vs);
    return 0;
}

int main(void) {
    if (test_two_slice_key_then_p()) return 1;
    if (test_last_slice_before_first()) return 1;
    if (test_middle_slice_after_last()) return 1;
    if (test_duplicate_slice_ignored()) return 1;
    if (test_empty_record_then_the_slice()) return 1;
    if (test_loss_last_slice_and_gap_counter()) return 1;
    if (test_stale_picture_counter()) return 1;
    if (test_truncated_record_then_next()) return 1;
    if (test_bad_header_skips_payload()) return 1;
    if (test_oversize_input_buffer_resets()) return 1;
    if (test_no_slice_flags_single_record()) return 1;
    if (test_reset_clears_reassembly()) return 1;
    if (test_start_code_alignment_and_leading_garbage()) return 1;
    printf("ar8030_stream_slices_test: all tests passed\n");
    return 0;
}
