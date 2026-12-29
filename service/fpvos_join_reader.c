/*
 * fpvos_join_reader.c — IQ ring between the USB reader thread and the session control thread (fpvos_join_reader.h).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "fpvos_join_reader.h"

#include "fpvos_burst.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

void fpvos_join_iq_ring_slot(fpvos_join_iq_ring *r, const uint8_t *slot, uint32_t len, int wide) {
    if (!r->iqring || !r->ring_on || !__atomic_load_n(r->ring_on, __ATOMIC_ACQUIRE)) return;
    if (len == S2_FIQ_BINS_BYTES || len == S2_FIQ_WORDS_BYTES || len == S2_FIQ_SEEK_BYTES || len == S2_FIQ_BURST_BYTES) return;
    if (r->probe_width >= 20 && !wide) return;
    if (r->ring_runs) {
        const int runs = __atomic_load_n(r->ring_runs, __ATOMIC_ACQUIRE);
        if (runs && fpvos_join_iq_ring_at_cap(r)) return;
    }
    const uint32_t h = __atomic_load_n(r->ring_head, __ATOMIC_RELAXED);
    memcpy(r->iqring + (size_t)(h % r->ring_n) * S2_FIQ_SLOT_BYTES, slot, S2_FIQ_SLOT_BYTES);
    __atomic_store_n(r->ring_head, h + 1u, __ATOMIC_RELEASE);
}

int fpvos_join_iq_ring_at_cap(const fpvos_join_iq_ring *r) {
    return r->ring_head && __atomic_load_n(r->ring_head, __ATOMIC_ACQUIRE) >= r->ring_n;
}

int fpvos_join_iq_ring_flush(fpvos_join_iq_ring *r, const char *why) {
    if (!r->iqring || !r->ring_on || !__atomic_exchange_n(r->ring_on, 0u, __ATOMIC_ACQ_REL)) return 0;
    usleep(5000); /* in-flight slot copy from the reader thread */
    const uint32_t head = __atomic_load_n(r->ring_head, __ATOMIC_ACQUIRE);
    const uint32_t n = head < r->ring_n ? head : r->ring_n;
    FILE *f = r->ring_path ? fopen(r->ring_path, "wb") : NULL;
    if (f) {
        for (uint32_t i = 0; i < n; i++)
            (void)fwrite(r->iqring + (size_t)((head - n + i) % r->ring_n) * S2_FIQ_SLOT_BYTES, 1,
                         S2_FIQ_SLOT_BYTES, f);
        fclose(f);
    }
    if (r->ring_path && why)
        fprintf(stderr, "join: ring (%s): wrote %u of %u slots to %s\n", why, n, head, r->ring_path);
    return (int)n;
}

#define PEEK_QUEUE 64u

void fpvos_join_peek_produce(fpvos_join_peek_q *p, const uint8_t *slot) {
    uint8_t *q = __atomic_load_n(&p->slots, __ATOMIC_ACQUIRE);
    if (!q) return;
    const uint32_t head = __atomic_load_n(&p->head, __ATOMIC_RELAXED);
    const uint32_t tail = __atomic_load_n(&p->tail, __ATOMIC_ACQUIRE);
    if (head - tail >= PEEK_QUEUE) return;
    q += (size_t)(head % PEEK_QUEUE) * FPVOS_BURST_SLOT;
    memcpy(q, slot, FPVOS_BURST_SLOT < S2_FIQ_SLOT_BYTES ? FPVOS_BURST_SLOT : S2_FIQ_SLOT_BYTES);
    __atomic_store_n(&p->head, head + 1u, __ATOMIC_RELEASE);
}

void fpvos_join_peek_tail_advance(fpvos_join_peek_q *p, uint32_t head) {
    uint32_t tail = __atomic_load_n(&p->tail, __ATOMIC_RELAXED);
    while (tail != head) __atomic_store_n(&p->tail, ++tail, __ATOMIC_RELEASE);
}

#ifdef FPVOS_JOIN_READER_THREAD_TEST
#include <assert.h>
#include <pthread.h>
#include <stdlib.h>

static _Atomic unsigned g_reader_stop;

static void *reader_loop(void *arg) {
    fpvos_join_iq_ring *ring = arg;
    uint8_t slot[S2_FIQ_SLOT_BYTES];
    memset(slot, 0, sizeof slot);
    uint32_t len = 64u;
    memcpy(slot + 28u, &len, 4u);
    uint32_t seq = 0u;
    while (!__atomic_load_n(&g_reader_stop, __ATOMIC_RELAXED)) {
        __atomic_store_n((uint32_t *)(void *)slot, seq, __ATOMIC_RELAXED);
        fpvos_join_iq_ring_slot(ring, slot, len, 0);
        seq++;
    }
    return NULL;
}

/* Control thread: end recording when the ring is full (no flush until the reader stops). */
static void *session_loop(void *arg) {
    fpvos_join_iq_ring *ring = arg;
    while (!__atomic_load_n(&g_reader_stop, __ATOMIC_RELAXED)) {
        usleep(500);
        if (ring->ring_runs &&
            __atomic_load_n(ring->ring_runs, __ATOMIC_ACQUIRE) == 1 &&
            fpvos_join_iq_ring_at_cap(ring))
            __atomic_store_n(ring->ring_runs, 2, __ATOMIC_RELEASE);
    }
    return NULL;
}

int fpvos_join_reader_thread_test(unsigned ms) {
    uint32_t head = 0u;
    unsigned on = 1u;
    int runs = 1;
    const char *path = "/tmp/fpvos_join_ring_tsan";
    (void)unlink(path);
    fpvos_join_iq_ring ring = { .ring_n = 48u, .ring_head = &head, .ring_on = &on, .ring_runs = &runs, .ring_path = path };
    ring.iqring = malloc((size_t)ring.ring_n * S2_FIQ_SLOT_BYTES);
    if (!ring.iqring) return 1;
    __atomic_store_n(&g_reader_stop, 0u, __ATOMIC_RELEASE);
    pthread_t rd, ss;
    if (pthread_create(&rd, NULL, reader_loop, &ring) != 0 ||
        pthread_create(&ss, NULL, session_loop, &ring) != 0) {
        free(ring.iqring);
        return 1;
    }
    usleep((useconds_t)ms * 1000u);
    __atomic_store_n(&g_reader_stop, 1u, __ATOMIC_RELEASE);
    pthread_join(rd, NULL);
    pthread_join(ss, NULL);
    assert(__atomic_load_n(&head, __ATOMIC_ACQUIRE) > 0u);
    const int n = fpvos_join_iq_ring_flush(&ring, "test");
    assert(n > 0);
    FILE *f = fopen(path, "rb");
    assert(f);
    uint8_t buf[S2_FIQ_SLOT_BYTES];
    uint32_t expect = 0u;
    int got = 0;
    while (fread(buf, 1, S2_FIQ_SLOT_BYTES, f) == S2_FIQ_SLOT_BYTES) {
        uint32_t seq;
        memcpy(&seq, buf, 4u);
        assert(seq == expect++);
        got++;
    }
    fclose(f);
    (void)unlink(path);
    assert(got == n);
    free(ring.iqring);
    return 0;
}
#endif