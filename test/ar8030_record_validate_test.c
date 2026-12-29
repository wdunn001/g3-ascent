/*
 * ar8030_record_validate_test.c — host tests for 0x80 record validation.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_stream.h"
#include "ar8030_stream_test_util.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); return 1; } } while (0)

static int test_init_and_null_push(void) {
    ar8030_video_stream vs;
    uint8_t byte = 0u;
    CHECK(ar8030_stream_init(NULL, NULL, NULL, NULL) == -1);
    CHECK(ar8030_stream_init(&vs, NULL, NULL, NULL) == 0);
    ar8030_stream_push(NULL, &byte, 1u);
    ar8030_stream_push(&vs, NULL, 1u);
    ar8030_stream_push(&vs, &byte, 0u);
    ar8030_stream_free(&vs);
    return 0;
}

static int test_validate_ok_minimal_and_tlv(void) {
    uint8_t pay[16], rec[256], wire[280];
    memset(pay, 0x47, sizeof pay);

    uint8_t *h = rec;
    size_t n = ar8030_test_wire_record(wire, h, pay, sizeof pay, 1u, 0u, 0u, 0);
    CHECK(ar8030_record_validate(h, n - 3u) == 0);

    n = ar8030_test_wire_record(wire, h, pay, sizeof pay, 2u, 6u, 0u, 1);
    CHECK(ar8030_record_validate(h, n - 3u) == 0);

    h[44] ^= 1u;
    CHECK(ar8030_record_validate(h, n - 3u) == -5);
    return 0;
}

static int test_validate_header_and_length_errors(void) {
    uint8_t pay[8] = { 0 }, h[128];
    ar8030_test_write_header(h, 8u, 10u, 0u, 0u);

    CHECK(ar8030_record_validate(h, AR8030_REC_HEADER_LEN) == -3);
    CHECK(ar8030_record_validate(h, AR8030_REC_HEADER_LEN + 8u + 3u) == -3);

    memcpy(h + AR8030_REC_HEADER_LEN, pay, sizeof pay);
    h[AR8030_REC_HEADER_LEN + 8] = 0xee;
    h[AR8030_REC_HEADER_LEN + 9] = 0x29;
    h[AR8030_REC_HEADER_LEN + 10] = 0x55;
    h[AR8030_REC_HEADER_LEN + 11] = 0x00;
    CHECK(ar8030_record_validate(h, AR8030_REC_HEADER_LEN + 8u + 4u) == -4);

    h[AR8030_REC_HEADER_LEN + 11] = 0x9f;
    CHECK(ar8030_record_validate(h, AR8030_REC_HEADER_LEN + 8u + 4u) == 0);

    h[0] = 0x7fu;
    CHECK(ar8030_record_validate(h, sizeof h) == -1);
    h[0] = AR8030_REC_HEADER_MAGIC;
    h[2] ^= 1u;
    CHECK(ar8030_record_validate(h, sizeof h) == -1);

    ar8030_test_write_header(h, AR8030_STREAM_MAX_BUF, 1u, 0u, 0u);
    CHECK(ar8030_record_validate(h, AR8030_REC_HEADER_LEN + 16u) == -2);

    ar8030_test_write_header(h, AR8030_STREAM_MAX_BUF - 1u, 1u, 0u, 0u);
    CHECK(ar8030_record_validate(h, AR8030_REC_HEADER_LEN) == -3);
    return 0;
}

static int test_validate_tlv_walk_and_skip(void) {
    uint8_t pay[12] = { 0 }, h[192];
    ar8030_test_write_header(h, (uint32_t)sizeof pay, 1u, 12u, 0u);
    uint8_t *ext = h + AR8030_REC_HEADER_LEN;
    ext[0] = 4u;
    ext[1] = 9u;
    ext[2] = 0xaa;
    ext[3] = 0xbb;
    const uint32_t x = ar8030_test_payload_xor(pay, sizeof pay);
    ar8030_test_write_xor_tlv(ext + 4u, x);
    memcpy(h + AR8030_REC_HEADER_LEN + 12u, pay, sizeof pay);
    const size_t tail = AR8030_REC_HEADER_LEN + 12u + sizeof pay;
    h[tail + 0] = 0xee;
    h[tail + 1] = 0x29;
    h[tail + 2] = 0x55;
    h[tail + 3] = 0x9f;
    ar8030_test_header_checksum(h);
    CHECK(ar8030_record_validate(h, tail + 4u) == 0);
    h[AR8030_REC_HEADER_LEN + 12u] ^= 1u; /* the XOR behind the other TLV is still checked */
    CHECK(ar8030_record_validate(h, tail + 4u) == -5);
    h[AR8030_REC_HEADER_LEN + 12u] ^= 1u;

    ext[0] = 1u;
    CHECK(ar8030_record_validate(h, tail + 4u) == 0);
    return 0;
}

static int test_validate_partial_word_xor(void) {
    uint8_t pay[7], h[128];
    ar8030_test_write_header(h, 7u, 1u, 6u, 0u);
    for (size_t i = 0u; i < sizeof pay; i++) pay[i] = (uint8_t)(i + 1u);
    /* 01..07: the word 0x04030201, then 05, 06 and 07 into the low byte (a pin: the header does not say how) */
    ar8030_test_write_xor_tlv(h + AR8030_REC_HEADER_LEN, 0x04030205u);
    memcpy(h + AR8030_REC_HEADER_LEN + 6u, pay, sizeof pay);
    const size_t tail = AR8030_REC_HEADER_LEN + 6u + sizeof pay;
    h[tail + 0] = 0xee;
    h[tail + 1] = 0x29;
    h[tail + 2] = 0x55;
    h[tail + 3] = 0x9f;
    ar8030_test_header_checksum(h);
    CHECK(ar8030_record_validate(h, tail + 4u) == 0);
    h[tail - 1u] ^= 1u; /* the last byte, past the whole words */
    CHECK(ar8030_record_validate(h, tail + 4u) == -5);
    return 0;
}

int main(void) {
    if (test_init_and_null_push()) return 1;
    if (test_validate_ok_minimal_and_tlv()) return 1;
    if (test_validate_header_and_length_errors()) return 1;
    if (test_validate_tlv_walk_and_skip()) return 1;
    if (test_validate_partial_word_xor()) return 1;
    printf("ar8030_record_validate_test: all tests passed\n");
    return 0;
}