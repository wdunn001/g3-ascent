/*
 * open8030_mac_test_common.h — reference CRC / endian helpers for host tests.
 * Polynomials and wire rules from include/open8030_mac.h (wireless-protocol.md).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef OPEN8030_MAC_TEST_COMMON_H
#define OPEN8030_MAC_TEST_COMMON_H

#include "open8030_mac.h"

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static inline uint16_t ref_rd_le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t ref_rd_le32(const uint8_t *p) {
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

static inline void ref_wr_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static inline void ref_wr_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

/* CRC-16/XMODEM: poly 0x1021, init 0, MSB-first per bit, no final XOR. */
static inline uint16_t ref_crc16_step(uint16_t crc, uint8_t byte) {
    crc ^= (uint16_t)((uint16_t)byte << 8);
    for (int bit = 0; bit < 8; bit++) {
        if (crc & 0x8000u) crc = (uint16_t)((crc << 1) ^ 0x1021u);
        else crc = (uint16_t)(crc << 1);
    }
    return crc;
}

static inline uint16_t ref_crc16(const uint8_t *data, size_t len) {
    uint16_t crc = 0u;
    for (size_t i = 0; i < len; i++) crc = ref_crc16_step(crc, data[i]);
    return crc;
}

/* MAC / DEV header variant: treat bytes 2 and 3 as zero while computing. */
static inline uint16_t ref_crc16_zero_bytes_2_3(const uint8_t *data, size_t len) {
    uint16_t crc = 0u;
    for (size_t i = 0; i < len; i++) {
        uint8_t b = (i == 2u || i == 3u) ? 0u : data[i];
        crc = ref_crc16_step(crc, b);
    }
    return crc;
}

/* Lookup CRC-8 (release-specific basis table in header). */
static inline uint8_t ref_crc8_step(uint8_t x) {
    static const uint8_t k_basis[8] = { 0x04u, 0x08u, 0x10u, 0x20u, 0x23u, 0x25u, 0x29u, 0x31u };
    if (x >= 248u) return 0u;
    uint8_t out = 0u;
    for (int b = 0; b < 8; b++) {
        if (x & (1u << b)) out ^= k_basis[b];
    }
    return out;
}

static inline uint8_t ref_crc8_update(uint8_t acc, const uint8_t *data, size_t len) {
    for (size_t i = 0; i < len; i++) acc = ref_crc8_step((uint8_t)(acc ^ data[i]));
    return acc;
}

/* AP full message CRC: byte 2 treated as zero during accumulation. */
static inline uint8_t ref_ap_full_crc(const uint8_t *buf, uint8_t declared) {
    uint8_t acc = 0u;
    for (uint8_t i = 0; i < declared; i++) {
        uint8_t b = (i == 2u) ? 0u : buf[i];
        acc = ref_crc8_step((uint8_t)(acc ^ b));
    }
    return acc;
}

/* Build a valid 0x58 MAC packet; returns total wire length or 0 on error. */
static inline size_t ref_build_mac(uint8_t *buf, size_t cap, uint8_t seq, uint8_t opaque,
                                   const uint8_t *outband, uint8_t outband_len,
                                   const uint8_t *payloads[], const uint32_t *payload_lens,
                                   const uint8_t *payload_ports, const uint8_t *payload_flags,
                                   uint8_t payload_count) {
    if (payload_count > OPEN8030_MAX_DESCRIPTORS) return 0u;
    size_t hdr_len = 8u + (size_t)payload_count * 4u;
    size_t outband_aligned = ((size_t)outband_len + 3u) & ~(size_t)3u;
    size_t body = 0u;
    for (uint8_t i = 0; i < payload_count; i++) body += (size_t)payload_lens[i];
    size_t total = hdr_len + outband_aligned + body;
    if (cap < total) return 0u;

    memset(buf, 0, total);
    buf[0] = OPEN8030_MAC_MAGIC;
    buf[1] = 0u;
    buf[4] = seq;
    buf[5] = opaque;
    buf[6] = outband_len;
    buf[7] = payload_count;

    for (uint8_t i = 0; i < payload_count; i++) {
        uint32_t desc = (payload_lens[i] << 12)
                      | ((uint32_t)payload_flags[i] << 8)
                      | (uint32_t)payload_ports[i];
        ref_wr_le32(buf + 8u + (size_t)i * 4u, desc);
    }
    ref_wr_le16(buf + 2, ref_crc16_zero_bytes_2_3(buf, hdr_len));

    if (outband_len > 0u && outband != NULL) memcpy(buf + hdr_len, outband, outband_len);
    size_t pos = hdr_len + outband_aligned;
    for (uint8_t i = 0; i < payload_count; i++) {
        if (payload_lens[i] > 0u && payloads[i] != NULL)
            memcpy(buf + pos, payloads[i], (size_t)payload_lens[i]);
        pos += (size_t)payload_lens[i];
    }
    assert(pos == total);
    (void)pos;
    return total;
}

#endif /* OPEN8030_MAC_TEST_COMMON_H */