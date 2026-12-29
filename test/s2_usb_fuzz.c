/*
 * s2_usb_fuzz.c — deterministic ASan/UBSan fuzz of Sparrow2 USB bridge answers and
 * FIQ stream slots handled in service/s2_loader.c (fake bulk + async URB device).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <linux/usbdevice_fs.h>

#include "fpvos_bridge_cmd.h"
#include "fpvos_burst.h"
#include "fpvos_l1c_lite.h"
#include "fpvos_s2_fuzz.h"
#include "tg_fpvos_contract.h"

#undef TG_PATH_USB_SYSFS
#undef TG_PATH_USB_NODES
#define TG_PATH_USB_SYSFS "sys"
#define TG_PATH_USB_NODES "nodes"

#ifndef TG_CONTRACT_H
#define TG_CONTRACT_H
#define TG_PATH_RADIO_FIRMWARE          "fw"
#define TG_PATH_RADIO_FIRMWARE_SET      "fwset"
#define TG_PATH_RADIO_CALIBRATION       "cali"
#define TG_PATH_RADIO_RESET             "reset"
#define TG_PATH_RADIO_POWER_1           "power1"
#define TG_PATH_RADIO_POWER_2           "power2"
#define TG_PATH_RADIO_CONSOLE           "console"
#endif

#define ROUNDS      2500u
#define SEED0       0xc0ffeed2u
#define SEED1       0x51515252u
enum { FAKE_USB_FD = 151, MAX_URBS = 256, DEV_PG_SHIFT = 12, DEV_PG_BYTES = 4096u, DEV_PG_BUCKETS = 512 };

struct fpvs_req_sim { uint32_t magic, cmd, a0, a1; };
struct fpvs_rsp_sim { uint32_t magic, cmd, status, len; };

typedef struct dev_page {
    uint32_t key;
    uint8_t data[DEV_PG_BYTES];
    struct dev_page *next;
} dev_page;

static uint32_t g_rng = 1u; /* xorshift stays at 0 */
static int g_rand_answer;   /* what follows an answer's header is random */
static uint64_t g_mono_us;

static struct fpvs_req_sim g_req;
static int g_have_req;
static size_t g_wrshm_off;
static dev_page *g_dev_pg[DEV_PG_BUCKETS];

static int g_rsp_magic, g_rsp_bad_cmd, g_rsp_status;
static int g_rsp_len_override;
static int g_tune_status_once;
static int g_bulk_out_fail;
static int g_fail_data_after;
static int g_bulk_short_left;
static unsigned g_bulk_short_return;
static int g_bulk_in_fail;
static int g_post_zlp_budget;
static int g_post_chunk_cap;
static int g_stale_rsp;
static unsigned g_drain_inject;

static uint8_t *g_stream;
static size_t g_stream_len, g_stream_off;
static uint32_t g_stream_rsp_len;

typedef struct {
    struct usbdevfs_urb *u;
    int busy;
} urb_slot;
static urb_slot g_urbs[MAX_URBS];
static int g_urb_n;

static uint32_t rnd(uint32_t n) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return n ? g_rng % n : 0u;
}

static void fill(uint8_t *b, size_t n) {
    for (size_t i = 0; i < n; i++) b[i] = (uint8_t)rnd(256);
}

static void wr_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static uint8_t *dev_byte(uint32_t addr, int create) {
    const uint32_t key = addr >> DEV_PG_SHIFT;
    const unsigned b = key % DEV_PG_BUCKETS;
    for (dev_page *p = g_dev_pg[b]; p; p = p->next) {
        if (p->key == key) return p->data + (addr & (DEV_PG_BYTES - 1u));
    }
    if (!create) return NULL;
    dev_page *p = calloc(1, sizeof *p);
    assert(p);
    p->key = key;
    p->next = g_dev_pg[b];
    g_dev_pg[b] = p;
    return p->data + (addr & (DEV_PG_BYTES - 1u));
}

static void dev_write(uint32_t addr, const void *src, size_t n) {
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; i++) {
        uint8_t *d = dev_byte(addr + (uint32_t)i, 1);
        d[0] = s[i];
    }
}

static void dev_read(uint32_t addr, void *dst, size_t n) {
    uint8_t *o = (uint8_t *)dst;
    for (size_t i = 0; i < n; i++) {
        uint8_t *d = dev_byte(addr + (uint32_t)i, 0);
        o[i] = d ? d[0] : 0;
    }
}

static void dev_free_all(void) {
    for (unsigned b = 0; b < DEV_PG_BUCKETS; b++) {
        dev_page *p = g_dev_pg[b];
        while (p) {
            dev_page *n = p->next;
            free(p);
            p = n;
        }
        g_dev_pg[b] = NULL;
    }
}

static uint32_t rsp_payload_len(const struct fpvs_req_sim *req) {
    if (g_rsp_len_override >= 0) return (uint32_t)g_rsp_len_override;
    if (req->cmd == FPVS_CMD_STREAM_FIQ || req->cmd == FPVS_CMD_STREAM_DUPLEX)
        return g_stream_rsp_len;
    if (req->cmd == FPVS_CMD_TUNE_5G) return 44u;
    if (req->cmd == FPVS_CMD_DSP_CTL) return req->a0 == 1u ? 64u : 64u;
    if (req->cmd == FPVS_CMD_L1C_STAT) return 128u;
    if (req->cmd == FPVS_CMD_TX_INFO) return 44u;
    if (req->cmd == FPVS_CMD_RFC_SPLICE) return 24u;
    if (req->cmd == FPVS_CMD_SCHED_CTL) return 80u;
    if (req->cmd == FPVS_CMD_TX_PWR) return (uint32_t)sizeof(struct fpvos_l1c_tx_tlm);
    if (req->cmd == FPVS_CMD_RDSHM) return req->a1;
    if (req->cmd == FPVS_CMD_WRSHM) return 0u;
    return req->a1;
}

static uint32_t g_post_cmd, g_post_a0, g_post_len, g_post_off;

static int deliver_post(struct usbdevfs_bulktransfer *b) {
    if (g_post_len == 0u) return 0;
    const size_t rem = (size_t)g_post_len - g_post_off;
    size_t n = b->len < rem ? (size_t)b->len : rem;
    if (g_post_chunk_cap > 0 && n > (size_t)g_post_chunk_cap) n = (size_t)g_post_chunk_cap;
    uint8_t *o = (uint8_t *)b->data;
    if (g_rand_answer)
        fill(o, n);
    else if (g_post_cmd == FPVS_CMD_RDSHM)
        dev_read(g_post_a0 + (uint32_t)g_post_off, o, n);
    else if (g_post_cmd == FPVS_CMD_TUNE_5G) {
        uint32_t w[11];
        memset(w, 0, sizeof w);
        w[0] = 1944u;
        memcpy(o, (const uint8_t *)w + g_post_off, n);
    } else if (g_post_cmd == FPVS_CMD_SCHED_CTL) {
        uint32_t w[20];
        memset(w, 0, sizeof w);
        w[14] = 0x31535854u;
        w[16] = 9u;
        w[17] = 2u;
        w[18] = 1u;
        w[19] = 4u;
        memcpy(o, (const uint8_t *)w + g_post_off, n);
    } else if (g_post_cmd == FPVS_CMD_TX_PWR) {
        struct fpvos_l1c_tx_tlm tlm;
        memset(&tlm, 0, sizeof tlm);
        tlm.magic = FPVOS_L1C_TX_TLM_MAGIC;
        memcpy(o, ((const uint8_t *)&tlm) + g_post_off, n);
    } else if (g_post_cmd == FPVS_CMD_DSP_CTL && g_post_a0 == 1u) {
        uint8_t w[64];
        memset(w, 0, sizeof w);
        w[0] = 1;
        w[1] = 0;
        memcpy(o, w + g_post_off, n);
    } else memset(o, 0, n);
    g_post_off += n;
    if (g_post_off >= g_post_len) {
        const int zlp = g_post_zlp_budget > 0;
        if (zlp) g_post_zlp_budget--;
        g_post_len = 0u;
        g_post_off = 0u;
        if (zlp) return 0;
    } else if (g_post_zlp_budget > 0) {
        g_post_zlp_budget--;
        return 0;
    }
    return (int)n;
}

static int handle_bulk_in(struct usbdevfs_bulktransfer *b) {
    if (g_bulk_in_fail) {
        errno = EIO;
        return -1;
    }
    if (g_drain_inject > 0u && !g_have_req && g_post_len == 0u && b->len > 0) {
        memset(b->data, 0x7au, b->len > 64u ? 64u : (unsigned)b->len);
        g_drain_inject--;
        return (int)(b->len > 64 ? 64 : b->len);
    }
    if (b->len > 64u && !g_have_req && g_post_len == 0u) {
        errno = EAGAIN;
        g_mono_us += 21000u;
        return -1;
    }
    if (!g_have_req && g_post_len > 0u) return deliver_post(b);
    if (!g_have_req) {
        errno = EAGAIN;
        g_mono_us += 21000u;
        return -1;
    }
    if (b->len >= sizeof(struct fpvs_rsp_sim)) {
        if (g_stale_rsp) {
            struct fpvs_rsp_sim stale = { 0xdeadbeefu, 99u, 1u, 0u };
            memcpy(b->data, &stale, sizeof stale);
            g_stale_rsp = 0;
            return (int)sizeof stale;
        }
        struct fpvs_rsp_sim rsp;
        uint32_t rsp_status = (uint32_t)g_rsp_status;
        if (g_req.cmd == FPVS_CMD_TUNE_5G && g_tune_status_once > 0) {
            rsp_status = (uint32_t)g_tune_status_once;
            g_tune_status_once = 0;
        }
        rsp.magic = (uint32_t)g_rsp_magic;
        rsp.cmd = g_rsp_bad_cmd ? g_req.cmd + 1u : g_req.cmd;
        rsp.status = rsp_status;
        rsp.len = rsp_payload_len(&g_req);
        memcpy(b->data, &rsp, sizeof rsp);
        if (g_req.cmd != FPVS_CMD_WRSHM) {
            g_post_cmd = g_req.cmd;
            g_post_a0 = g_req.a0;
            g_post_len = rsp.len;
            g_post_off = 0u;
        }
        g_have_req = 0;
        return (int)sizeof rsp;
    }
    return 0;
}

static int handle_bulk_out(struct usbdevfs_bulktransfer *b) {
    if (g_bulk_out_fail) {
        g_bulk_out_fail = 0;
        errno = EIO;
        return -1;
    }
    if (g_bulk_short_left > 0) {
        g_bulk_short_left--;
        const unsigned n = g_bulk_short_return;
        if (n == 0u) return 0;
        if ((unsigned)b->len > n) b->len = (int)n;
        return (int)b->len;
    }
    const uint8_t *p = (const uint8_t *)b->data;
    if (b->len == (int)sizeof g_req && !g_have_req) {
        memcpy(&g_req, p, sizeof g_req);
        g_have_req = 1;
        g_wrshm_off = 0u;
        return (int)b->len;
    }
    if (g_have_req && g_req.cmd == FPVS_CMD_WRSHM && b->len > 0) {
        if (g_fail_data_after) {
            g_fail_data_after = 0;
            errno = EIO;
            return -1;
        }
        dev_write(g_req.a0 + (uint32_t)g_wrshm_off, p, (size_t)b->len);
        g_wrshm_off += (size_t)b->len;
    }
    return (int)b->len;
}

static int handle_bulk(struct usbdevfs_bulktransfer *b) {
    const int ep = (int)b->ep;
    if (ep == (int)TG_S2DSP_USB_EP_OUT) return handle_bulk_out(b);
    if (ep == (int)TG_S2DSP_USB_EP_IN) return handle_bulk_in(b);
    errno = EINVAL;
    return -1;
}

static int urb_submit(struct usbdevfs_urb *u) {
    for (int i = 0; i < g_urb_n; i++) {
        if (g_urbs[i].u == u) {
            g_urbs[i].busy = 1;
            return 0;
        }
    }
    if (g_urb_n >= MAX_URBS) return -1;
    g_urbs[g_urb_n].u = u;
    g_urbs[g_urb_n].busy = 1;
    g_urb_n++;
    return 0;
}

static int urb_reap(struct usbdevfs_urb **out, int wait) {
    for (int i = 0; i < g_urb_n; i++) {
        if (!g_urbs[i].busy) continue;
        struct usbdevfs_urb *u = g_urbs[i].u;
        size_t need = (size_t)u->buffer_length;
        size_t rem = g_stream_len > g_stream_off ? g_stream_len - g_stream_off : 0u;
        size_t take = need < rem ? need : rem;
        if (!take && !wait) break;
        if (rnd(2u)) {
            const size_t cap = 64u + (size_t)(rnd(512u) & ~3u);
            if (take > cap) take = cap;
        }
        if (take) memcpy(u->buffer, g_stream + g_stream_off, take);
        g_stream_off += take;
        u->actual_length = (int)take;
        u->status = 0;
        g_urbs[i].busy = 0;
        *out = u;
        return 0;
    }
    errno = EAGAIN;
    return -1;
}

static int real_open(const char *path, int flags, ...) {
    va_list ap;
    va_start(ap, flags);
    const int mode = (flags & O_CREAT) ? va_arg(ap, int) : 0;
    va_end(ap);
    return mode ? open(path, flags, mode) : open(path, flags);
}

static int test_open(const char *path, int flags, ...) {
    va_list ap;
    va_start(ap, flags);
    const int mode = (flags & O_CREAT) ? va_arg(ap, int) : 0;
    va_end(ap);
    if (!strncmp(path, TG_PATH_USB_NODES "/", sizeof TG_PATH_USB_NODES)) return FAKE_USB_FD;
    return mode ? real_open(path, flags, mode) : real_open(path, flags);
}

static int test_close(int fd) { return fd == FAKE_USB_FD ? 0 : close(fd); }

static int test_ioctl(int fd, unsigned long req, ...) {
    va_list ap;
    va_start(ap, req);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    if (fd != FAKE_USB_FD) return ioctl(fd, req, arg);
    if (req == USBDEVFS_CLAIMINTERFACE) return 0;
    if (req == USBDEVFS_BULK) return handle_bulk((struct usbdevfs_bulktransfer *)arg);
    if (req == USBDEVFS_SUBMITURB) return urb_submit((struct usbdevfs_urb *)arg);
    if (req == USBDEVFS_REAPURBNDELAY || req == USBDEVFS_REAPURB) {
        struct usbdevfs_urb **out = arg;
        return urb_reap(out, req == USBDEVFS_REAPURB);
    }
    if (req == USBDEVFS_DISCARDURB) return 0;
    errno = EINVAL;
    return -1;
}

static int test_poll(struct pollfd *fds, nfds_t nfds, int timeout) {
    for (nfds_t i = 0; i < nfds; i++) {
        if (fds[i].fd == FAKE_USB_FD) {
            if (timeout > 0) g_mono_us += (uint64_t)timeout * 1000u;
            fds[i].revents = (short)fds[i].events;
            return 1;
        }
    }
    return poll(fds, nfds, timeout);
}

static int test_usleep(useconds_t us) {
    g_mono_us += (uint64_t)us;
    return 0;
}

static int test_clock_gettime(clockid_t clk, struct timespec *ts) {
    if (clk == CLOCK_MONOTONIC) {
        ts->tv_sec = (time_t)(g_mono_us / 1000000u);
        ts->tv_nsec = (long)((g_mono_us % 1000000u) * 1000u);
        return 0;
    }
    return clock_gettime(clk, ts);
}

#define FPVOS_S2_FUZZ_USB 1
#define __ANDROID__ 1
#define open  test_open
#define close test_close
#define ioctl test_ioctl
#define poll  test_poll
#define usleep test_usleep
#define clock_gettime test_clock_gettime
#undef _DEFAULT_SOURCE
#include "../service/s2_loader.c"
#undef open
#undef close
#undef ioctl
#undef poll
#undef usleep
#undef clock_gettime
#undef __ANDROID__
#undef FPVOS_S2_FUZZ_USB

#include "s2_loader.h"

static void usb_sysfs_setup(void) {
    assert(mkdir("sys", 0755) == 0 || errno == EEXIST);
    assert(mkdir("sys/ap", 0755) == 0 || errno == EEXIST);
    assert(mkdir("nodes", 0755) == 0 || errno == EEXIST);
    assert(mkdir("nodes/001", 0755) == 0 || errno == EEXIST);
    FILE *f = fopen("sys/ap/idVendor", "w");
    assert(f && fprintf(f, "%04x\n", (unsigned)TG_S2DSP_USB_VID) > 0 && fclose(f) == 0);
    f = fopen("sys/ap/idProduct", "w");
    assert(f && fprintf(f, "%04x\n", (unsigned)TG_S2DSP_USB_PID) > 0 && fclose(f) == 0);
    f = fopen("sys/ap/busnum", "w");
    assert(f && fputs("1\n", f) >= 0 && fclose(f) == 0);
    f = fopen("sys/ap/devnum", "w");
    assert(f && fputs("2\n", f) >= 0 && fclose(f) == 0);
    f = fopen("nodes/001/002", "w");
    assert(f && fclose(f) == 0);
}

static void sim_reset(void) {
    g_rand_answer = 0;
    g_have_req = 0;
    g_wrshm_off = 0;
    g_post_len = g_post_off = 0;
    g_rsp_magic = (int)FPVS_MAGIC;
    g_rsp_bad_cmd = 0;
    g_rsp_status = 0;
    g_rsp_len_override = -1;
    g_tune_status_once = 0;
    g_bulk_out_fail = 0;
    g_fail_data_after = 0;
    g_bulk_short_left = 0;
    g_bulk_in_fail = 0;
    g_post_zlp_budget = 0;
    g_post_chunk_cap = 0;
    g_stale_rsp = 0;
    g_drain_inject = 0;
    g_stream = NULL;
    g_stream_len = g_stream_off = 0u;
    g_stream_rsp_len = 0u;
    g_urb_n = 0;
    memset(g_urbs, 0, sizeof g_urbs);
    dev_free_all();
}

static uint32_t shm_addr(unsigned seed_off) {
    return 0x61000000u + (seed_off & 0x0fffffu);
}

static volatile unsigned g_sink;
static const uint8_t *g_wire;
static size_t g_wire_len;
static unsigned g_slots_seen, g_rand_slots, g_rand_cut, g_rand_bad;

static int slot_cb(const uint8_t slot[S2_FIQ_SLOT_BYTES], void *ctx) {
    (void)ctx;
    const uint8_t *w = g_wire + (size_t)g_slots_seen * g_wire_len;
    if (g_wire_len == (size_t)S2_FIQ_SLOT_BYTES) {
        assert(!memcmp(slot, w, S2_FIQ_SLOT_BYTES));
    } else if (g_wire_len == (size_t)S2_FIQ_SLOT_BYTES / 2u) {
        /* a half slot: its end is the slot's end from the telemetry on */
        const size_t tail = (size_t)S2_FIQ_SLOT_BYTES - S2_FIQ_TLM_OFF;
        assert(!memcmp(slot, w, g_wire_len - tail));
        assert(!memcmp(slot + S2_FIQ_TLM_OFF, w + g_wire_len - tail, tail));
    } else {
        /* a short slot: up to these words, then the telemetry and the last word */
        const size_t tlm = g_wire_len == (size_t)S2_WIRE_WORDS ? S2_WIRE_WORDS_TLM : FPVOS_BURST_SLOT_TLM;
        assert(!memcmp(slot, w, tlm));
        assert(!memcmp(slot + S2_FIQ_TLM_OFF, w + tlm, S2_WIRE_TLM_BYTES));
        assert(!memcmp(slot + S2_FIQ_SLOT_BYTES - 4u, w + g_wire_len - 4u, 4u));
    }
    g_slots_seen++;
    for (size_t i = 0; i < S2_FIQ_SLOT_BYTES; i++) g_sink += slot[i];
    s2_sched_tlm tlm;
    s2_sched_tlm_from_slot(slot, &tlm);
    return 0;
}

static int duplex_pull_noop(void *ctx, s2_duplex_pkt *pk) {
    (void)ctx;
    (void)pk;
    return 0;
}

static size_t wire_len_for_pay(uint32_t pay) {
    if (pay == S2_FIQ_WORDS_BYTES || pay == S2_FIQ_SEEK_BYTES) return (size_t)S2_WIRE_WORDS;
    if (pay == (uint32_t)S2_FIQ_BURST_BYTES) return (size_t)FPVOS_BURST_SLOT;
    if (pay == S2_FIQ_DDC_BYTES || pay == S2_FIQ_BINS_BYTES) return (size_t)S2_FIQ_SLOT_BYTES / 2u;
    return (size_t)S2_FIQ_SLOT_BYTES;
}

/* n_frames slots of one size with random bodies. cut: the stream ends early. bad: the answer's header is wrong. */
static void fuzz_stream_once(uint32_t pay, unsigned n_frames, int duplex, int cut, int bad) {
    const size_t wl = wire_len_for_pay(pay);
    uint8_t *wire = malloc((size_t)n_frames * wl);
    assert(wire);
    fill(wire, (size_t)n_frames * wl);
    for (unsigned f = 0; f < n_frames; f++) wr_le32(wire + (size_t)f * wl + 28u, pay);
    g_wire = wire;
    g_wire_len = wl;
    g_stream = wire;
    g_stream_len = cut ? rnd((uint32_t)((size_t)n_frames * wl)) : (size_t)n_frames * wl;
    g_stream_rsp_len = (uint32_t)((uint64_t)n_frames * S2_FIQ_SLOT_BYTES);
    g_stream_off = 0u;
    g_slots_seen = 0u;
    if (bad == 1) g_rsp_magic = (int)rnd(0x10000u);
    if (bad == 2) g_rsp_bad_cmd = 1;
    if (bad == 3) g_rsp_status = 1 + (int)rnd(8u);
    if (bad == 4) g_stream_rsp_len += 1u + rnd(64u);
    uint32_t got = 0;
    const int rc = duplex
        ? s2_bridge_stream_duplex(0u, n_frames, slot_cb, NULL, duplex_pull_noop, NULL, NULL, &got, 2000)
        : s2_bridge_stream_fiq_cb(0u, n_frames, slot_cb, NULL, NULL, &got, 2000);
    const unsigned whole = bad ? 0u : (unsigned)(g_stream_len / wl);
    assert((rc == 0) == (!bad && !cut));
    assert(got == whole && g_slots_seen == whole);
    free(wire);
    g_stream = NULL;
}

static void fuzz_stream_random(void) {
    static const uint32_t pays[] = {
        S2_FIQ_WORDS_BYTES, (uint32_t)S2_FIQ_BURST_BYTES, S2_FIQ_DDC_BYTES,
        S2_FIQ_BINS_BYTES, S2_FIQ_PAYLOAD_BYTES, S2_FIQ_SEEK_BYTES
    };
    const uint32_t pay = rnd(4u) ? pays[rnd(6u)] : rnd(0x20000u);
    const unsigned n = 1u + rnd(3u);
    const int duplex = rnd(4u) == 0u, bad = rnd(6u) ? 0 : 1 + (int)rnd(4u), cut = !bad && rnd(5u) == 0u;
    fuzz_stream_once(pay, n, duplex, cut, bad);
    if (bad) g_rand_bad++;
    else if (cut) g_rand_cut++;
    else g_rand_slots++;
}

/* Every command whose answer is parsed, with a random status, length and content */
static void fuzz_answer(void) {
    g_rand_answer = 1;
    g_rsp_status = rnd(3u) ? 0 : 1 + (int)rnd(8u);
    const uint32_t which = rnd(9u);
    uint8_t buf[64];
    switch (which) {
    case 0: {
        s2_l1c_stat st;
        (void)s2_bridge_l1c_stat(&st, 500);
        break;
    }
    case 1: {
        s2_tx_info info;
        g_rsp_len_override = rnd(2u) ? (int)rnd(49u) : -1;
        (void)s2_bridge_tx_info(&info, 500);
        break;
    }
    case 2: {
        struct fpvos_l1c_tx_tlm tlm;
        g_rsp_len_override = rnd(2u) ? (int)rnd((uint32_t)sizeof tlm + 5u) : -1;
        (void)s2_bridge_tx_pwr_query(&tlm, 500);
        break;
    }
    case 3: {
        s2_sched_tlm tlm;
        g_rsp_len_override = (int)rnd(85u);
        (void)s2_bridge_sched_stop(&tlm, 600);
        break;
    }
    case 4: {
        uint32_t w[16];
        g_rsp_len_override = rnd(2u) ? (int)rnd(69u) : -1;
        (void)s2_bridge_dsp_status(w, 500);
        break;
    }
    case 5: {
        const int len = (int)rnd(21u);
        g_rsp_len_override = len;
        const uint32_t status = (uint32_t)g_rsp_status;
        const int rc = s2_bridge_read_shm(shm_addr(rnd(4096u)), buf, 16u, 600);
        if (len != 16 || status != 0u) assert(rc != 0);
        break;
    }
    case 6:
        s2_dsp_image_report();
        break;
    case 7:
        assert(s2_bridge_burst_check() != 0); /* random bytes are not the image regression_burst_check() left there */
        break;
    default: {
        uint32_t magic = 0xdeadbeefu, tbl[25 * 5 + 1];
        fill((uint8_t *)tbl, sizeof tbl);
        dev_write((uint32_t)TG_S2DSP_IPC_TABLE_BASE, &magic, sizeof magic);
        dev_write((uint32_t)TG_S2DSP_IPC_TABLE_BASE + 4u, tbl, sizeof tbl);
        g_rand_answer = 0;
        g_tune_status_once = 1 + (int)rnd(8u);
        (void)s2_bridge_tune_5g(5130u + rnd(839u), rnd(8u), NULL, 800);
        break;
    }
    }
}

static void fuzz_xfer(unsigned kind, uint32_t param) {
    uint8_t buf[4096];
    memset(buf, 0, sizeof buf);
    const uint32_t addr = shm_addr(param);
    const size_t len = 8u + (size_t)(param & 0x7fu);
    switch (kind % 14u) {
    case 0: {
        sim_reset();
        for (size_t i = 0; i < len && i < sizeof buf; i++) buf[i] = (uint8_t)(0xa0u + i);
        dev_write(addr, buf, len);
        g_post_zlp_budget = (int)(1u + (param & 3u));
        g_post_chunk_cap = (int)(8u + (param & 7u));
        assert(s2_bridge_read_shm(addr, buf, len, 1200) == 0);
        for (size_t i = 0; i < len; i++) assert(buf[i] == (uint8_t)(0xa0u + i));
        break;
    }
    case 1: {
        const size_t wlen = ((len + 3u) & ~3u);
        assert(wlen <= sizeof buf);
        fill(buf, wlen);
        assert(s2_bridge_write_shm(addr, buf, wlen, 800) == 0);
        break;
    }
    case 2:
        g_rsp_status = (int)(1u + (param & 7u));
        g_rsp_magic = (int)FPVS_MAGIC;
        (void)s2_bridge_tune_5g(5130u + (param % 839u), param & 7u, NULL, 800);
        g_rsp_status = 0;
        break;
    case 3:
        g_drain_inject = 2u;
        g_rsp_magic = (int)(param & 1u ? 0 : FPVS_MAGIC);
        fill(buf, 16u);
        dev_write(addr, buf, 16u);
        (void)s2_bridge_read_shm(addr, buf, 16u, 600);
        g_rsp_magic = (int)FPVS_MAGIC;
        break;
    case 4:
        g_rsp_bad_cmd = (int)(1 + (param & 1u));
        (void)s2_bridge_read_shm(addr, buf, 16u, 600);
        g_rsp_bad_cmd = 0;
        break;
    case 5:
        g_rsp_len_override = (int)(64 + (param & 0x3fu));
        (void)s2_bridge_read_shm(addr, buf, 16u, 600);
        g_rsp_len_override = -1;
        break;
    case 6:
        if (param & 1u) g_fail_data_after = 1; /* the data of a write does not go out */
        else g_bulk_out_fail = 1;
        (void)s2_bridge_write_shm(addr, buf, 8u, 400);
        break;
    case 7:
        g_bulk_short_left = 1 + (int)(param & 1u);
        g_bulk_short_return = 2u + (param & 3u);
        (void)s2_bridge_write_shm(addr, buf, 32u, 800);
        break;
    case 8: {
        s2_l1c_stat st;
        (void)s2_bridge_l1c_stat(&st, 500);
        s2_tx_info info;
        (void)s2_bridge_tx_info(&info, 500);
        break;
    }
    case 9: {
        uint32_t spi[4] = { 0 };
        uint32_t desc[6] = { 0 };
        fill((uint8_t *)spi, sizeof spi);
        (void)s2_bridge_rfc_splice(0u, spi, 2u, desc, 5u, NULL, 400);
        break;
    }
    case 10: {
        struct fpvos_l1c_tx_tlm tlm;
        (void)s2_bridge_tx_pwr_query(&tlm, 500);
        break;
    }
    case 11: {
        uint8_t ref[16];
        for (size_t i = 0; i < 16u; i++) ref[i] = (uint8_t)(0x33u + i);
        dev_write(addr, ref, 16u);
        memset(buf, 0, sizeof buf);
        g_stale_rsp = 1;
        assert(s2_bridge_read_shm(addr, buf, 16u, 1200) == 0);
        assert(memcmp(buf, ref, 16u) == 0);
        break;
    }
    case 12: {
        uint32_t w[16];
        (void)s2_bridge_dsp_status(w, 500);
        break;
    }
    case 13: {
        s2_sched_tlm tlm;
        (void)s2_bridge_sched_stop(&tlm, 600);
        break;
    }
    default:
        break;
    }
}

static void regression_slot_copy_normalized(void) {
    uint8_t src[S2_FIQ_SLOT_BYTES], dst[S2_FIQ_SLOT_BYTES];
    memset(src, 0, sizeof src);
    wr_le32(src + 28u, S2_FIQ_WORDS_BYTES);
    memset(src + S2_FIQ_TLM_OFF, 0x5cu, S2_WIRE_TLM_BYTES);
    wr_le32(src + S2_FIQ_SLOT_BYTES - 4u, 0x0badf00du);
    memset(src + S2_WIRE_WORDS_TLM, 0xa0, S2_WIRE_TLM_BYTES);
    s2_fiq_slot_copy(dst, src);
    assert(dst[S2_FIQ_TLM_OFF] == 0x5c);
}

static void regression_tune_ipc_diag(void) {
    sim_reset();
    usb_sysfs_setup();
    uint32_t magic = 0xdeadbeefu;
    dev_write((uint32_t)TG_S2DSP_IPC_TABLE_BASE, &magic, sizeof magic);
    g_tune_status_once = 1;
    assert(s2_bridge_tune_5g(5800u, 0u, NULL, 1200) < 0);
}

static void regression_dsp_report(void) {
    sim_reset();
    usb_sysfs_setup();
    uint32_t zero = 0u;
    dev_write((uint32_t)TG_S2DSP_L1C_ASSERT_FLAG_SHM, &zero, sizeof zero);
    dev_write((uint32_t)TG_S2DSP_DSP_PMU_BASE + 0x020u, &zero, sizeof zero);
    dev_write((uint32_t)TG_S2DSP_DSP_PMU_BASE + 0x0fcu, &zero, sizeof zero);
    dev_write((uint32_t)TG_S2DSP_DSP_PMU_BASE + 0x114u, &zero, sizeof zero);
    s2_dsp_image_report();
}

static void regression_burst_check(void) {
    sim_reset();
    usb_sysfs_setup();
    uint8_t boot[64];
    uint8_t image[128];
    memset(boot, 0x11, sizeof boot);
    memset(image, 0x22, sizeof image);
    static uint32_t *cells;
    static uint32_t *thin;
    if (!cells) {
        cells = calloc(FPVOS_BURST_CELLS_ALL, sizeof *cells);
        thin = calloc(FPVOS_BURST_THIN_ALL, sizeof *thin);
        assert(cells && thin);
    }
    memset(cells, 0, FPVOS_BURST_CELLS_ALL * sizeof *cells);
    memset(thin, 0, FPVOS_BURST_THIN_ALL * sizeof *thin);
    assert(s2_bridge_burst_image(boot, sizeof boot, image, sizeof image, cells, thin) == 0);
    assert(s2_bridge_burst_check() == 0);
}

static void regression_stale_discarded(void) {
    sim_reset();
    usb_sysfs_setup();
    uint8_t got[32];
    for (size_t i = 0; i < 16u; i++) got[i] = (uint8_t)(0x44u + i);
    dev_write(shm_addr(0x2000u), got, 16u);
    g_stale_rsp = 1;
    assert(s2_bridge_read_shm(shm_addr(0x2000u), got, 16u, 1200) == 0);
    assert(got[0] == 0x44u);
    assert(got[15] == 0x53u);
}

static void regression_zlp_payload(void) {
    sim_reset();
    usb_sysfs_setup();
    uint8_t expect[24], got[24];
    for (size_t i = 0; i < sizeof expect; i++) expect[i] = (uint8_t)(0x80u + i);
    dev_write(shm_addr(0x3000u), expect, sizeof expect);
    g_post_chunk_cap = 8;
    g_post_zlp_budget = 1;
    assert(s2_bridge_read_shm(shm_addr(0x3000u), got, sizeof got, 1200) == 0);
    assert(memcmp(got, expect, sizeof expect) == 0);
}

static void regression_xfer_fail_data(void) {
    sim_reset();
    usb_sysfs_setup();
    g_fail_data_after = 1;
    uint8_t b[32] = { 0 };
    assert(s2_bridge_write_shm(shm_addr(0xa000u), b, sizeof b, 400) < 0);
}

static void regression_sched_tlm_ext(void) {
    sim_reset();
    usb_sysfs_setup();
    s2_sched_tlm tlm;
    memset(&tlm, 0, sizeof tlm);
    assert(s2_bridge_sched_stop(&tlm, 600) == 0);
    assert(tlm.enabled == 1u);
    assert(tlm.duplex_writes == 9u);
    assert(tlm.duplex_rejects == 2u);
    assert(tlm.txdfe_hold == 1u);
    assert(tlm.heartbeat == 4u);
}

static void assert_hit(const struct s2_fuzz_usb_hit *h) {
    assert(h->wire_full);
    assert(h->wire_words);
    assert(h->wire_burst);
    assert(h->wire_half);
    assert(h->unfold_words);
    assert(h->unfold_burst);
    assert(h->unfold_shift);
    assert(h->sched_short);
    assert(h->sched_base);
    assert(h->sched_ext);
    assert(h->xfer_ok);
    assert(h->xfer_fail_magic);
    assert(h->xfer_fail_cmd);
    assert(h->xfer_fail_len);
    assert(h->xfer_fail_data);
    assert(h->xfer_fail_answer);
    assert(h->xfer_drain);
    assert(h->xfer_zlp);
    assert(h->stream_slots);
    assert(h->stream_duplex);
    assert(h->tune_ipc_diag);
    assert(h->dsp_report);
    assert(h->burst_check);
}

int main(void) {
    char root[] = "/tmp/s2_usb_fuzz_XXXXXX";
    assert(mkdtemp(root));
    assert(chdir(root) == 0);
    usb_sysfs_setup();

    memset(&s2_fuzz_usb_hit, 0, sizeof s2_fuzz_usb_hit);
    regression_slot_copy_normalized();
    regression_tune_ipc_diag();
    regression_dsp_report();
    regression_burst_check();
    regression_stale_discarded();
    regression_zlp_payload();
    regression_xfer_fail_data();
    regression_sched_tlm_ext();

    static const uint32_t pays[] = {
        S2_FIQ_WORDS_BYTES, (uint32_t)S2_FIQ_BURST_BYTES, S2_FIQ_DDC_BYTES,
        S2_FIQ_BINS_BYTES, S2_FIQ_PAYLOAD_BYTES, S2_FIQ_SEEK_BYTES
    };
    for (unsigned k = 0; k < 6u; k++) {
        sim_reset();
        usb_sysfs_setup();
        fuzz_stream_once(pays[k], 1u + (k & 1u), 0, 0, 0);
    }
    sim_reset();
    usb_sysfs_setup();
    fuzz_stream_once(S2_FIQ_WORDS_BYTES, 2u, 1, 0, 0);

    /* from here on the random rounds have to reach the deep paths themselves */
    memset(&s2_fuzz_usb_hit, 0, sizeof s2_fuzz_usb_hit);

    for (unsigned s = 0; s < 2u; s++) {
        g_rng = s ? SEED1 : SEED0;
        for (unsigned r = 0; r < ROUNDS; r++) {
            sim_reset();
            usb_sysfs_setup();
            const uint32_t param = rnd(0x80000u) ^ (r * 0x9e3779b9u);
            fuzz_xfer(rnd(14u) + r, param);
            sim_reset();
            fuzz_answer();
            if (r % 25u == 0u) {
                sim_reset();
                fuzz_stream_random();
            }
        }
    }

    printf("s2_usb_fuzz: ok wire(f/w/b/h=%u/%u/%u/%u) unfold(w/b/s=%u/%u/%u) sched(s/b/e=%u/%u/%u) "
           "xfer(ok/m/c/l/d/a/dr/z/st=%u/%u/%u/%u/%u/%u/%u/%u/%u) stream=%u duplex=%u ipc=%u dsp=%u burst=%u sink=%u\n",
           s2_fuzz_usb_hit.wire_full, s2_fuzz_usb_hit.wire_words, s2_fuzz_usb_hit.wire_burst,
           s2_fuzz_usb_hit.wire_half, s2_fuzz_usb_hit.unfold_words, s2_fuzz_usb_hit.unfold_burst,
           s2_fuzz_usb_hit.unfold_shift, s2_fuzz_usb_hit.sched_short, s2_fuzz_usb_hit.sched_base,
           s2_fuzz_usb_hit.sched_ext, s2_fuzz_usb_hit.xfer_ok, s2_fuzz_usb_hit.xfer_fail_magic,
           s2_fuzz_usb_hit.xfer_fail_cmd, s2_fuzz_usb_hit.xfer_fail_len, s2_fuzz_usb_hit.xfer_fail_data,
           s2_fuzz_usb_hit.xfer_fail_answer, s2_fuzz_usb_hit.xfer_drain, s2_fuzz_usb_hit.xfer_zlp,
           s2_fuzz_usb_hit.xfer_status, s2_fuzz_usb_hit.stream_slots, s2_fuzz_usb_hit.stream_duplex,
           s2_fuzz_usb_hit.tune_ipc_diag, s2_fuzz_usb_hit.dsp_report, s2_fuzz_usb_hit.burst_check, g_sink);
    assert_hit(&s2_fuzz_usb_hit);
    assert(g_rand_slots && g_rand_cut && g_rand_bad);

    dev_free_all();
    char cmd[96];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", root);
    assert(chdir("/") == 0 && system(cmd) == 0);
    puts("s2_usb_fuzz: OK");
    return 0;
}