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
#include "fpvos_peek.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

void fpvos_join_iq_ring_slot(fpvos_join_iq_ring *r, const uint8_t *slot, uint32_t len, int wide) {
    if (!r->iqring || !r->ring_on) return;
    if (len == S2_FIQ_BINS_BYTES || len == S2_FIQ_WORDS_BYTES || len == S2_FIQ_SEEK_BYTES || len == S2_FIQ_BURST_BYTES) return;
    if (r->probe_width >= 20 && !wide) return;
    if (r->ring_mu) pthread_mutex_lock(r->ring_mu);
    if (!__atomic_load_n(r->ring_on, __ATOMIC_ACQUIRE)) {
        if (r->ring_mu) pthread_mutex_unlock(r->ring_mu);
        return;
    }
    if (r->ring_runs) {
        const int runs = __atomic_load_n(r->ring_runs, __ATOMIC_ACQUIRE);
        if (runs && fpvos_join_iq_ring_at_cap(r)) {
            if (r->ring_mu) pthread_mutex_unlock(r->ring_mu);
            return;
        }
    }
    const uint32_t h = __atomic_load_n(r->ring_head, __ATOMIC_RELAXED);
    memcpy(r->iqring + (size_t)(h % r->ring_n) * S2_FIQ_SLOT_BYTES, slot, S2_FIQ_SLOT_BYTES);
    __atomic_store_n(r->ring_head, h + 1u, __ATOMIC_RELEASE);
    if (r->ring_mu) pthread_mutex_unlock(r->ring_mu);
}

int fpvos_join_iq_ring_at_cap(const fpvos_join_iq_ring *r) {
    return r->ring_head && __atomic_load_n(r->ring_head, __ATOMIC_ACQUIRE) >= r->ring_n;
}

int fpvos_join_iq_ring_flush(fpvos_join_iq_ring *r, const char *why) {
    if (!r->iqring || !r->ring_on) return 0;
    if (r->ring_mu) pthread_mutex_lock(r->ring_mu);
    if (!__atomic_exchange_n(r->ring_on, 0u, __ATOMIC_ACQ_REL)) {
        if (r->ring_mu) pthread_mutex_unlock(r->ring_mu);
        return 0;
    }
    const uint32_t head = __atomic_load_n(r->ring_head, __ATOMIC_ACQUIRE);
    const uint32_t n = head < r->ring_n ? head : r->ring_n;
    if (r->ring_mu) pthread_mutex_unlock(r->ring_mu);
    FILE *f = r->ring_path ? fopen(r->ring_path, "wb") : NULL;
    if (f) {
        for (uint32_t i = 0; i < n; i++)
            (void)fwrite(r->iqring + (size_t)((head - n + i) % r->ring_n) * S2_FIQ_SLOT_BYTES, 1,
                         S2_FIQ_SLOT_BYTES, f);
        fclose(f);
    }
    if (r->ring_path && why)
        printf("join: ring (%s): wrote %u of %u slots to %s\n", why, n, head, r->ring_path);
    return (int)n;
}

int fpvos_join_iq_ring_mark_full(fpvos_join_iq_ring *r) {
    if (!r || !r->ring_runs) return 0;
    if (__atomic_load_n(r->ring_runs, __ATOMIC_ACQUIRE) != 1 || !fpvos_join_iq_ring_at_cap(r)) return 0;
    __atomic_store_n(r->ring_runs, 2, __ATOMIC_RELEASE);
    return 1;
}

void fpvos_join_peek_produce(fpvos_join_peek_q *p, const uint8_t *slot) {
    uint8_t *q = __atomic_load_n(&p->slots, __ATOMIC_ACQUIRE);
    const int jump = fpvos_jump_there((const uint32_t *)(const void *)slot) != NULL;
    const uint32_t head = __atomic_load_n(&p->head, __ATOMIC_RELAXED);
    if (!q || !(jump || fpvos_peek_there((const uint32_t *)(const void *)slot)) ||
        head - __atomic_load_n(&p->tail, __ATOMIC_ACQUIRE) >= PEEK_QUEUE)
        return;
    q += (size_t)(head % PEEK_QUEUE) * FPVOS_BURST_SLOT;
    if (jump) {
        memcpy(q, slot, FPVOS_BURST_SLOT);
    } else {
        memcpy(q, slot, FPVOS_PEEK_FILE_TLM);
        memcpy(q + FPVOS_PEEK_FILE_TLM, slot + FPVOS_BURST_SLOT_TLM, FPVOS_PEEK_FILE - FPVOS_PEEK_FILE_TLM);
    }
    const uint32_t full = __atomic_load_n(&p->full, __ATOMIC_RELAXED);
    memcpy(q + 12u, &full, sizeof full);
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
static _Atomic int g_flush_n;

typedef struct {
    fpvos_join_iq_ring *ring;
    unsigned            hold_ms;
} flush_run;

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

static void *flush_loop(void *arg) {
    flush_run *run = arg;
    usleep((useconds_t)run->hold_ms * 1000u);
    __atomic_store_n(&g_flush_n, fpvos_join_iq_ring_flush(run->ring, "test"), __ATOMIC_RELEASE);
    return NULL;
}

static void test_mark_full(void) {
    uint32_t head = 8u;
    int runs = 1;
    fpvos_join_iq_ring ring = { .ring_n = 8u, .ring_head = &head, .ring_runs = &runs };
    assert(fpvos_join_iq_ring_mark_full(&ring) == 1);
    assert(runs == 2);
}

static void test_peek_queue(void) {
    fpvos_join_peek_q p = { 0 };
    uint8_t *slots = calloc(PEEK_QUEUE, FPVOS_BURST_SLOT);
    assert(slots);
    __atomic_store_n(&p.slots, slots, __ATOMIC_RELEASE);
    __atomic_store_n(&p.full, 1u, __ATOMIC_RELAXED);

    static uint8_t slot[S2_FIQ_SLOT_BYTES];
    for (size_t i = 0; i < sizeof slot; i++) slot[i] = (uint8_t)(i * 7u + (i >> 8));
    memset(slots, 0xee, (size_t)PEEK_QUEUE * FPVOS_BURST_SLOT);
    uint32_t *w = (uint32_t *)(void *)slot;
    w[0] = 7u;
    w[7] = S2_FIQ_BURST_BYTES;
    w[16 + FPVOS_BURST_RATE] = FPVOS_PEEK_RATE;
    w[16 + FPVOS_PEEK_AT] = FPVOS_PEEK_MAGIC ^ w[0];

    fpvos_join_peek_produce(&p, slot);
    assert(__atomic_load_n(&p.head, __ATOMIC_ACQUIRE) == 1u);
    assert(memcmp(slots, slot, 12u) == 0);
    assert(memcmp(slots + 16u, slot + 16u, FPVOS_PEEK_FILE_TLM - 16u) == 0);
    assert(memcmp(slots + FPVOS_PEEK_FILE_TLM, slot + FPVOS_BURST_SLOT_TLM, FPVOS_PEEK_FILE - FPVOS_PEEK_FILE_TLM) == 0);
    uint32_t full = 0u;
    memcpy(&full, slots + 12u, sizeof full);
    assert(full == 1u);

    fpvos_join_peek_tail_advance(&p, __atomic_load_n(&p.head, __ATOMIC_ACQUIRE));
    assert(__atomic_load_n(&p.tail, __ATOMIC_ACQUIRE) == __atomic_load_n(&p.head, __ATOMIC_ACQUIRE));
    free(slots);
}

#define PEEK_SENT 2000u

static void *peek_producer(void *arg) {
    fpvos_join_peek_q *p = arg;
    static uint8_t slot[S2_FIQ_SLOT_BYTES];
    uint32_t *w = (uint32_t *)(void *)slot;
    w[7] = S2_FIQ_BURST_BYTES;
    w[16 + FPVOS_BURST_RATE] = FPVOS_PEEK_RATE;
    for (uint32_t seq = 0u; seq < PEEK_SENT;) {
        if (__atomic_load_n(&p->head, __ATOMIC_RELAXED) - __atomic_load_n(&p->tail, __ATOMIC_ACQUIRE) >= PEEK_QUEUE) continue;
        w[0] = seq;
        w[16 + FPVOS_PEEK_AT] = FPVOS_PEEK_MAGIC ^ seq;
        w[40] = seq * 3u;
        fpvos_join_peek_produce(p, slot);
        seq++;
    }
    return NULL;
}

/* The USB thread's side against the control thread's: every slot arrives whole and in order */
static void test_peek_threads(void) {
    fpvos_join_peek_q p = { 0 };
    uint8_t *slots = calloc(PEEK_QUEUE, FPVOS_BURST_SLOT);
    assert(slots);
    __atomic_store_n(&p.slots, slots, __ATOMIC_RELEASE);
    pthread_t t;
    assert(pthread_create(&t, NULL, peek_producer, &p) == 0);
    for (uint32_t got = 0u; got < PEEK_SENT;) {
        const uint32_t head = __atomic_load_n(&p.head, __ATOMIC_ACQUIRE);
        for (; got != head; got++) {
            const uint32_t *s = (const uint32_t *)(const void *)(slots + (size_t)(got % PEEK_QUEUE) * FPVOS_BURST_SLOT);
            assert(s[0] == got && s[40] == got * 3u);
            fpvos_join_peek_tail_advance(&p, got + 1u);
        }
    }
    pthread_join(t, NULL);
    free(slots);
}

int fpvos_join_reader_thread_test(unsigned ms) {
    uint32_t head = 0u, on = 1u;
    pthread_mutex_t ring_mu = PTHREAD_MUTEX_INITIALIZER;
    const char *path = "/tmp/fpvos_join_ring_tsan";
    (void)unlink(path);
    fpvos_join_iq_ring ring = { .iqring = NULL, .ring_n = 8u, .ring_head = &head, .ring_on = &on, .ring_runs = NULL, .ring_mu = &ring_mu,
                                .ring_path = path };
    ring.iqring = malloc((size_t)ring.ring_n * S2_FIQ_SLOT_BYTES);
    if (!ring.iqring) return 1;
    test_mark_full();
    test_peek_queue();
    test_peek_threads();
    __atomic_store_n(&g_reader_stop, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&g_flush_n, -1, __ATOMIC_RELEASE);
    pthread_t rd, fl;
    const flush_run run = { .ring = &ring, .hold_ms = ms > 40u ? 40u : ms ? ms : 1u };
    if (pthread_create(&rd, NULL, reader_loop, &ring) != 0 ||
        pthread_create(&fl, NULL, flush_loop, (void *)&run) != 0) {
        free(ring.iqring);
        return 1;
    }
    pthread_join(fl, NULL);
    __atomic_store_n(&g_reader_stop, 1u, __ATOMIC_RELEASE);
    pthread_join(rd, NULL);
    const int n = __atomic_load_n(&g_flush_n, __ATOMIC_ACQUIRE);
    assert(n == (int)ring.ring_n);
    FILE *f = fopen(path, "rb");
    assert(f);
    uint8_t buf[S2_FIQ_SLOT_BYTES];
    uint32_t prev = 0u;
    int got = 0;
    while (fread(buf, 1, S2_FIQ_SLOT_BYTES, f) == S2_FIQ_SLOT_BYTES) {
        uint32_t seq;
        memcpy(&seq, buf, 4u);
        if (got) assert(seq == prev + 1u);
        prev = seq;
        got++;
    }
    fclose(f);
    (void)unlink(path);
    assert(got == n);
    free(ring.iqring);
    return 0;
}
#endif
