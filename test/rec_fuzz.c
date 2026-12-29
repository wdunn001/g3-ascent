/*
 * rec_fuzz.c — deterministic ASan/UBSan fuzz of the H.265 0x80 record path the mod actually uses.
 *
 * Goggles 3 session .MOV files are written by DJI's media service (preload/record.c); this tree has no in-repo
 * MP4/MOV container writer. Link video is H.265 in 0x80 records, framed in service/ar8030_stream.c for decode and
 * display (what the recorder captures). The validator and every pushed chunk get a heap copy of their exact length. Half
 * of the chunks also find the framer's own buffer cut to what it holds with them, so that ASan sees a read past the data
 * that has come. The deep paths that are counted have to be reached by the random rounds, not only by the fixed cases.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ar8030_stream.h"

#define ROUNDS 3000u

static uint32_t g_rng;
static struct {
    unsigned fuzz_push;
    unsigned val_ok, val_hdr, val_len, val_short, val_trailer, val_xor;
    unsigned aus, strips, damage_cb;
    unsigned bad_records, keys_bad_max;
    unsigned au_grew, in_grew, overflow_reset;
    unsigned multi_slice, pic_gap, keys_wait;
    unsigned strip_frames;
    unsigned tlv_ok;
    unsigned records;
    unsigned hurt_start, tight;
} g_hit;

static uint32_t rnd(uint32_t n)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng % n;
}

static void fill(uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++) b[i] = (uint8_t)rnd(256);
}

static uint8_t *exact(const uint8_t *b, size_t n)
{
    uint8_t *p = malloc(n ? n : 1u);
    assert(p);
    if (n) memcpy(p, b, n);
    return p;
}

static size_t damage(uint8_t *b, size_t n)
{
    if (!rnd(4))
        for (unsigned k = 1u + rnd(3); k; k--) b[rnd((uint32_t)n)] = (uint8_t)rnd(256);
    if (!rnd(5) && n > 1) n = 1u + rnd((uint32_t)n);
    return n;
}

static void le32w(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void le16w(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void header_sum(uint8_t *h)
{
    unsigned sum = 0u;
    for (size_t i = 2u; i < AR8030_REC_HEADER_LEN; i++) sum += h[i];
    h[1] = (uint8_t)sum;
}

/* Hostile length, TLV length, picture counter, slice and tag bytes, and hostile TLVs, in a header that still checks */
static void damage_fields(uint8_t *h, size_t n)
{
    static const uint8_t k_at[] = { 4, 5, 6, 7, 12, 13, 31, AR8030_REC_SLICE, AR8030_REC_TAG, AR8030_REC_FEATURES };
    for (unsigned k = 1u + rnd(3); k; k--) h[k_at[rnd(sizeof k_at)]] = (uint8_t)rnd(256);
    if (!rnd(3) && n > AR8030_REC_HEADER_LEN + 8u) fill(h + AR8030_REC_HEADER_LEN, 8u);
    header_sum(h);
}

static uint32_t payload_xor(const uint8_t *pay, size_t pay_len)
{
    uint32_t x = 0u;
    const size_t full = pay_len & ~(size_t)3u;
    for (size_t i = 0; i < pay_len; i++) {
        const unsigned shift = (unsigned)(8u * (i & 3u));
        x ^= (uint32_t)pay[i] << (i < full ? shift : 0u);
    }
    return x;
}

/* Valid record at h[0]==0x80 (no 00 00 01 prefix). ext may hold a kind-2 XOR TLV. */
static size_t pack_record(uint8_t *h, uint16_t pic, const uint8_t *pay, size_t pay_len, size_t ext, uint8_t slice_byte,
                          int times_k)
{
    memset(h, 0, AR8030_REC_HEADER_LEN + ext + pay_len + 4u);
    h[0] = AR8030_REC_HEADER_MAGIC;
    le32w(h + 4, (uint32_t)pay_len);
    le16w(h + 12, pic);
    h[31] = (uint8_t)ext;
    h[AR8030_REC_SLICE] = slice_byte;
    if (times_k) {
        h[AR8030_REC_TAG] = 'K';
        h[AR8030_REC_FEATURES] = AR8030_FEATURE_TIMES;
        memcpy(h + AR8030_REC_PTS, "\1\2\3\4\5\6\7\10", 8);
        le16w(h + AR8030_REC_T_ENCODED, 100u);
        le16w(h + AR8030_REC_T_QUEUED, 50u);
    }
    if (ext >= 6u) {
        h[AR8030_REC_HEADER_LEN] = 6u;
        h[AR8030_REC_HEADER_LEN + 1u] = 2u;
        le32w(h + AR8030_REC_HEADER_LEN + 2u, payload_xor(pay, pay_len));
    }
    header_sum(h);
    memcpy(h + AR8030_REC_HEADER_LEN + ext, pay, pay_len);
    memcpy(h + AR8030_REC_HEADER_LEN + ext + pay_len, "\xee\x29\x55\x9f", 4u);
    return AR8030_REC_HEADER_LEN + ext + pay_len + 4u;
}

static size_t wire_record(uint8_t *out, uint16_t pic, const uint8_t *pay, size_t pay_len, size_t ext, uint8_t slice_byte,
                          int times_k)
{
    out[0] = out[1] = 0;
    out[2] = 1;
    const size_t n = pack_record(out + 3, pic, pay, pay_len, ext, slice_byte, times_k);
    return 3u + n;
}

/* The framer's buffer without room behind the next n bytes */
static void tighten(ar8030_video_stream *vs, size_t n)
{
    uint8_t *p = malloc(vs->in_len + n);
    assert(p);
    if (vs->in_len) memcpy(p, vs->in_buf, vs->in_len);
    free(vs->in_buf);
    vs->in_buf = p;
    vs->in_cap = vs->in_len + n;
    g_hit.tight++;
}

static void push_exact(ar8030_video_stream *vs, const uint8_t *data, size_t len)
{
    for (size_t at = 0; at < len;) {
        const size_t take = rnd(5) ? len - at : 1u + rnd((uint32_t)(len - at));
        uint8_t *p = exact(data + at, take);
        if (rnd(2)) tighten(vs, take);
        ar8030_stream_push(vs, p, take);
        free(p);
        g_hit.fuzz_push++;
        at += take;
    }
}

static volatile unsigned g_sink;
/* ctx: the stream */
static void on_au(const uint8_t *au, size_t len, int key, void *ctx)
{
    const ar8030_video_stream *vs = ctx;
    assert(len >= 4u && au[0] == 0u && au[1] == 0u && au[2] == 0u && au[3] == 1u);
    for (size_t i = 0; i < len; i++) g_sink += au[i];
    g_hit.aus++;
    if (key && vs->hurt && vs->frames_out == 0u) g_hit.hurt_start++;
}

static void on_damage(void *ctx)
{
    (void)ctx;
    g_hit.damage_cb++;
}

static void on_strip(const ar8030_strip *st, const uint8_t *au, size_t len, void *ctx)
{
    (void)ctx;
    assert(len >= 4u && st->index < AR8030_STRIPS_MAX);
    for (size_t i = 0; i < len; i++) g_sink += au[i];
    g_hit.strips++;
    if (st->last) g_hit.strip_frames++;
}

static void note_caps(const ar8030_video_stream *vs)
{
    if (vs->au_cap >= 8192u) g_hit.au_grew++;
    if (vs->in_cap >= 65536u) g_hit.in_grew++;
    if ((unsigned)vs->keys_bad > g_hit.keys_bad_max) g_hit.keys_bad_max = (unsigned)vs->keys_bad;
}

static void boundaries(void)
{
    uint8_t  h[128];
    unsigned sum;
    memset(h, 0, sizeof h);
    h[0] = AR8030_REC_HEADER_MAGIC; /* its sum is right: 0 */
    uint8_t *cut = exact(h, AR8030_REC_HEADER_LEN - 1u);
    assert(ar8030_record_validate(cut, AR8030_REC_HEADER_LEN - 1u) == -1);
    free(cut);
    assert(ar8030_record_validate(h, AR8030_REC_HEADER_LEN) == -3); /* one more byte: a header, without its trailer */
    g_hit.val_hdr++;

    memset(h, 0, AR8030_REC_HEADER_LEN + 4u);
    h[0] = AR8030_REC_HEADER_MAGIC;
    le32w(h + 4, AR8030_STREAM_MAX_BUF);
    sum = 0;
    for (size_t i = 2; i < AR8030_REC_HEADER_LEN; i++) sum += h[i];
    h[1] = (uint8_t)sum;
    assert(ar8030_record_validate(h, AR8030_REC_HEADER_LEN + 4) == -2);
    g_hit.val_len++;

    memset(h, 0, sizeof h);
    h[0] = AR8030_REC_HEADER_MAGIC;
    le32w(h + 4, 8);
    sum = 0;
    for (size_t i = 2; i < AR8030_REC_HEADER_LEN; i++) sum += h[i];
    h[1] = (uint8_t)sum;
    assert(ar8030_record_validate(h, AR8030_REC_HEADER_LEN) == -3);
    g_hit.val_short++;

    memset(h, 0, sizeof h);
    h[0] = AR8030_REC_HEADER_MAGIC;
    le32w(h + 4, 4);
    sum = 0;
    for (size_t i = 2; i < AR8030_REC_HEADER_LEN; i++) sum += h[i];
    h[1] = (uint8_t)sum;
    memset(h + AR8030_REC_HEADER_LEN, 0xaa, 4);
    memset(h + AR8030_REC_HEADER_LEN + 4, 0x00, 4);
    assert(ar8030_record_validate(h, AR8030_REC_HEADER_LEN + 8) == -4);
    g_hit.val_trailer++;

    uint8_t pay[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    const size_t rec_len = pack_record(h, 1, pay, sizeof pay, 6u, 0, 0);
    h[AR8030_REC_HEADER_LEN + 2] ^= 1u;
    assert(ar8030_record_validate(h, rec_len) == -5);
    g_hit.val_xor++;

    (void)pack_record(h, 1, pay, sizeof pay, 6u, 0, 0);
    assert(ar8030_record_validate(h, rec_len) == 0);
    g_hit.val_ok++;
    g_hit.tlv_ok++;
}

/* Check words worked out by hand: 04030201 ^ 08070605 = 0c040404, and the bytes past the last whole word, 09 ^ 0a ^ 0b, unshifted */
static void known_check_words(void)
{
    static const uint8_t pay[11] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
    static const struct { size_t len; uint32_t word; } k[] = { { 8u, 0x0c040404u }, { 11u, 0x0c04040cu } };
    for (size_t i = 0; i < 2u; i++) {
        uint8_t h[128];
        const size_t n = pack_record(h, 1, pay, k[i].len, 6u, 0, 0);
        le32w(h + AR8030_REC_HEADER_LEN + 2u, k[i].word);
        assert(ar8030_record_validate(h, n) == 0);
        le32w(h + AR8030_REC_HEADER_LEN + 2u, k[i].word ^ 0x01000000u);
        assert(ar8030_record_validate(h, n) == -5);
    }
}

/* A unit that is a start code and nothing else gives no picture */
static void empty_unit(void)
{
    uint8_t pay[] = { 0, 0, 1 };
    uint8_t wire[256];
    const size_t wn = wire_record(wire, 1, pay, sizeof pay, 0, AR8030_SLICE_LAST, 0);
    ar8030_video_stream vs;
    assert(ar8030_stream_init(&vs, on_au, on_damage, &vs) == 0);
    const unsigned aus0 = g_hit.aus;
    push_exact(&vs, wire, wn);
    assert(g_hit.aus == aus0 && vs.records == 1u);
    ar8030_stream_free(&vs);
}

static void scenario_large_au(void)
{
    static uint8_t pay[90000];
    static uint8_t wire[91000];
    size_t pn = 0;
    pay[pn++] = 0;
    pay[pn++] = 0;
    pay[pn++] = 0;
    pay[pn++] = 1;
    pay[pn++] = (32u << 1);
    pay[pn++] = 1;
    pay[pn++] = 0x0c;
    pay[pn++] = 0;
    pay[pn++] = 0;
    pay[pn++] = 0;
    pay[pn++] = 1;
    pay[pn++] = (19u << 1);
    pay[pn++] = 1;
    pay[pn++] = 0x80;
    memset(pay + pn, 0x42, sizeof pay - pn);
    pn = sizeof pay;
    const size_t wn = wire_record(wire, 1, pay, pn, 6u, AR8030_SLICE_LAST, 1);
    ar8030_video_stream vs;
    const unsigned aus0 = g_hit.aus;
    assert(ar8030_stream_init(&vs, on_au, on_damage, &vs) == 0);
    const size_t cap0 = vs.au_cap;
    push_exact(&vs, wire, wn);
    assert(vs.au_cap > cap0 && vs.au_cap >= 8192u);
    g_hit.au_grew++;
    assert(g_hit.aus > aus0);
    note_caps(&vs);
    ar8030_stream_free(&vs);
}

static void scenario_overflow_reset(void)
{
    ar8030_video_stream vs;
    assert(ar8030_stream_init(&vs, on_au, on_damage, &vs) == 0);
    vs.pic_counter = 7;
    /* One opening start code, then payload-only chunks: no next start code exists to delimit a unit. */
    enum { CHUNK = 4096u, NCHUNK = (AR8030_STREAM_MAX_BUF / CHUNK) + 8u };
    uint8_t first[CHUNK], tail[CHUNK];
    memset(first, 0xff, sizeof first);
    memset(tail, 0xff, sizeof tail);
    first[0] = 0;
    first[1] = 0;
    first[2] = 1;
    first[3] = 0x7e;
    tail[0] = 0x7e; /* no 00 00 01 in later chunks */

    for (unsigned i = 0; i < NCHUNK; i++) {
        const uint8_t *src = (i == 0u) ? first : tail;
        uint8_t *p = exact(src, CHUNK);
        ar8030_stream_push(&vs, p, CHUNK);
        free(p);
    }
    assert(vs.pic_counter == -1 && vs.in_len <= 2u);
    g_hit.overflow_reset++;
    ar8030_stream_free(&vs);
}

static void scenario_multi_slice(void)
{
    static uint8_t wire[32 * 300];
    uint8_t first[] = { 0, 0, 0, 1, 32u << 1, 1, 0x44, 0, 0, 0, 1, 19u << 1, 1, 0x80, 0x66 };
    uint8_t rest[] = { 0, 0, 0, 1, 19u << 1, 1, 0x40, 0x66 };
    size_t off = 0;
    for (unsigned k = 0; k < 32u; k++) {
        const uint8_t sl = (uint8_t)(k | (k == 31u ? AR8030_SLICE_LAST : AR8030_SLICE_MORE));
        off += wire_record(wire + off, 1, k ? rest : first, k ? sizeof rest : sizeof first, 6u, sl, 0);
    }
    ar8030_video_stream vs;
    const unsigned aus0 = g_hit.aus;
    assert(ar8030_stream_init(&vs, on_au, on_damage, &vs) == 0);
    push_exact(&vs, wire, off);
    assert(g_hit.aus == aus0 + 1u);
    g_hit.multi_slice++;
    ar8030_stream_free(&vs);
}

static void scenario_pic_gap(void)
{
    static const uint8_t key[] = { 0, 0, 0, 1, 32u << 1, 1, 0x0c, 0, 0, 0, 1, 19u << 1, 1, 0x80, 0x55 };
    uint8_t p[] = { 0, 0, 0, 1, 1u << 1, 1, 0x80, 0x55 };
    uint8_t wire[512];
    size_t off = wire_record(wire, 1, key, sizeof key, 0, AR8030_SLICE_LAST, 0);
    off += wire_record(wire + off, 10, p, sizeof p, 0, AR8030_SLICE_LAST, 0);
    ar8030_video_stream vs;
    const unsigned dmg0 = g_hit.damage_cb;
    assert(ar8030_stream_init(&vs, on_au, on_damage, &vs) == 0);
    push_exact(&vs, wire, off);
    assert(g_hit.damage_cb > dmg0);
    g_hit.pic_gap++;
    ar8030_stream_free(&vs);
}

/* A keyframe without parameter sets is passed over; the next one opens the stream although a slice of it is missing. Without the
 * first, the damaged one is passed over too. */
static void scenario_keys_wait(void)
{
    static const uint8_t idr_only[] = { 0, 0, 0, 1, 19u << 1, 1, 0x80, 0xaa, 0xbb };
    static const uint8_t key[] = { 0, 0, 0, 1, 32u << 1, 1, 0x0c, 0, 0, 0, 1, 19u << 1, 1, 0x80, 0xcc };
    static const uint8_t p[] = { 0, 0, 0, 1, 1u << 1, 1, 0x80, 0x5a };
    for (unsigned passed = 0; passed < 2u; passed++) {
        uint8_t wire[512];
        size_t off = 0;
        if (passed) off += wire_record(wire, 1, idr_only, sizeof idr_only, 0, AR8030_SLICE_LAST, 0);
        off += wire_record(wire + off, 2, key, sizeof key, 0, AR8030_SLICE_MORE, 0); /* its slice 1 never comes */
        off += wire_record(wire + off, 3, p, sizeof p, 0, AR8030_SLICE_LAST, 0);
        ar8030_video_stream vs;
        const unsigned aus0 = g_hit.aus, start0 = g_hit.hurt_start, dmg0 = g_hit.damage_cb;
        assert(ar8030_stream_init(&vs, on_au, on_damage, &vs) == 0);
        push_exact(&vs, wire, off);
        assert(vs.keys_bad == 1u && vs.records == 2u + passed && vs.bad_records == 0u);
        assert(vs.stream_open == passed);
        assert(g_hit.aus == aus0 + (passed ? 2u : 0u) && g_hit.hurt_start == start0 + passed);
        assert(g_hit.damage_cb == dmg0 + passed); /* a keyframe is asked for once there is a picture to repair */
        if (passed) g_hit.keys_wait++;
        ar8030_stream_free(&vs);
    }
}

static void scenario_strips(void)
{
    static const uint8_t key[] = { 0, 0, 0, 1, 32u << 1, 1, 0x0c, 0, 0, 0, 1, 19u << 1, 1, 0x80, 0xa5 };
    static const uint8_t p[] = { 0, 0, 0, 1, 1u << 1, 1, 0x80, 0x5a };
    uint8_t wire[1024];
    size_t off = 0;
    off += wire_record(wire, 1, key, sizeof key, 0, (uint8_t)(AR8030_SLICE_STRIP | AR8030_SLICE_LAST), 1);
    off += wire_record(wire + off, 2, p, sizeof p, 0, (uint8_t)(AR8030_SLICE_STRIP | AR8030_SLICE_LAST), 1);
    ar8030_video_stream vs;
    const unsigned st0 = g_hit.strips, frames0 = g_hit.strip_frames;
    assert(ar8030_stream_init(&vs, on_au, on_damage, &vs) == 0);
    vs.on_strip = on_strip;
    push_exact(&vs, wire, off);
    assert(g_hit.strips == st0 + 2u && g_hit.strip_frames == frames0 + 2u && vs.frames_out == 2u);
    ar8030_stream_free(&vs);
}

static void scenario_bad_record(void)
{
    uint8_t p[] = { 0, 0, 0, 1, 1u << 1, 1, 0x80, 0x11 };
    uint8_t wire[600];
    const size_t w1 = wire_record(wire, 1, p, sizeof p, 0, AR8030_SLICE_LAST, 0);
    const size_t w2 = wire_record(wire + w1, 2, p, sizeof p, 0, AR8030_SLICE_LAST, 0);
    wire[w1 - 1u] ^= 1u; /* break first record trailer while keeping its header valid */
    ar8030_video_stream vs;
    assert(ar8030_stream_init(&vs, on_au, on_damage, &vs) == 0);
    push_exact(&vs, wire, w1 + w2);
    assert(vs.bad_records != 0);
    g_hit.bad_records++;
    ar8030_stream_free(&vs);
}

static size_t make_fuzz_pay(uint8_t *pay, size_t cap)
{
    static const uint8_t k_types[] = { 1, 19, 32, 33, 34, 35, 39, 40 };
    size_t n = 0;
    for (unsigned units = 1u + rnd(5); units && n + 8 < cap; units--) {
        const uint8_t head[] = { 0, 0, 1, (uint8_t)(k_types[rnd(sizeof k_types / sizeof *k_types)] << 1), 1, (uint8_t)rnd(256) };
        const size_t cut = rnd(8) ? sizeof head : 1u + rnd((uint32_t)sizeof head);
        memcpy(pay + n, head, cut);
        n += cut;
        const size_t more = rnd(40);
        if (n + more < cap) {
            fill(pay + n, more);
            n += more;
        }
    }
    return n ? n : 8u;
}

static void fuzz_round(void)
{
    uint8_t pay[4096];
    uint8_t wire[8192];
    ar8030_video_stream vs;
    assert(ar8030_stream_init(&vs, on_au, on_damage, &vs) == 0);
    const int strips = rnd(8) == 0;
    if (strips) vs.on_strip = on_strip;
    uint16_t pic = (uint16_t)rnd(65536);
    for (unsigned k = 1u + rnd(8); k; k--) {
        const size_t pn = make_fuzz_pay(pay, sizeof pay);
        const size_t ext = rnd(3) ? 6u : 0u;
        const uint8_t sl = strips ? (uint8_t)(AR8030_SLICE_STRIP | (rnd(2) ? AR8030_SLICE_LAST : AR8030_SLICE_MORE) | rnd(4))
                                  : (uint8_t)((rnd(2) ? AR8030_SLICE_LAST : AR8030_SLICE_MORE) | (rnd(2) ? rnd(4) : 0u));
        pic = (uint16_t)(pic + (rnd(4) ? 1u : rnd(4)));
        size_t wn = wire_record(wire, pic, pay, pn, ext, sl, strips || rnd(2));
        if (!rnd(4)) damage_fields(wire + 3, wn - 3u);
        wn = damage(wire, wn);
        if (wn > 3u) {
            uint8_t *r = exact(wire + 3, wn - 3u);
            if (ar8030_record_validate(r, wn - 3u) == 0) {
                g_hit.val_ok++;
                if (ext) g_hit.tlv_ok++;
            }
            free(r);
        }
        push_exact(&vs, wire, wn);
    }
    note_caps(&vs);
    g_hit.records += vs.records;
    g_hit.bad_records += vs.bad_records;
    ar8030_stream_free(&vs);
}

int main(void)
{
    static const uint32_t k_seeds[] = { 1u, 0xc0ffee00u, 0xdeadbeefu };
    g_rng = 1u; /* xorshift stays at 0 */
    boundaries();
    known_check_words();
    empty_unit();
    scenario_large_au();
    scenario_overflow_reset();
    scenario_multi_slice();
    scenario_pic_gap();
    scenario_keys_wait();
    scenario_strips();
    scenario_bad_record();

    const unsigned val_ok0 = g_hit.val_ok, tlv0 = g_hit.tlv_ok, aus0 = g_hit.aus, strips0 = g_hit.strips,
                   frames0 = g_hit.strip_frames, damage0 = g_hit.damage_cb, bad0 = g_hit.bad_records, start0 = g_hit.hurt_start, tight0 = g_hit.tight;

    for (size_t s = 0; s < sizeof k_seeds / sizeof *k_seeds; s++) {
        g_rng = k_seeds[s];
        for (unsigned r = 0; r < ROUNDS; r++) fuzz_round();
    }

    printf("rec_fuzz: fuzz %u val ok %u hdr %u len %u short %u trailer %u xor %u tlv %u, "
           "au %u strip %u damage %u badrec %u keys_bad %u, au_grew %u in_grew %u overflow %u, "
           "multi %u gap %u keys_wait %u strip_frames %u, damaged start %u, tight %u\n",
           g_hit.fuzz_push, g_hit.val_ok, g_hit.val_hdr, g_hit.val_len, g_hit.val_short, g_hit.val_trailer, g_hit.val_xor,
           g_hit.tlv_ok, g_hit.aus, g_hit.strips, g_hit.damage_cb, g_hit.bad_records, g_hit.keys_bad_max, g_hit.au_grew,
           g_hit.in_grew, g_hit.overflow_reset, g_hit.multi_slice, g_hit.pic_gap, g_hit.keys_wait, g_hit.strip_frames,
           g_hit.hurt_start, g_hit.tight);

    assert(g_hit.val_hdr && g_hit.val_len && g_hit.val_short && g_hit.val_trailer && g_hit.val_xor && g_hit.val_ok);
    assert(g_hit.tlv_ok && g_hit.aus && g_hit.au_grew && g_hit.in_grew && g_hit.overflow_reset);
    assert(g_hit.multi_slice && g_hit.pic_gap && g_hit.keys_wait && g_hit.strip_frames);
    assert(g_hit.bad_records && g_hit.damage_cb);
    /* by the random rounds alone */
    assert(g_hit.val_ok > val_ok0 && g_hit.tlv_ok > tlv0 && g_hit.records);
    assert(g_hit.aus > aus0 && g_hit.damage_cb > damage0 && g_hit.bad_records > bad0);
    assert(g_hit.strips > strips0 && g_hit.strip_frames > frames0);
    assert(g_hit.hurt_start > start0 && g_hit.tight > tight0);
    puts("rec_fuzz: ok");
    return 0;
}
