/*
 * open8030_dev_test_util.h — helpers for host tests (not linked into product).
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef FPVOS_OPEN8030_DEV_TEST_UTIL_H
#define FPVOS_OPEN8030_DEV_TEST_UTIL_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "open8030_mac.h"

static inline void o8030_wr_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

/* Build a valid AP full-control outband blob (CRC-8, optional ext2 peer list). */
static inline size_t o8030_ap_full_outband(uint8_t seq, uint8_t ch, uint8_t slot_bmp,
                                           const uint8_t peer_id[4],
                                           const uint8_t *allowed_id,
                                           uint8_t ext_bits_extra,
                                           uint8_t out[200]) {
    memset(out, 0, 200);
    out[1] = seq;
    out[3] = 0x01;
    out[4] = slot_bmp;
    out[6] = ch;
    out[7] = ch;
    memcpy(out + 8, peer_id, 4u);
    out[12] = 0x01;
    out[13] = 0x00;
    size_t p = 32u;
    uint32_t ext_bmp = 0x08u | (uint32_t)ext_bits_extra;
    if (allowed_id) ext_bmp |= 0x04u;
    o8030_wr_le32(out + 28, ext_bmp);
    if (allowed_id) {
        out[p++] = 1u;
        memcpy(out + p, allowed_id, 4u);
        p += 4u;
    }
    out[p++] = 1u;
    out[p++] = 0x50u;
    out[0] = (uint8_t)p;
    uint8_t acc = 0u;
    for (size_t i = 0u; i < p; i++) {
        uint8_t b = (i == 2u) ? 0u : out[i];
        acc = open8030_crc8_step((uint8_t)(acc ^ b));
    }
    out[2] = acc;
    return p;
}

static inline void o8030_ap_compact(uint8_t seq, uint8_t ap_state, uint8_t slot_flag,
                                    uint8_t out[6]) {
    memset(out, 0, 6u);
    out[1] = seq;
    out[2] = 0xabu;
    out[3] = (uint8_t)((ap_state & 3u) | (uint8_t)((slot_flag & 1u) << 2));
    out[4] = 0x55u;
    out[5] = 0x01u;
    out[0] = open8030_crc8_update(0u, out + 1, 5u);
}

static inline size_t o8030_ap_ext_bytes(uint32_t ext_bmp, const uint8_t *ext1, uint8_t ext1_len,
                                        const uint8_t *ext2, uint8_t ext2_len,
                                        const uint8_t peers[][4], uint8_t peer_cnt,
                                        const uint8_t *ext3, uint8_t ext3_len,
                                        uint8_t *out, size_t cap) {
    if (cap < 4u) return 0u;
    o8030_wr_le32(out, ext_bmp);
    size_t p = 4u;
    if (ext_bmp & 0x01u) {
        if (p + 1u + ext1_len > cap) return 0u;
        out[p++] = ext1_len;
        if (ext1_len) memcpy(out + p, ext1, ext1_len);
        p += ext1_len;
    }
    if (ext_bmp & 0x02u) {
        if (p + 1u + ext2_len > cap) return 0u;
        out[p++] = ext2_len;
        if (ext2_len) memcpy(out + p, ext2, ext2_len);
        p += ext2_len;
    }
    if (ext_bmp & 0x04u) {
        if (p + 1u + (size_t)peer_cnt * 4u > cap) return 0u;
        out[p++] = peer_cnt;
        for (uint8_t i = 0u; i < peer_cnt; i++) memcpy(out + p + i * 4u, peers[i], 4u);
        p += (size_t)peer_cnt * 4u;
    }
    if (ext_bmp & 0x08u) {
        if (p + 1u + ext3_len > cap) return 0u;
        out[p++] = ext3_len;
        if (ext3_len) memcpy(out + p, ext3, ext3_len);
        p += ext3_len;
    }
    return p;
}

#endif