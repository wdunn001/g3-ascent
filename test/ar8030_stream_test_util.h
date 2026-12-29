/*
 * ar8030_stream_test_util.h — wire builders for ar8030_stream host tests.
 *
 * Record layout per include/ar8030_stream.h. The XOR is over 32-bit words, and the header does not say what
 * becomes of bytes past the last whole one, so the payloads made here are whole words.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef FPVOS_AR8030_STREAM_TEST_UTIL_H
#define FPVOS_AR8030_STREAM_TEST_UTIL_H

#include "ar8030_stream.h"

#include <assert.h>
#include <string.h>

static inline uint32_t ar8030_test_payload_xor(const uint8_t *pay, size_t pay_len) {
    assert(pay_len % 4u == 0u);
    uint32_t x = 0u;
    for (const uint8_t *w = pay; w != pay + pay_len; w += 4)
        x ^= (uint32_t)w[0] | ((uint32_t)w[1] << 8) | ((uint32_t)w[2] << 16) | ((uint32_t)w[3] << 24);
    return x;
}

static inline void ar8030_test_header_checksum(uint8_t *h) {
    unsigned sum = 0u;
    for (unsigned i = 2u; i < AR8030_REC_HEADER_LEN; i++) sum += h[i];
    h[1] = (uint8_t)(sum & 0xffu);
}

/* Fill *h (42 B, byte 0 must be 0x80). ext bytes follow at h+42 before payload. */
static inline void ar8030_test_write_header(uint8_t *h, uint32_t pay_len, uint16_t pic,
                                            uint8_t ext_len, uint8_t slice_byte) {
    memset(h, 0, AR8030_REC_HEADER_LEN);
    h[0] = AR8030_REC_HEADER_MAGIC;
    h[4] = (uint8_t)(pay_len & 0xffu);
    h[5] = (uint8_t)((pay_len >> 8) & 0xffu);
    h[6] = (uint8_t)((pay_len >> 16) & 0xffu);
    h[7] = (uint8_t)((pay_len >> 24) & 0xffu);
    h[12] = (uint8_t)(pic & 0xffu);
    h[13] = (uint8_t)(pic >> 8);
    h[31] = ext_len;
    h[AR8030_REC_SLICE] = slice_byte;
    ar8030_test_header_checksum(h);
}

/* Optional XOR TLV (kind 2, total length 6) at h+AR8030_REC_HEADER_LEN; needs ext_len >= 6. */
static inline void ar8030_test_write_xor_tlv(uint8_t *ext, uint32_t xor_val) {
    ext[0] = 6u;
    ext[1] = 2u;
    ext[2] = (uint8_t)(xor_val & 0xffu);
    ext[3] = (uint8_t)((xor_val >> 8) & 0xffu);
    ext[4] = (uint8_t)((xor_val >> 16) & 0xffu);
    ext[5] = (uint8_t)((xor_val >> 24) & 0xffu);
}

/* Annex-B start code + record; returns total wire length. rec_only_len = bytes at h (no start code). */
static inline size_t ar8030_test_wire_record(uint8_t *wire, uint8_t *h, const uint8_t *pay, size_t pay_len,
                                             uint16_t pic, uint8_t ext_len, uint8_t slice_byte,
                                             int with_xor_tlv) {
    wire[0] = 0u;
    wire[1] = 0u;
    wire[2] = 1u;
    ar8030_test_write_header(h, (uint32_t)pay_len, pic, ext_len, slice_byte);
    uint8_t *ext = h + AR8030_REC_HEADER_LEN;
    if (with_xor_tlv) {
        const uint32_t x = ar8030_test_payload_xor(pay, pay_len);
        ar8030_test_write_xor_tlv(ext, x);
    }
    memcpy(h + AR8030_REC_HEADER_LEN + ext_len, pay, pay_len);
    const size_t tail = AR8030_REC_HEADER_LEN + ext_len + pay_len;
    h[tail + 0] = 0xee;
    h[tail + 1] = 0x29;
    h[tail + 2] = 0x55;
    h[tail + 3] = 0x9f;
    memcpy(wire + 3u, h, tail + 4u);
    return 3u + tail + 4u;
}

/* Minimal H.265 payload: VPS + IDR first slice (key). */
static inline size_t ar8030_test_key_payload(uint8_t *pay, size_t cap) {
    size_t n = 0u;
    static const uint8_t vps[] = { 0, 0, 0, 1, 32u << 1, 1, 0x0c };
    static const uint8_t idr[] = { 0, 0, 0, 1, 19u << 1, 1, 0x80, 0xaa, 0xbb };
    if (cap < sizeof vps + sizeof idr) return 0u;
    memcpy(pay + n, vps, sizeof vps);
    n += sizeof vps;
    memcpy(pay + n, idr, sizeof idr);
    n += sizeof idr;
    return n;
}

#define AR8030_TEST_SLICE_LEN 12u

/* One P slice with its start code; `tag` tells it from the others. Only a picture's first slice has `first_slice`. */
static inline size_t ar8030_test_slice_payload(uint8_t *pay, size_t cap, int first_slice, uint8_t tag) {
    const uint8_t nal[AR8030_TEST_SLICE_LEN] = { 0, 0, 0, 1, 1u << 1, 1, first_slice ? 0x80u : 0x40u,
                                                 tag, tag, tag, tag, tag };
    if (cap < sizeof nal) return 0u;
    memcpy(pay, nal, sizeof nal);
    return sizeof nal;
}

/* What the decoder must get for the payloads above, written out by hand */
#define AR8030_TEST_KEY_AU 0, 0, 0, 1, 0x40, 1, 0x0c, 0, 0, 0, 1, 0x26, 1, 0x80, 0xaa, 0xbb
#define AR8030_TEST_FIRST_AU(t) 0, 0, 0, 1, 2, 1, 0x80, t, t, t, t, t
#define AR8030_TEST_LATER_AU(t) 0, 0, 0, 1, 2, 1, 0x40, t, t, t, t, t

#endif /* FPVOS_AR8030_STREAM_TEST_UTIL_H */
