/*
 * fpvos_join_reader.h — IQ ring recorder and session peek queue between the USB reader thread and the control thread.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef FPVOS_JOIN_READER_H
#define FPVOS_JOIN_READER_H

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>

#include "s2_loader.h"

typedef struct {
    uint8_t         *iqring;
    uint32_t         ring_n;
    uint32_t        *ring_head; /* atomics on the join_ctx fields */
    unsigned        *ring_on;
    int             *ring_runs;
    pthread_mutex_t *ring_mu;
    const char      *ring_path;
    int              probe_width;
} fpvos_join_iq_ring;

#define PEEK_QUEUE 64u

typedef struct {                /* a session's samples (fpvos_peek.h) on their way to a file; head, tail, full: __atomic */
    uint8_t         *slots;
    uint32_t         head, tail, full, n[2]; /* the air unit is at full power; how many are written: low, full */
    uint32_t         jumps;                  /* bursts that got louder within */
    FILE            *f, *jf;
} fpvos_join_peek_q;

/* Record one raw FIQ slot into the ring (reader thread). */
void fpvos_join_iq_ring_slot(fpvos_join_iq_ring *r, const uint8_t *slot, uint32_t len, int wide);

int  fpvos_join_iq_ring_flush(fpvos_join_iq_ring *r, const char *why);
int  fpvos_join_iq_ring_at_cap(const fpvos_join_iq_ring *r);
int  fpvos_join_iq_ring_mark_full(fpvos_join_iq_ring *r);

/* Session sample queue: produce on the reader thread, consume on the control thread. */
void fpvos_join_peek_produce(fpvos_join_peek_q *p, const uint8_t *slot);
void fpvos_join_peek_tail_advance(fpvos_join_peek_q *p, uint32_t head);

#ifdef FPVOS_JOIN_READER_THREAD_TEST
int fpvos_join_reader_thread_test(unsigned ms);
#endif

#endif
