/*
<<<<<<< HEAD
 * s2_loader_slot_wire_test.c — FIQ slot copy invariants (s2_fiq_slot_copy) and AP
=======
 * s2_loader_slot_wire_test.c — FIQ slot normalization (s2_fiq_slot_copy) and AP
>>>>>>> origin/main
 * telemetry field layout in CMD_STREAM_DUPLEX slots, via the host stub build of
 * service/s2_loader.c (no Android/USB). Layout checks are from include/s2_loader.h.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <stdint.h>
<<<<<<< HEAD
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
=======
#include <stdio.h>
#include <string.h>
>>>>>>> origin/main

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

<<<<<<< HEAD
static void on_alarm(int sig) { (void)sig; _exit(124); }

int main(void) {
    signal(SIGALRM, on_alarm);
    alarm(60);
=======
int main(void) {
>>>>>>> origin/main
    uint8_t src[S2_FIQ_SLOT_BYTES], dst[S2_FIQ_SLOT_BYTES];

    _Static_assert(S2_WIRE_WORDS_TLM + S2_WIRE_TLM_BYTES + 4u <= S2_WIRE_WORDS, "short usb slot tail fits");
    _Static_assert(FPVOS_BURST_SLOT_TLM + S2_WIRE_TLM_BYTES + 4u <= FPVOS_BURST_SLOT, "burst slot tail fits");
    _Static_assert(S2_FIQ_TLM_OFF + 128u <= S2_FIQ_SLOT_BYTES, "tlm+tail in canonical slot");

<<<<<<< HEAD
    slot_pay(src, S2_FIQ_WORDS_BYTES);
    memset(src + S2_WIRE_WORDS_TLM, 0x5c, S2_WIRE_TLM_BYTES);
    wr_le32(src + S2_WIRE_WORDS - 4u, 0x0badf00du);
    memset(src + S2_FIQ_TLM_OFF, 0xa0, S2_WIRE_TLM_BYTES);
    wr_le32(src + S2_FIQ_SLOT_BYTES - 4u, 0x12344321u);
    s2_fiq_slot_copy(dst, src);
    assert(dst[S2_FIQ_TLM_OFF] == 0xa0);
    assert(rd_le32(dst + S2_FIQ_SLOT_BYTES - 4u) == 0x12344321u);

    slot_pay(src, FPVOS_BURST_BYTES);
    memset(src + FPVOS_BURST_SLOT_TLM, 0x6d, S2_WIRE_TLM_BYTES);
    wr_le32(src + FPVOS_BURST_SLOT - 4u, 0xc0ffee00u);
    memset(src + S2_FIQ_TLM_OFF, 0x3d, S2_WIRE_TLM_BYTES);
    wr_le32(src + S2_FIQ_SLOT_BYTES - 4u, 0x0f1e2d3cu);
    s2_fiq_slot_copy(dst, src);
    assert(dst[S2_FIQ_TLM_OFF] == 0x3d);
    assert(rd_le32(dst + S2_FIQ_SLOT_BYTES - 4u) == 0x0f1e2d3cu);

    slot_pay(src, S2_FIQ_PAYLOAD_BYTES);
    src[8] = 0x42;
    s2_fiq_slot_copy(dst, src);
    assert(dst[8] == 0x42);
=======
    /* A canonical slot keeps its telemetry and last word, whatever lies where a short slot had them on USB. The unfolding
     * of a slot off USB is checked by test/s2_usb_fuzz.c. */
    slot_pay(src, S2_FIQ_WORDS_BYTES);
    memset(src + S2_FIQ_TLM_OFF, 0x5c, S2_WIRE_TLM_BYTES);
    wr_le32(src + S2_FIQ_SLOT_BYTES - 4u, 0x0badf00du);
    memset(src + S2_WIRE_WORDS_TLM, 0xa0, S2_WIRE_TLM_BYTES);
    s2_fiq_slot_copy(dst, src);
    assert(dst[S2_FIQ_TLM_OFF] == 0x5c);
    assert(rd_le32(dst + S2_FIQ_SLOT_BYTES - 4u) == 0x0badf00du);

    slot_pay(src, (uint32_t)S2_FIQ_BURST_BYTES);
    memset(src + S2_FIQ_TLM_OFF, 0x6d, S2_WIRE_TLM_BYTES);
    wr_le32(src + S2_FIQ_SLOT_BYTES - 4u, 0xc0ffee00u);
    s2_fiq_slot_copy(dst, src);
    assert(dst[S2_FIQ_TLM_OFF] == 0x6d);
    assert(rd_le32(dst + S2_FIQ_SLOT_BYTES - 4u) == 0xc0ffee00u);
>>>>>>> origin/main

    slot_pay(src, S2_FIQ_DDC_BYTES);
    memset(src + S2_FIQ_TLM_OFF, 0x7e, S2_WIRE_TLM_BYTES);
    s2_fiq_slot_copy(dst, src);
    assert(dst[S2_FIQ_TLM_OFF] == 0x7e);

<<<<<<< HEAD
=======
    slot_pay(src, S2_FIQ_PAYLOAD_BYTES);
    src[8] = 0x42;
    s2_fiq_slot_copy(dst, src);
    assert(dst[8] == 0x42);

>>>>>>> origin/main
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