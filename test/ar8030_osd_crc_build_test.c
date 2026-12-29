/*
 * ar8030_osd_crc_build_test.c — CRC-32C, init, build_air_cmd error paths and wire layout.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "ar8030_osd.h"
#include "ar8030_osd_util.h"

static void test_init_and_push_null(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(NULL);
    ar8030_osd_init(&p);
    assert(p.air.temp_c == AR8030_NO_TEMP);
    assert(p.air.low_power == -1 && p.air.encoder == -1 && p.air.camera_off == -1 && p.air.paused == -1);
    assert(p.air.low_setting == -1 && p.screen.count == 0u && p.msp_len == 0u && p.info_len == 0u);
    assert(ar8030_osd_push(NULL, (const uint8_t *)"x", 1u) == 0);
    assert(ar8030_osd_push(&p, NULL, 1u) == 0);
}

/* CRC-32C of "123456789" is 0xe3069283 (published: init and final XOR all ones). Starting from all ones is the same as
 * turning over the first four bytes, so from 0 and without the final XOR it is that value turned over. */
static void test_crc32c_vectors(void) {
    uint8_t d[9];
    memcpy(d, "123456789", 9u);
    for (int i = 0; i < 4; i++) d[i] ^= 0xffu;
    assert(ar8030_crc32c_raw(d, sizeof d) == (0xe3069283u ^ 0xffffffffu));
}

/* The helper the MSP frames are built with, against the published check value of CRC-8/DVB-S2 */
static void test_msp_crc8_vector(void) { assert(test_msp_crc8((const uint8_t *)"123456789", 9u) == 0xbcu); }

static void test_build_air_cmd_errors(void) {
    uint8_t out[200];
    uint8_t one = 1u;
    assert(ar8030_build_air_cmd(0u, AR8030_CMD_KEYFRAME, &one, 1u, NULL, sizeof out) == -1);
    assert(ar8030_build_air_cmd(0u, AR8030_CMD_KEYFRAME, NULL, 1u, out, sizeof out) == -1);
    assert(ar8030_build_air_cmd(0u, AR8030_CMD_KEYFRAME, NULL, 0u, out, sizeof out) >= 0);
    assert(ar8030_build_air_cmd(0u, AR8030_CMD_KEYFRAME, &one, 89u, out, sizeof out) == -1);
    assert(ar8030_build_air_cmd(0u, AR8030_CMD_KEYFRAME, &one, 88u, out, 50u) == -2);
}

static void test_build_air_cmd_layout(void) {
    uint8_t out[120];
    uint8_t pay[88];
    for (size_t i = 0u; i < sizeof pay; i++) pay[i] = (uint8_t)(i + 1u);
    for (size_t plen = 0u; plen <= 88u; plen++) {
        const int n = ar8030_build_air_cmd((uint8_t)(plen + 3u), AR8030_CMD_POWER, plen ? pay : NULL, plen, out, sizeof out);
        const size_t body = 7u + plen + 1u;
        const size_t total = body + 4u;
        assert(n == (int)total);
        assert(out[0] == 0xfeu && out[1] == 0xa5u);
        assert(out[3] == (uint8_t)(plen + 3u));
        assert(out[6] == AR8030_CMD_POWER);
        const uint32_t n_field = (uint32_t)(plen + 1u) << 4;
        assert(out[4] == (uint8_t)(n_field & 0xffu));
        assert(out[5] == (uint8_t)(n_field >> 8));
        assert(out[2] == (uint8_t)((out[3] + out[4] + out[5]) & 0xffu));
        if (plen) assert(memcmp(out + 7u, pay, plen) == 0);
        assert(out[7u + plen] == 0u);
        const uint32_t crc = ar8030_crc32c_raw(out, body);
        assert(out[body + 0u] == (uint8_t)(crc & 0xffu));
        assert(out[body + 1u] == (uint8_t)(crc >> 8));
        assert(out[body + 2u] == (uint8_t)(crc >> 16));
        assert(out[body + 3u] == (uint8_t)(crc >> 24));
        /* room for exactly this one, and for one byte less */
        uint8_t exact[100], small[100];
        memset(small, 0xeeu, sizeof small);
        assert(ar8030_build_air_cmd((uint8_t)(plen + 3u), AR8030_CMD_POWER, plen ? pay : NULL, plen, exact, total) == (int)total);
        assert(!memcmp(exact, out, total));
        assert(ar8030_build_air_cmd((uint8_t)(plen + 3u), AR8030_CMD_POWER, plen ? pay : NULL, plen, small, total - 1u) == -2);
        for (size_t i = 0u; i < sizeof small; i++) assert(small[i] == 0xeeu);
    }
    uint8_t w = 5u;
    const int cn = ar8030_build_air_cmd(9u, AR8030_CMD_WIDTH, &w, 1u, out, sizeof out);
    /* its CRC-32C is from a table-driven one written apart from this code and checked with the published value above */
    static const uint8_t k_wire[13] = { 0xfe, 0xa5, 0x29, 0x09, 0x20, 0x00, 0x24, 0x05, 0x00, 0xa7, 0x5c, 0xe2, 0x9f };
    assert(cn == 13 && !memcmp(out, k_wire, sizeof k_wire));
}

int main(void) {
    test_init_and_push_null();
    test_crc32c_vectors();
    test_msp_crc8_vector();
    test_build_air_cmd_errors();
    test_build_air_cmd_layout();
    printf("ar8030_osd_crc_build_test: OK\n");
    return 0;
}
