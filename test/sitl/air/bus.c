/*
 * bus.c: what is in arlink.h: the program's requests, sockets and events as frames to the radio's firmware and back. The protocol is as
 * Open8030's own sources have it (src/frame.c, src/socket_rx.c, src/event.c).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include <arlink.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "radio.h"
#include "bus.h"

enum { WAITERS = 16, PORTS = 4, RING = 1 << 16, EVENTS = 16, QUEUE = 64, PIECE = 10213, HEAD = 18, MOST = 11000 };

typedef struct { uint32_t req, id; int used, done; int32_t status; uint8_t *out; uint32_t cap, got; } waiter;
static waiter g_wait[WAITERS];
static struct { int open; uint32_t id; uint64_t at; int pending, window; uint32_t head, tail; int bad; uint8_t ring[RING]; } g_sock[PORTS];
static struct { void (*cb)(const uint8_t *, uint32_t, void *); void *arg; int asked; } g_event[EVENTS];
static struct { int id; uint32_t n; uint8_t data[1024]; } g_queue[QUEUE];
static uint32_t g_q_head, g_q_tail, g_id = 0x10000;
uint32_t bus_lost;

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void put_be(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (24 - 8 * i)); }
static void put_le(uint8_t *p, uint64_t v, int n) { for (int i = 0; i < n; i++) p[i] = (uint8_t)(v >> 8 * i); }

static void took(uint32_t req, uint32_t id, int32_t status, const uint8_t *p, uint32_t n) {
    for (int i = 0; i < WAITERS; i++) if (g_wait[i].used && !g_wait[i].done && g_wait[i].req == req && g_wait[i].id == id) {
        waiter *w = &g_wait[i];
        w->status = status, w->got = n, w->done = 1;
        if (w->out) memcpy(w->out, p, n < w->cap ? n : w->cap);
        sim_wake(w);
        return;
    }
    const uint32_t what = req >> 16, port = req & 0xffu;
    if (what == 0x0302u && (req & 0xffffu) < EVENTS && n <= 1024u && g_q_tail - g_q_head < QUEUE) {
        g_queue[g_q_tail % QUEUE].id = (int)(req & 0xffffu), g_queue[g_q_tail % QUEUE].n = n;
        memcpy(g_queue[g_q_tail++ % QUEUE].data, p, n);
        sim_wake(g_queue);
    } else if (what == 0x0402u && port < PORTS && g_sock[port].open) {
        for (uint32_t i = 0; i < n && g_sock[port].tail - g_sock[port].head < RING; i++) g_sock[port].ring[g_sock[port].tail++ % RING] = p[i];
        sim_wake(&g_sock[port].ring);
    } else if (what == 0x0401u && port < PORTS && g_sock[port].pending > 0) { /* a write that is done: the port's own number, the length or an error */
        g_sock[port].pending--;
        if (status < 0) g_sock[port].bad++;
        sim_wake(&g_sock[port]);
    }
}
static void *reader(void *unused) {
    static uint8_t in[MOST];
    (void)unused;
    for (;;) {
        const size_t n = air_radio_read(in, sizeof in);
        if (!n) { (void)sim_wait(&air_radio_told, -1); continue; }
        uint32_t len = 0;
        for (int i = 0; i < 4; i++) len |= (uint32_t)in[1 + i] << 8 * i;
        if (in[0] != 0xaa || len + HEAD + 1u != n) abort();
        took(be32(in + 5), be32(in + 9), (int32_t)be32(in + 13), in + HEAD, len);
    }
    return NULL;
}
static void *events(void *unused) {
    (void)unused;
    for (;;) {
        while (g_q_head == g_q_tail) (void)sim_wait(g_queue, -1);
        const uint32_t k = g_q_head % QUEUE;
        const int id = g_queue[k].id;
        if (g_event[id].cb) g_event[id].cb(g_queue[k].data, g_queue[k].n, g_event[id].arg);
        g_q_head++;
    }
    return NULL;
}
static void put(uint32_t req, uint32_t id, const void *head, uint32_t hn, const void *data, uint32_t n) {
    static uint8_t f[MOST]; /* (nothing here waits before it is written) */
    if (hn + n + HEAD + 1u > sizeof f) abort();
    memset(f, 0, HEAD);
    f[0] = 0xaa;
    put_le(f + 1, hn + n, 4), put_be(f + 5, req), put_be(f + 9, id);
    uint8_t x = 0xff;
    for (int i = 0; i < 17; i++) x ^= f[i];
    f[17] = x;
    if (hn) memcpy(f + HEAD, head, hn);
    if (n) memcpy(f + HEAD + hn, data, n);
    f[HEAD + hn + n] = 0xbb;
    air_radio_write(f, HEAD + 1u + hn + n);
}
/* 0: answered; the status in *status */
static int ask(uint32_t req, const void *head, uint32_t hn, const void *in, uint32_t n, void *out, uint32_t cap, uint32_t *got, int32_t *status, int ms) {
    waiter *w = NULL;
    for (int i = 0; i < WAITERS && !w; i++) if (!g_wait[i].used) w = &g_wait[i];
    if (!w) abort();
    const sim_t until = sim_now() + ms * SIM_MS;
    *w = (waiter){ .req = req, .id = ++g_id, .used = 1, .out = out, .cap = cap };
    put(req, w->id, head, hn, in, n);
    while (!w->done && sim_now() < until) (void)sim_wait(w, until);
    w->used = 0;
    if (!w->done) { bus_lost++; sim_log("bus: no answer to %08x", req); return -1; }
    if (got) *got = w->got;
    *status = w->status;
    return 0;
}

int bb_host_connect(bb_host_t **host, const char *address, int port) {
    (void)address, (void)port;
    pthread_t t;
    *host = (bb_host_t *)&g_id;
    if (pthread_create(&t, NULL, reader, NULL) || pthread_create(&t, NULL, events, NULL)) return -1;
    int32_t status;
    return ask(0x03fd0000u, NULL, 0, NULL, 0, NULL, 0, NULL, &status, 1000); /* whatever it says to that, it is awake */
}
static bb_dev_t *g_dev[1] = { (bb_dev_t *)&g_id };
int bb_dev_getlist(bb_host_t *host, bb_dev_list_t **list) { (void)host; *list = g_dev; return 1; }
void bb_dev_freelist(bb_dev_list_t *list) { (void)list; }
bb_dev_handle_t *bb_dev_open(bb_dev_list_t dev) { return (bb_dev_handle_t *)dev; }
const char *arlink_version(void) { return "sitl"; }

int arlink_request(uint32_t req, const void *in, uint32_t in_len, void *out, uint32_t out_len, uint32_t *got, int ms) {
    int32_t status;
    return ask(req, NULL, 0, in, in_len, out, out_len, got, &status, ms) ? -1 : status;
}
int arlink_subscribe(int event, void (*cb)(const uint8_t *, uint32_t, void *), void *arg) {
    int32_t status = 0;
    if (event < 0 || event >= EVENTS) return -1;
    g_event[event].arg = arg, g_event[event].cb = cb;
    if (!cb || g_event[event].asked) return 0;
    g_event[event].asked = 1;
    return ask(0x03010000u | (uint32_t)event, NULL, 0, NULL, 0, NULL, 0, NULL, &status, 1000) || status ? -1 : 0;
}

int bb_socket_open(bb_dev_handle_t *dev, int slot, uint32_t port, uint32_t flags, bb_sock_opt_t *opt) {
    (void)dev;
    uint8_t in[12];
    int32_t status;
    if (port >= PORTS || slot) return -1;
    put_le(in, flags, 4), put_le(in + 4, opt->tx_buf_size, 4), put_le(in + 8, opt->rx_buf_size, 4);
    memset(&g_sock[port], 0, sizeof g_sock[port]);
    g_sock[port].window = port == 3u ? 5 : 2, g_sock[port].open = 1;
    const int r = ask(0x04000000u | port, NULL, 0, in, sizeof in, NULL, 0, NULL, &status, 1000);
    if (r || status) { g_sock[port].open = 0; return r ? -1 : -(int)(status & 0xffff); }
    return (int)port;
}
int bb_socket_close(int fd) {
    int32_t status;
    g_sock[fd].open = 0;
    return ask(0x04030000u | (uint32_t)fd, NULL, 0, NULL, 0, NULL, 0, NULL, &status, 1000);
}
int bb_socket_read(int fd, void *buf, uint32_t len, int ms) {
    const sim_t until = sim_now() + ms * SIM_MS;
    while (g_sock[fd].head == g_sock[fd].tail) if (sim_now() >= until || !sim_wait(&g_sock[fd].ring, until)) return 0;
    uint32_t n = 0;
    while (n < len && g_sock[fd].head != g_sock[fd].tail) ((uint8_t *)buf)[n++] = g_sock[fd].ring[g_sock[fd].head++ % RING];
    return (int)n;
}
/* One write handed over: the radio has it, or it had no room until the time was over */
static int piece(int fd, const uint8_t *p, uint32_t n, sim_t until) {
    for (;;) {
        while (g_sock[fd].pending >= g_sock[fd].window) if (sim_now() >= until || !sim_wait(&g_sock[fd], until)) return -1;
        uint8_t at[8], back[16] = { 0 };
        int32_t status;
        put_le(at, g_sock[fd].at, 8);
        g_sock[fd].pending++; /* (its end may come before the word that it was taken) */
        if (ask(0x04010000u | (uint32_t)fd, at, 8, p, n, back, sizeof back, NULL, &status, 1500)) { g_sock[fd].pending--; return -1; }
        if (status == -262) { g_sock[fd].at += n; return 0; }
        g_sock[fd].pending--;
        if (status == -264) { g_sock[fd].at = (uint64_t)back[8] | (uint64_t)back[9] << 8 | (uint64_t)back[10] << 16 | (uint64_t)back[11] << 24; continue; }
        if (status != -263 || sim_now() >= until) return -1;
        (void)sim_wait(&g_sock[fd], sim_now() + SIM_MS);
    }
}
static int all(int fd, const uint8_t *p, uint32_t len, int ms, int wait) {
    const sim_t until = sim_now() + ms * SIM_MS;
    for (uint32_t at = 0; at < len; at += PIECE) if (piece(fd, p + at, len - at < PIECE ? len - at : PIECE, until)) return at ? (int)at : -1;
    while (wait && g_sock[fd].pending) if (sim_now() >= until || !sim_wait(&g_sock[fd], until)) return -1;
    return (int)len;
}
int bb_socket_write(int fd, const void *buf, uint32_t len, int ms) { return all(fd, buf, len < PIECE ? len : PIECE, ms, 1); }
int arlink_socket_write_all(int fd, const void *buf, uint32_t len, int ms) { return all(fd, buf, len, ms, 1); }
int arlink_socket_write_ahead(int fd, const void *buf, uint32_t len, int ms, uint32_t *short_before) {
    *short_before = (uint32_t)g_sock[fd].bad;
    g_sock[fd].bad = 0;
    return all(fd, buf, len, ms, 0);
}
