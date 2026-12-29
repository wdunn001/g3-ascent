/*
 * ar8030_stream_test_util.h — wire builders for ar8030_stream host tests.
 *
 * Record layout per include/ar8030_stream.h (not copied from service code).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef FPVOS_AR8030_STREAM_TEST_UTIL_H
#define FPVOS_AR8030_STREAM_TEST_UTIL_H

#include "ar8030_stream.h"

#include <string.h>

static inline uint32_t ar8030_test_payload_xor(const uint8_t *pay, size_t pay_len) {
    uint32_t x = 0u;
    const size_t full_words = pay_len & ~(size_t)3u;
    for (size_t i = 0u; i < pay_len; i++) {
        const unsigned shift = (i < full_words) ? (unsigned)(8u * (i & 3u)) : 0u;
        x ^= (uint32_t)pay[i] << shift;
    }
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

/* P-slice payload (type 1, first slice flag in byte 6). */
static inline size_t ar8030_test_p_payload(uint8_t *pay, size_t cap) {
    if (cap < 11u) return 0u;
    pay[0] = 0;
    pay[1] = 0;
    pay[2] = 0;
    pay[3] = 1;
    pay[4] = (1u << 1);
    pay[5] = 1;
    pay[6] = 0x80;
    pay[7] = 0x5a;
    pay[8] = 0x5a;
    pay[9] = 0x5a;
    pay[10] = 0x5a;
    return 11u;
}

/* Bytes in decoder AU if handle_unit ingests payload bytes pay[0..len) (00 00 01 scan). */
static inline size_t ar8030_test_au_size_from_payload(const uint8_t *pay, size_t len) {
    size_t total = 0u;
    for (size_t at = 0u; at + 3u <= len; ) {
        size_t i = at;
        for (; i + 3u <= len; i++) {
            if (pay[i] == 0u && pay[i + 1u] == 0u && pay[i + 2u] == 1u) break;
        }
        if (i + 3u > len) break;
        size_t next = i + 3u;
        for (; next + 3u <= len; next++) {
            if (pay[next] == 0u && pay[next + 1u] == 0u && pay[next + 2u] == 1u) break;
        }
        const size_t end = (next + 3u > len) ? len : next;
        size_t body = end - i - 3u;
        const size_t base = i + 3u;
        while (body > 0u && pay[base + body - 1u] == 0u) body--;
        total += 4u + body;
        at = end;
    }
    return total;
}

static inline size_t ar8030_test_slice_payload(uint8_t *pay, size_t cap, int first_slice, int idr) {
    if (cap < 11u) return 0u;
    pay[0] = 0;
    pay[1] = 0;
    pay[2] = 0;
    pay[3] = 1;
    pay[4] = (uint8_t)((idr ? 19u : 1u) << 1);
    pay[5] = 1;
    pay[6] = (uint8_t)(first_slice ? 0x80u : 0x40u);
    memset(pay + 7, (uint8_t)(0x30u + (idr ? 1u : 0u)), 4u);
    return 11u;
}

#endif /* FPVOS_AR8030_STREAM_TEST_UTIL_H */