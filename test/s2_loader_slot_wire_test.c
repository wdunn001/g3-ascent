/*
 * s2_loader_slot_wire_test.c — FIQ slot normalization (s2_fiq_slot_copy) and AP
 * telemetry field layout in CMD_STREAM_DUPLEX slots, via the host stub build of
 * service/s2_loader.c (no Android/USB). Layout checks are from include/s2_loader.h.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "fpvos_burst.h"
#include "s2_loader.h"

static void wr_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static uint32_t rd_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void slot_pay(uint8_t slot[S2_FIQ_SLOT_BYTES], uint32_t pay) {
    memset(slot, 0, S2_FIQ_SLOT_BYTES);
    wr_le32(slot + 28u, pay);
}

/* Same layout moves as stream_impl's slot_unfold (for building normalized inputs). */
static void normalize_words_slot(uint8_t slot[S2_FIQ_SLOT_BYTES]) {
    memcpy(slot + S2_FIQ_TLM_OFF, slot + S2_WIRE_WORDS_TLM, S2_WIRE_TLM_BYTES);
    memcpy(slot + S2_FIQ_SLOT_BYTES - 4u, slot + S2_WIRE_WORDS - 4u, 4u);
}

static void normalize_burst_slot(uint8_t slot[S2_FIQ_SLOT_BYTES]) {
    memcpy(slot + S2_FIQ_TLM_OFF, slot + FPVOS_BURST_SLOT_TLM, S2_WIRE_TLM_BYTES);
    memcpy(slot + S2_FIQ_SLOT_BYTES - 4u, slot + FPVOS_BURST_SLOT - 4u, 4u);
}

static void normalize_half_slot(uint8_t slot[S2_FIQ_SLOT_BYTES], size_t wire) {
    memcpy(slot + S2_FIQ_TLM_OFF, slot + S2_FIQ_TLM_OFF - wire, S2_FIQ_SLOT_BYTES - S2_FIQ_TLM_OFF);
}

int main(void) {
    uint8_t src[S2_FIQ_SLOT_BYTES], dst[S2_FIQ_SLOT_BYTES];

    _Static_assert(S2_WIRE_WORDS_TLM + S2_WIRE_TLM_BYTES + 4u <= S2_WIRE_WORDS, "short usb slot tail fits");
    _Static_assert(FPVOS_BURST_SLOT_TLM + S2_WIRE_TLM_BYTES + 4u <= FPVOS_BURST_SLOT, "burst slot tail fits");
    _Static_assert(S2_FIQ_TLM_OFF + 128u <= S2_FIQ_SLOT_BYTES, "tlm+tail in canonical slot");

    /* Wire-shaped staging, then unfold, then copy: canonical telemetry wins over wire offsets. */
    slot_pay(src, S2_FIQ_WORDS_BYTES);
    memset(src + S2_WIRE_WORDS_TLM, 0x5c, S2_WIRE_TLM_BYTES);
    wr_le32(src + S2_WIRE_WORDS - 4u, 0x0badf00du);
    normalize_words_slot(src);
    memset(src + S2_WIRE_WORDS_TLM, 0xa0, S2_WIRE_TLM_BYTES);
    s2_fiq_slot_copy(dst, src);
    assert(dst[S2_FIQ_TLM_OFF] == 0x5c);
    assert(rd_le32(dst + S2_FIQ_SLOT_BYTES - 4u) == 0x0badf00du);

    slot_pay(src, (uint32_t)S2_FIQ_BURST_BYTES);
    memset(src + FPVOS_BURST_SLOT_TLM, 0x6d, S2_WIRE_TLM_BYTES);
    wr_le32(src + FPVOS_BURST_SLOT - 4u, 0xc0ffee00u);
    normalize_burst_slot(src);
    s2_fiq_slot_copy(dst, src);
    assert(dst[S2_FIQ_TLM_OFF] == 0x6d);
    assert(rd_le32(dst + S2_FIQ_SLOT_BYTES - 4u) == 0xc0ffee00u);

    slot_pay(src, S2_FIQ_DDC_BYTES);
    const size_t half = S2_FIQ_SLOT_BYTES / 2u;
    memset(src + S2_FIQ_TLM_OFF - half, 0x7e, (size_t)S2_FIQ_SLOT_BYTES - S2_FIQ_TLM_OFF);
    normalize_half_slot(src, half);
    s2_fiq_slot_copy(dst, src);
    assert(dst[S2_FIQ_TLM_OFF] == 0x7e);

    slot_pay(src, S2_FIQ_PAYLOAD_BYTES);
    src[8] = 0x42;
    s2_fiq_slot_copy(dst, src);
    assert(dst[8] == 0x42);

    uint32_t tlm[16];
    for (unsigned i = 0; i < 16u; i++) tlm[i] = i + 1u;
    tlm[14] = 0x31535854u;
    tlm[15] = (2u << 0) | (7u << 4) | (0x155u << 8);
    memcpy(src + S2_FIQ_TLM_OFF, tlm, sizeof tlm);
    s2_sched_tlm sched;
    s2_sched_tlm_from_slot(src, &sched);
    assert(sched.cur_gen == 1u && sched.enabled == 1u && sched.slot_state[0] == 2u && sched.slot_state[1] == 7u);
    assert(sched.slot_seq_lo[0] == 0x155u);

    puts("s2_loader_slot_wire_test: OK");
    return 0;
}