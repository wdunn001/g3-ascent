/*
 * open8030_mac_test_common.h — host-test helpers for service/open8030_mac.c.
 *
 * ref_crc16 / ref_crc16_zero_bytes_2_3: MSB-first CRC-16/XMODEM (poly 0x1021,
 * init 0, no final XOR) per include/open8030_mac.h. ref_crc16_table_entry runs
 * the same bit-at-a-time step as crc16_step() in open8030_mac.c; the independent
 * anchor is the "123456789" -> 0x31C3 check value (CRC-16/XMODEM catalog vector).
 *
 * CRC-8 lookup, AP-full wire layout, and MAC descriptor packing are not
 * specified in include/ or docs/ in this tree. Tests that need valid CRC-8 or
 * full MAC frames use hand-built byte vectors (computed offline); those are
 * labeled characterization in the individual test files.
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

static inline uint16_t ref_crc16_table_entry(uint8_t idx) {
    uint16_t crc = (uint16_t)((uint16_t)idx << 8);
    for (int bit = 0; bit < 8; bit++) {
        if (crc & 0x8000u) crc = (uint16_t)((crc << 1) ^ 0x1021u);
        else crc = (uint16_t)(crc << 1);
    }
    return crc;
}

static inline uint16_t ref_crc16(const uint8_t *data, size_t len) {
    uint16_t crc = 0u;
    for (size_t i = 0; i < len; i++) {
        const uint8_t mix = (uint8_t)((crc >> 8) ^ data[i]);
        crc = (uint16_t)((crc << 8) ^ ref_crc16_table_entry(mix));
    }
    return crc;
}

/* MAC / DEV header variant: bytes 2 and 3 participate as zero in the CRC input. */
static inline uint16_t ref_crc16_zero_bytes_2_3(const uint8_t *data, size_t len) {
    uint16_t crc = 0u;
    for (size_t i = 0; i < len; i++) {
        const uint8_t b = (i == 2u || i == 3u) ? 0u : data[i];
        const uint8_t mix = (uint8_t)((crc >> 8) ^ b);
        crc = (uint16_t)((crc << 8) ^ ref_crc16_table_entry(mix));
    }
    return crc;
}

/*
 * AP-full CRC-8: scan declared bytes with index 2 treated as zero (same rule as
 * the implementation; not spelled out in include/).
 */
static inline void ref_ap_full_store_crc8(uint8_t *buf, uint8_t declared_len) {
    uint8_t acc = 0u;
    for (uint8_t i = 0u; i < declared_len; i++) {
        const uint8_t b = (i == 2u) ? 0u : buf[i];
        acc = open8030_crc8_step((uint8_t)(acc ^ b));
    }
    buf[2] = acc;
}

#endif /* OPEN8030_MAC_TEST_COMMON_H */