/* usb.c: see usb.h.
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#include <string.h>

#include "gog.h"
#include "s2/s2_dwc3.h"
#include "usb.h"

enum { MPS = 1024 };
const char usb_told;
static struct s2_dwc3_dev *g_dev;
static usb_urb *g_out, *g_in;               /* the host's, oldest first */
static uint8_t *g_rx;                       /* what the bridge takes: so many bytes, so many there */
static uint32_t g_rx_cap, g_rx_have, g_tx_at, g_tx_left, g_run;
static int g_out_moves, g_in_moves, g_tx_zlp;

static sim_t takes(uint32_t bytes) { return 3 * SIM_US + (sim_t)bytes * 2600; } /* 385 MB/s */

static void finish(usb_urb **list, usb_urb *u) {
    *list = u->next;
    u->finished = 1;
    sim_wake(&usb_told);
}

static void out_go(void);
static void in_go(void);
static void out_moved(void *run) {
    if ((uintptr_t)run != g_run) return;
    g_out_moves = 0;
    if (!g_dev || !g_rx) return;
    int over = 0;
    while (g_out && !over) {
        usb_urb *u = g_out;
        const uint32_t left = u->len - u->done, room = g_rx_cap - g_rx_have, n = left < room ? left : room;
        memcpy(g_rx + g_rx_have, u->data + u->done, n);
        u->done += n, g_rx_have += n;
        if (u->done < u->len) { over = 1; break; }              /* full */
        if (u->len % MPS) { over = 1; finish(&g_out, u); }
        else if (u->zlp && (g_rx_have < g_rx_cap || !n)) { over = 1; finish(&g_out, u); }
        else if (u->zlp) over = 1;                              /* the empty packet is the next transfer's */
        else { over = g_rx_have == g_rx_cap; finish(&g_out, u); }
    }
    if (!over) return;
    g_rx = NULL;
    g_dev->ep1_out_len = g_rx_have;
    g_dev->ep1_out_busy = 0u;
    g_dev->ep1_out_done = 1u;
}
static void out_go(void) {
    if (g_out_moves || !g_rx || !g_out) return;
    g_out_moves = 1;
    sim_at(sim_now() + takes(g_out->len - g_out->done), out_moved, (void *)(uintptr_t)g_run);
}

static void in_moved(void *run) {
    if ((uintptr_t)run != g_run) return;
    g_in_moves = 0;
    if (!g_dev || !g_dev->ep1_in_busy) return;
    usb_urb *u = g_in;
    if (!u) return; /* taken back meanwhile */
    const uint32_t room = u->len - u->done, n = g_tx_left < room ? g_tx_left : room;
    memcpy(u->data + u->done, (const void *)(uintptr_t)g_tx_at, n);
    u->done += n, g_tx_at += n, g_tx_left -= n;
    const int full = u->done == u->len;
    if (g_tx_left == 0u) {
        if (g_tx_zlp && full && n) { finish(&g_in, u); in_go(); return; } /* the empty packet ends the next one */
        g_dev->ep1_in_busy = 0u;
        g_dev->ep1_in_done = 1u;
        if (full || g_tx_zlp || u->done % MPS) finish(&g_in, u);
        return;
    }
    if (full) finish(&g_in, u);
    in_go();
}
static void in_go(void) {
    if (g_in_moves || !g_dev || !g_dev->ep1_in_busy || !g_in) return;
    const uint32_t room = g_in->len - g_in->done;
    g_in_moves = 1;
    sim_at(sim_now() + takes(g_tx_left < room ? g_tx_left : room), in_moved, (void *)(uintptr_t)g_run);
}

int usb_there(void) { return g_dev && g_dev->configured; }
void usb_post(usb_urb *u) {
    usb_urb **at = u->in ? &g_in : &g_out;
    u->next = NULL, u->finished = 0, u->done = 0;
    while (*at) at = &(*at)->next;
    *at = u;
    if (u->in) in_go();
    else out_go();
}
void usb_take_back(usb_urb *u) {
    for (usb_urb **at = u->in ? &g_in : &g_out; *at; at = &(*at)->next) if (*at == u) { *at = u->next; break; }
    u->finished = 1;
}
void usb_reset(void) {
    g_run++, g_dev = NULL, g_rx = NULL;
    g_out = g_in = NULL;
    g_out_moves = g_in_moves = 0;
    sim_wake(&usb_told);
}

/* ---- the bridge's end ---- */

int s2_dwc3_init(struct s2_dwc3_dev *d, uint32_t pool) {
    memset(d, 0, sizeof *d);
    d->dma = (volatile struct s2_dwc3_dma_area *)(uintptr_t)pool;
    d->bulk_mps = MPS;
    d->configured = 1u; /* the host finds it at once */
    g_dev = d;
    return 0;
}
uint32_t s2_dwc3_poll(struct s2_dwc3_dev *d) { (void)d; gog_turn(); return 0; }
int s2_dwc3_bulk_rx_arm(struct s2_dwc3_dev *d, uint32_t max_len) {
    if (max_len == 0u || max_len > S2_DWC3_BULK_RX_CAP) max_len = S2_DWC3_BULK_RX_CAP;
    max_len = (max_len + MPS - 1u) & ~(MPS - 1u);
    if (max_len > S2_DWC3_BULK_RX_CAP) max_len = S2_DWC3_BULK_RX_CAP;
    if (!d->configured || d->ep1_out_busy) return -1;
    d->ep1_out_busy = 1u, d->ep1_out_done = 0u, d->ep1_out_len = max_len;
    g_rx = (uint8_t *)(uintptr_t)d->dma->bulk_rx_buf, g_rx_cap = max_len, g_rx_have = 0u;
    out_go();
    return 0;
}
int s2_dwc3_bulk_tx_start_zlp(struct s2_dwc3_dev *d, uint32_t at, uint32_t len, int zlp) {
    if (!d->configured || d->ep1_in_busy || len == 0u || len > 0x00ff0000u) return -1;
    d->ep1_in_busy = 1u, d->ep1_in_done = 0u;
    g_tx_at = at, g_tx_left = len, g_tx_zlp = zlp && len % MPS == 0u;
    in_go();
    return 0;
}
void s2_dwc3_bulk_tx_abort(struct s2_dwc3_dev *d) {
    d->ep1_in_busy = d->ep1_in_done = d->ep1_in_need_zlp = 0u;
    g_tx_left = 0u;
}
