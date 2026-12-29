/*
 * ar8030_osd_type45_test.c — FE A5 type 4 (version) and type 5 (periodic air report).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "ar8030_osd.h"
#include "ar8030_osd_util.h"

static void test_type5_fields(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    uint8_t rep[64];
    memset(rep, 0, sizeof rep);
    const size_t len = 39u;
    test_fe_a5_hdr(rep, 4u, len, 5u);
    rep[7] = (uint8_t)(int8_t)52;
    rep[15] = 50u;
    rep[16] = 1u; /* power LE 306 */
    rep[35] = (uint8_t)(1u | (1u << 1) | (1u << 2) | (1u << 3));
    rep[36] = 80u; /* 20.0 dBm */
    rep[43] = 9u;
    rep[44] = 0x4cu; /* not_sent low nibble */
    assert(ar8030_osd_push(&p, rep, 7u + len) == 0);
    assert(p.air.count == 1u);
    assert(p.air.temp_c == 52);
    assert(p.air.power == 306u);
    assert(p.air.low_power == 1 && p.air.encoder == 1 && p.air.paused == 1 && p.air.camera_off == 1);
    assert(p.air.no_picture == 9u && p.air.not_sent == 12u);
    assert(p.air.dbm4 == 80u && p.air.dbm > 19.9f && p.air.dbm < 20.1f);

    rep[7] = 0u;
    assert(ar8030_osd_push(&p, rep, sizeof rep) == 0 && p.air.temp_c == AR8030_NO_TEMP);
    rep[7] = 127u;
    assert(ar8030_osd_push(&p, rep, sizeof rep) == 0 && p.air.temp_c == AR8030_NO_TEMP);
    rep[7] = (uint8_t)(int8_t)(-5);
    assert(ar8030_osd_push(&p, rep, sizeof rep) == 0 && p.air.temp_c == -5);

    rep[36] = 0u;
    const float before = p.air.dbm;
    assert(ar8030_osd_push(&p, rep, sizeof rep) == 0);
    assert(p.air.dbm == before); /* zero raw: no smoothing sample */

    rep[36] = 88u;
    assert(ar8030_osd_push(&p, rep, sizeof rep) == 0);
    assert(p.air.dbm > before && p.air.dbm < 22.5f);

    /* declared len >= 34 but fewer than 36 bytes in the buffer: status at i+35 not present */
    ar8030_osd_parser shorty;
    ar8030_osd_init(&shorty);
    test_fe_a5_hdr(rep, 5u, 34u, 5u);
    rep[35] = 0xffu;
    assert(ar8030_osd_push(&shorty, rep, 35u) == 0);
    assert(shorty.air.count == 1u);
    assert(shorty.air.low_power == -1 && shorty.air.encoder == -1 && shorty.air.paused == -1 && shorty.air.camera_off == -1);

    /* len < 39: skip no_picture / not_sent (leave prior values) */
    test_fe_a5_hdr(rep, 6u, 34u, 5u);
    rep[43] = 0xffu;
    const uint8_t old_np = p.air.no_picture;
    assert(ar8030_osd_push(&p, rep, 7u + 34u) == 0);
    assert(p.air.no_picture == old_np);
}

static void test_type5_dbm_smooth(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    uint8_t rep[48];
    memset(rep, 0, sizeof rep);
    test_fe_a5_hdr(rep, 0u, 39u, 5u);
    rep[7] = 40;
    rep[35] = 0u;
    rep[36] = 100u; /* 25.0 dBm */
    assert(ar8030_osd_push(&p, rep, sizeof rep) == 0);
    assert(p.air.dbm > 24.9f && p.air.dbm < 25.1f);
    rep[36] = 108u; /* 27.0 */
    assert(ar8030_osd_push(&p, rep, sizeof rep) == 0);
    /* EMA: prev + (cur-prev)/4 */
    assert(p.air.dbm > 25.3f && p.air.dbm < 25.6f);
}

static void test_type5_short_and_junk(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    uint8_t b[64];
    memset(b, 0, sizeof b);
    test_fe_a5_hdr(b, 1u, 33u, 5u); /* len 34 required */
    assert(ar8030_osd_push(&p, b, 7u + 33u) == 0 && p.air.count == 0u);
    test_fe_a5_hdr(b, 1u, 34u, 5u);
    assert(ar8030_osd_push(&p, b, 20u) == 0 && p.air.count == 0u); /* i+21 > n */
    b[0] = 0x00;
    b[1] = 0x01;
    b[2] = 0xfe;
    b[3] = 0xa5;
    test_fe_a5_hdr(b + 4, 2u, 39u, 5u);
    b[4 + 7] = 30;
    assert(ar8030_osd_push(&p, b, 4u + 7u + 39u) == 0 && p.air.count == 1u);
}

static void test_type4_version(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    uint8_t ver[32];
    memset(ver, 0, sizeof ver);
    test_fe_a5_hdr(ver, 3u, 16u, 4u);
    ver[7] = 'K';
    ver[8] = 'A';
    ver[10] = 0xc0u; /* fine + p864 */
    ver[21] = 1u;
    assert(p.air.low_setting == -1);
    assert(ar8030_osd_push(&p, ver, 7u + 16u) == 0);
    assert(p.air.versions == 1u);
    assert(p.air.low_setting == 1 && p.air.fine_power == 1 && p.air.p864 == 1);
    ver[21] = 0u;
    ver[10] = 0u;
    assert(ar8030_osd_push(&p, ver, sizeof ver) == 0);
    assert(p.air.low_setting == 0 && p.air.fine_power == 0 && p.air.p864 == 0);
    assert(ar8030_osd_push(&p, ver, 21u) == 0 && p.air.low_setting == 0); /* truncated */
    ver[7] = 'X';
    assert(ar8030_osd_push(&p, ver, sizeof ver) == 0 && p.air.fine_power == 0);
    test_fe_a5_hdr(ver, 4u, 15u, 4u); /* len < 16: need byte at i+21 (low_setting) */
    const uint32_t ver_n = p.air.versions;
    assert(ar8030_osd_push(&p, ver, sizeof ver) == 0 && p.air.versions == ver_n);
}

int main(void) {
    test_type5_fields();
    test_type5_dbm_smooth();
    test_type5_short_and_junk();
    test_type4_version();
    printf("ar8030_osd_type45_test: OK\n");
    return 0;
}
