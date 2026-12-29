/*
 * ar8030_osd_util.h — host helpers for ar8030_osd unit tests (frames, MSP, CRC-8).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef AR8030_OSD_UTIL_H
#define AR8030_OSD_UTIL_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

static inline uint8_t test_crc8_dvb_s2(uint8_t crc, uint8_t v) {
    crc ^= v;
    for (int i = 0; i < 8; i++) {
        unsigned v2 = (unsigned)crc << 1;
        crc = (uint8_t)((crc & 0x80u) ? (v2 ^ 0xd5u) : v2);
    }
    return crc;
}

static inline uint8_t test_msp_crc8(const uint8_t *buf, size_t len) {
    uint8_t crc = 0;
    for (size_t i = 0; i < len; i++) crc = test_crc8_dvb_s2(crc, buf[i]);
    return crc;
}

/* The CRC-32C loop of ar8030_crc32c_raw(), to build frames with. It proves nothing about that one:
 * ar8030_osd_crc_build_test.c checks it against a published value. */
static inline uint32_t test_crc32c_ref(const uint8_t *data, size_t len) {
    uint32_t c = 0u;
    for (size_t i = 0u; i < len; i++) {
        c ^= data[i];
        for (int b = 0; b < 8; b++) c = (c & 1u) ? ((c >> 1) ^ 0x82f63b78u) : (c >> 1);
    }
    return c;
}

/* FE A5 air->ground header: `len` is payload length including the type byte at h[6]. */
static inline void test_fe_a5_hdr(uint8_t *h, uint8_t seq, size_t len, uint8_t type) {
    const uint32_t n_field = (uint32_t)len << 4;
    h[0] = 0xfeu;
    h[1] = 0xa5u;
    h[3] = seq;
    h[4] = (uint8_t)(n_field & 0xffu);
    h[5] = (uint8_t)(n_field >> 8);
    h[6] = type;
    h[2] = (uint8_t)((seq + h[4] + h[5]) & 0xffu);
}

/* MSP v2 with command 182 and DisplayPort payload after the 0x35 header bytes. */
static inline size_t test_msp_osd_pack(uint8_t *out, const uint8_t *dp, size_t dp_len) {
    size_t mp = 0u;
    out[mp++] = '$';
    out[mp++] = 'X';
    out[mp++] = '>';
    out[mp++] = 0u;
    out[mp++] = 182u;
    out[mp++] = 0u;
    out[mp++] = (uint8_t)(dp_len & 0xffu);
    out[mp++] = (uint8_t)(dp_len >> 8);
    memcpy(out + mp, dp, dp_len);
    mp += dp_len;
    out[mp] = test_msp_crc8(out + 3u, mp - 3u);
    return mp + 1u;
}

static inline size_t test_tel_type2(uint8_t *out, const uint8_t *msp, size_t msp_len) {
    const size_t plen = msp_len + 1u; /* type byte counts in `len` */
    test_fe_a5_hdr(out, 1u, plen, 2u);
    memcpy(out + 7u, msp, msp_len);
    out[7u + msp_len] = 0u; /* the parser wants one byte behind what the length counts, as frames on air have */
    return 7u + plen;
}

/* kestrel-air style info (type 0x50): key=value lines; pad, CRC-32C — same layout as ar8030_codecs_test. */
static inline size_t test_info_frame_build(uint8_t *out, size_t out_cap, const char *body, size_t body_len) {
    const size_t plen = body_len + 1u; /* FE A5 length includes type byte at out[6] */
    const size_t all = plen + 11u;
    if (out_cap < all) return 0u;
    memset(out, 0, all);
    test_fe_a5_hdr(out, 2u, plen, 0x50u);
    memcpy(out + 7u, body, body_len);
    out[6u + plen] = 0u;
    const uint32_t crc = test_crc32c_ref(out, 7u + plen);
    out[7u + plen + 0u] = (uint8_t)(crc & 0xffu);
    out[7u + plen + 1u] = (uint8_t)((crc >> 8) & 0xffu);
    out[7u + plen + 2u] = (uint8_t)((crc >> 16) & 0xffu);
    out[7u + plen + 3u] = (uint8_t)((crc >> 24) & 0xffu);
    return all;
}

#endif /* AR8030_OSD_UTIL_H */