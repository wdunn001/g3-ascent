/*
 * ar8030_record_validate_test.c — host tests for 0x80 record validation.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_stream.h"
#include "ar8030_stream_test_util.h"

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

/* A whole record written out. Bytes 2 to 41 add up to 4 + 90 + 1 + 2 + 5 + 0xd0 + 2 + 0x40 = 0x178. */
static int test_validate_literal_record(void) {
    static const uint8_t k_rec[50] = {
        0x80, 0x78, 0, 0, 4, 0, 0, 0, 0, 90, 0, 0, 1, 2, 0x00, 0x05, 0xd0, 0x02, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x40, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0xa1, 0xa2, 0xa3, 0xa4, 0xee, 0x29, 0x55, 0x9f,
    };
    CHECK(ar8030_record_validate(k_rec, sizeof k_rec) == 0);
    for (size_t i = 0u; i < AR8030_REC_HEADER_LEN; i++) {
        uint8_t bad[sizeof k_rec];
        memcpy(bad, k_rec, sizeof bad);
        bad[i] ^= 1u;
        CHECK(ar8030_record_validate(bad, sizeof bad) == -1);
    }
    return 0;
}

static int test_validate_ok_minimal_and_tlv(void) {
    /* The words 0x40302010 and 0x04030201 */
    static const uint8_t pay[8] = { 0x10, 0x20, 0x30, 0x40, 0x01, 0x02, 0x03, 0x04 };
    uint8_t h[128], wire[128];

    size_t n = ar8030_test_wire_record(wire, h, pay, sizeof pay, 1u, 0u, 0u, 0);
    CHECK(ar8030_record_validate(h, n - 3u) == 0);

    n = ar8030_test_wire_record(wire, h, pay, sizeof pay, 2u, 6u, 0u, 0);
    ar8030_test_write_xor_tlv(h + AR8030_REC_HEADER_LEN, 0x44332211u);
    CHECK(ar8030_record_validate(h, n - 3u) == 0);
    for (size_t i = 0u; i < 4u + sizeof pay; i++) { /* the four bytes of the XOR, then the payload */
        h[AR8030_REC_HEADER_LEN + 2u + i] ^= 1u;
        CHECK(ar8030_record_validate(h, n - 3u) == -5);
        h[AR8030_REC_HEADER_LEN + 2u + i] ^= 1u;
    }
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
    static const uint8_t pay[12] = { 0x10, 0x20, 0x30, 0x40, 1, 2, 3, 4, 0x80, 0, 0, 0x08 };
    uint8_t h[192];
    ar8030_test_write_header(h, (uint32_t)sizeof pay, 1u, 18u, 0u);
    uint8_t *ext = h + AR8030_REC_HEADER_LEN;
    ext[0] = 4u;
    ext[1] = 9u;
    ext[2] = 0xaa;
    ext[3] = 0xbb;
    ar8030_test_write_xor_tlv(ext + 4u, 0x12345678u);
    ext[5] = 9u; /* as long as an XOR, but of another kind */
    ar8030_test_write_xor_tlv(ext + 10u, 0x4c332291u);
    memcpy(h + AR8030_REC_HEADER_LEN + 18u, pay, sizeof pay);
    const size_t tail = AR8030_REC_HEADER_LEN + 18u + sizeof pay;
    h[tail + 0] = 0xee;
    h[tail + 1] = 0x29;
    h[tail + 2] = 0x55;
    h[tail + 3] = 0x9f;
    ar8030_test_header_checksum(h);
    CHECK(ar8030_record_validate(h, tail + 4u) == 0);
    h[AR8030_REC_HEADER_LEN + 18u] ^= 1u; /* the XOR behind the other TLVs is still checked */
    CHECK(ar8030_record_validate(h, tail + 4u) == -5);

    ext[0] = 1u; /* no length to go on by: the walk ends, and the XOR is not found */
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
    if (test_validate_literal_record()) return 1;
    if (test_validate_ok_minimal_and_tlv()) return 1;
    if (test_validate_header_and_length_errors()) return 1;
    if (test_validate_tlv_walk_and_skip()) return 1;
    if (test_validate_partial_word_xor()) return 1;
    printf("ar8030_record_validate_test: all tests passed\n");
    return 0;
}
