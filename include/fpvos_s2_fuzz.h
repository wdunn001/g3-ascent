/*
 * fpvos_s2_fuzz.h — Coverage counters for deterministic USB bridge fuzz tests
 * (FPVOS_S2_FUZZ_USB builds of service/s2_loader.c only).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef FPVOS_S2_FUZZ_H
#define FPVOS_S2_FUZZ_H

#ifdef __cplusplus
extern "C" {
#endif

struct s2_fuzz_usb_hit {
    unsigned wire_full;
    unsigned wire_words;
    unsigned wire_burst;
    unsigned wire_half;
    unsigned unfold_words;
    unsigned unfold_burst;
    unsigned unfold_shift;
    unsigned sched_short;
    unsigned sched_base;
    unsigned sched_ext;
    unsigned xfer_ok;
    unsigned xfer_fail_magic;
    unsigned xfer_fail_cmd;
    unsigned xfer_fail_len;
    unsigned xfer_fail_data;
    unsigned xfer_fail_answer;
    unsigned xfer_drain;
    unsigned xfer_zlp;
    unsigned xfer_status;
    unsigned stream_slots;
    unsigned stream_duplex;
    unsigned tune_ipc_diag;
    unsigned dsp_report;
    unsigned dsp_verify;
    unsigned burst_check;
};

#ifdef FPVOS_S2_FUZZ_USB
extern struct s2_fuzz_usb_hit s2_fuzz_usb_hit;
#endif

#ifdef __cplusplus
}
#endif

#endif /* FPVOS_S2_FUZZ_H */
