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
enum { FAKE_USB_FD = 151, MAX_URBS = 40 };

struct fpvs_req_sim { uint32_t magic, cmd, a0, a1; };
struct fpvs_rsp_sim { uint32_t magic, cmd, status, len; };

static uint32_t g_rng;
static uint64_t g_mono_us;

static struct fpvs_req_sim g_req;
static int g_have_req;
static size_t g_wrshm_off;
static uint8_t g_dev_shm[1u << 20];

static int g_rsp_magic, g_rsp_bad_cmd, g_rsp_status;
static int g_rsp_len_override;
static int g_bulk_out_fail;
static int g_fail_data_after;
static int g_bulk_short_left;
static unsigned g_bulk_short_return;
static int g_bulk_in_fail;
static int g_post_zlp_budget;
static int g_stale_rsp;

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

static uint32_t rsp_payload_len(const struct fpvs_req_sim *req) {
    if (g_rsp_len_override >= 0) return (uint32_t)g_rsp_len_override;
    if (req->cmd == FPVS_CMD_STREAM_FIQ)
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
    const size_t rem = g_post_len - g_post_off;
    const size_t n = b->len < rem ? b->len : rem;
    uint8_t *o = (uint8_t *)b->data;
    if (g_post_cmd == FPVS_CMD_RDSHM && g_post_a0 + g_post_off + n <= sizeof g_dev_shm)
        memcpy(o, g_dev_shm + g_post_a0 + g_post_off, n);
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
    } else memset(o, 0, n);
    g_post_off += n;
    if (g_post_off >= g_post_len) g_post_len = 0u;
    if (g_post_zlp_budget > 0) {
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
    if (b->len > 64u && !g_have_req && g_post_len == 0u) {
        errno = EAGAIN;
        g_mono_us += 21000u;
        return -1;
    }
    if (!g_have_req && g_post_len > 0u) return deliver_post(b);
    if (g_stale_rsp && b->len >= sizeof(struct fpvs_rsp_sim)) {
        struct fpvs_rsp_sim stale = { 0xdeadbeefu, 99u, 1u, 0u };
        memcpy(b->data, &stale, sizeof stale);
        g_stale_rsp = 0;
        return (int)sizeof stale;
    }
    if (!g_have_req) {
        errno = EAGAIN;
        g_mono_us += 21000u;
        return -1;
    }
    if (b->len >= sizeof(struct fpvs_rsp_sim)) {
        struct fpvs_rsp_sim rsp;
        rsp.magic = g_rsp_magic;
        rsp.cmd = g_rsp_bad_cmd ? g_req.cmd + 1u : g_req.cmd;
        rsp.status = (uint32_t)g_rsp_status;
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
        if (b->len > n) b->len = n;
        return (int)b->len;
    }
    const uint8_t *p = (const uint8_t *)b->data;
    if (b->len == sizeof g_req && !g_have_req) {
        memcpy(&g_req, p, sizeof g_req);
        g_have_req = 1;
        g_wrshm_off = 0u;
        return (int)b->len;
    }
    if (g_have_req && g_req.cmd == FPVS_CMD_WRSHM && b->len > 0u) {
        if (g_fail_data_after) {
            g_fail_data_after = 0;
            errno = EIO;
            return -1;
        }
        if (g_req.a0 + g_wrshm_off + b->len <= sizeof g_dev_shm)
            memcpy(g_dev_shm + g_req.a0 + g_wrshm_off, p, b->len);
        g_wrshm_off += b->len;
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
    if (g_urb_n >= MAX_URBS) return -1;
    g_urbs[g_urb_n].u = u;
    g_urbs[g_urb_n].busy = 1;
    g_urb_n++;
    return 0;
}

static int urb_reap(struct usbdevfs_urb **out) {
    for (int i = 0; i < g_urb_n; i++) {
        if (!g_urbs[i].busy) continue;
        struct usbdevfs_urb *u = g_urbs[i].u;
        size_t need = (size_t)u->buffer_length;
        size_t rem = g_stream_len > g_stream_off ? g_stream_len - g_stream_off : 0u;
        size_t take = need < rem ? need : rem;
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
        return urb_reap(out);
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
    g_have_req = 0;
    g_wrshm_off = 0;
    g_post_len = g_post_off = 0;
    g_rsp_magic = (int)FPVS_MAGIC;
    g_rsp_bad_cmd = 0;
    g_rsp_status = 0;
    g_rsp_len_override = -1;
    g_bulk_out_fail = 0;
    g_fail_data_after = 0;
    g_bulk_short_left = 0;
    g_bulk_in_fail = 0;
    g_post_zlp_budget = 0;
    g_stale_rsp = 0;
    g_stream = NULL;
    g_stream_len = g_stream_off = 0u;
    g_stream_rsp_len = 0u;
    g_urb_n = 0;
    memset(g_urbs, 0, sizeof g_urbs);
}

static size_t wire_bytes_for_pay(uint32_t pay) {
    if (pay == S2_FIQ_WORDS_BYTES || pay == S2_FIQ_SEEK_BYTES) return (size_t)S2_WIRE_WORDS;
    if (pay == (uint32_t)S2_FIQ_BURST_BYTES) return (size_t)FPVOS_BURST_SLOT;
    if (pay == S2_FIQ_DDC_BYTES || pay == S2_FIQ_BINS_BYTES) return (size_t)S2_FIQ_SLOT_BYTES / 2u;
    return (size_t)S2_FIQ_SLOT_BYTES;
}

static void make_slot(uint8_t *slot, uint32_t pay) {
    memset(slot, 0, (size_t)S2_FIQ_SLOT_BYTES);
    fill(slot, 64u);
    wr_le32(slot + 28u, pay);
    const size_t wire = wire_bytes_for_pay(pay);
    if (pay == S2_FIQ_WORDS_BYTES) {
        memset(slot + S2_WIRE_WORDS_TLM, 0x5cu, S2_WIRE_TLM_BYTES);
        wr_le32(slot + S2_WIRE_WORDS - 4u, 0x0badf00du);
    } else if (pay == (uint32_t)S2_FIQ_BURST_BYTES) {
        memset(slot + FPVOS_BURST_SLOT_TLM, 0x6du, S2_WIRE_TLM_BYTES);
        wr_le32(slot + FPVOS_BURST_SLOT - 4u, 0xc0ffee00u);
    } else if (pay == S2_FIQ_DDC_BYTES || pay == S2_FIQ_BINS_BYTES) {
        memset(slot + S2_FIQ_TLM_OFF - wire, 0x7eu, (size_t)S2_FIQ_SLOT_BYTES - S2_FIQ_TLM_OFF);
    }
}

static volatile unsigned g_sink;

static int slot_cb(const uint8_t slot[S2_FIQ_SLOT_BYTES], void *ctx) {
    (void)ctx;
    for (size_t i = 0; i < S2_FIQ_SLOT_BYTES; i++) g_sink += slot[i];
    s2_sched_tlm tlm;
    s2_sched_tlm_from_slot(slot, &tlm);
    return 0;
}

static void fuzz_stream_once(unsigned pay_kind) {
    static const uint32_t pays[] = {
        S2_FIQ_WORDS_BYTES, (uint32_t)S2_FIQ_BURST_BYTES, S2_FIQ_DDC_BYTES,
        S2_FIQ_BINS_BYTES, S2_FIQ_PAYLOAD_BYTES, S2_FIQ_SEEK_BYTES
    };
    const uint32_t pay = pays[pay_kind % (sizeof pays / sizeof pays[0])];
    const unsigned n_frames = 1u;
    uint8_t *wire_buf = malloc((size_t)n_frames * (size_t)S2_FIQ_SLOT_BYTES);
    assert(wire_buf);
    size_t wire_total = 0u;
    for (unsigned f = 0; f < n_frames; f++) {
        uint8_t slot[S2_FIQ_SLOT_BYTES];
        make_slot(slot, pay);
        const size_t w = wire_bytes_for_pay(pay);
        memcpy(wire_buf + wire_total, slot, w);
        wire_total += w;
    }
    g_stream = wire_buf;
    g_stream_len = wire_total;
    g_stream_rsp_len = (uint32_t)((uint64_t)n_frames * S2_FIQ_SLOT_BYTES);
    g_stream_off = 0u;
  uint32_t got = 0;
  (void)s2_bridge_stream_fiq_cb(0u, n_frames, slot_cb, NULL, NULL, &got, 5000);
    free(wire_buf);
    g_stream = NULL;
}

static void fuzz_xfer(unsigned kind) {
    uint8_t buf[256];
    memset(buf, 0, sizeof buf);
    switch (kind % 12u) {
    case 0:
        sim_reset();
        if (!rnd(16)) g_post_zlp_budget = 1 + (int)rnd(3u);
        (void)s2_bridge_read_shm(0x61000000u + rnd(0x10000u), buf, 16u + rnd(128u), 400);
        break;
    case 1: {
        uint8_t pay[64];
        fill(pay, sizeof pay);
        (void)s2_bridge_write_shm(0x61001000u, pay, (size_t)(8u + rnd(8u) * 4u), 400);
        break;
    }
    case 2:
        g_rsp_status = 1;
        (void)s2_bridge_tune_5g(5130u + rnd(839u), rnd(8), NULL, 800);
        g_rsp_status = 0;
        break;
    case 3:
        g_rsp_magic = 0;
        (void)s2_bridge_read_shm(0x61002000u, buf, 8u, 400);
        g_rsp_magic = (int)FPVS_MAGIC;
        break;
    case 4:
        g_rsp_bad_cmd = 1;
        (void)s2_bridge_read_shm(0x61003000u, buf, 8u, 400);
        g_rsp_bad_cmd = 0;
        break;
    case 5:
        g_rsp_len_override = 64;
        (void)s2_bridge_read_shm(0x61004000u, buf, 16u, 400);
        g_rsp_len_override = -1;
        break;
    case 6:
        g_bulk_out_fail = 1;
        (void)s2_bridge_write_shm(0u, buf, 8u, 400);
        break;
    case 7:
        g_bulk_short_left = 1;
        g_bulk_short_return = 2u;
        (void)s2_bridge_write_shm(0x61005000u, buf, 32u, 800);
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
        (void)s2_bridge_rfc_splice(0u, spi, 2u, desc, 5u, NULL, 400);
        break;
    }
    case 10: {
        struct fpvos_l1c_tx_tlm tlm;
        (void)s2_bridge_tx_pwr_query(&tlm, 500);
        break;
    }
    case 11:
        g_stale_rsp = 1;
        (void)s2_bridge_read_shm(0x61006000u, buf, 8u, 800);
        break;
    default:
        break;
    }
}

static void regression_half_wire(void) {
    uint8_t src[S2_FIQ_SLOT_BYTES], dst[S2_FIQ_SLOT_BYTES];
    memset(src, 0, sizeof src);
    wr_le32(src + 28u, S2_FIQ_DDC_BYTES);
    const size_t half = (size_t)S2_FIQ_SLOT_BYTES / 2u;
    memset(src + S2_FIQ_TLM_OFF - half, 0x7eu, (size_t)S2_FIQ_SLOT_BYTES - S2_FIQ_TLM_OFF);
    s2_fiq_slot_copy(dst, src);
    assert(dst[S2_FIQ_TLM_OFF] == 0x7eu);
}

static void regression_words_wire(void) {
    uint8_t src[S2_FIQ_SLOT_BYTES], dst[S2_FIQ_SLOT_BYTES];
    memset(src, 0, sizeof src);
    wr_le32(src + 28u, S2_FIQ_WORDS_BYTES);
    memset(src + S2_WIRE_WORDS_TLM, 0x5cu, S2_WIRE_TLM_BYTES);
    s2_fiq_slot_copy(dst, src);
    assert(dst[S2_FIQ_TLM_OFF] == 0x5cu);
}

static void regression_payload_wire(void) {
    uint8_t src[S2_FIQ_SLOT_BYTES], dst[S2_FIQ_SLOT_BYTES];
    memset(src, 0, sizeof src);
    wr_le32(src + 28u, S2_FIQ_PAYLOAD_BYTES);
    src[8] = 0x42;
    s2_fiq_slot_copy(dst, src);
    assert(dst[8] == 0x42);
}

static void regression_burst_slot_copy(void) {
    uint8_t src[S2_FIQ_SLOT_BYTES], dst[S2_FIQ_SLOT_BYTES];
    memset(src, 0, sizeof src);
    wr_le32(src + 28u, (uint32_t)S2_FIQ_BURST_BYTES);
    memset(src + FPVOS_BURST_SLOT_TLM, 0x6d, S2_WIRE_TLM_BYTES);
    wr_le32(src + FPVOS_BURST_SLOT - 4u, 0xc0ffee00u);
    s2_fiq_slot_copy(dst, src);
    assert(dst[S2_FIQ_TLM_OFF] == 0x6d);
    const uint32_t tail =
        (uint32_t)dst[S2_FIQ_SLOT_BYTES - 4] | ((uint32_t)dst[S2_FIQ_SLOT_BYTES - 3] << 8) |
        ((uint32_t)dst[S2_FIQ_SLOT_BYTES - 2] << 16) | ((uint32_t)dst[S2_FIQ_SLOT_BYTES - 1] << 24);
    assert(tail == 0xc0ffee00u);
}

static void regression_sched_short_and_ext(void) {
    s2_sched_tlm out;
    s2_sched_tlm_from_slot(NULL, &out);
    assert(out.cur_gen == 0u);
    sim_reset();
    assert(s2_bridge_sched_stop(&out, 800) == 0);
    assert(out.enabled == 1u);
    assert(out.duplex_writes == 9u && out.heartbeat == 4u);
}

static void regression_zlp_and_drain(void) {
    sim_reset();
    uint8_t got[32];
    g_post_zlp_budget = 1;
    assert(s2_bridge_read_shm(0x61007000u, got, 16u, 800) == 0);
    g_post_zlp_budget = 0;
    sim_reset();
    usb_sysfs_setup();
    g_rsp_magic = 0;
    assert(s2_bridge_read_shm(0x61008000u, got, 8u, 400) < 0);
    g_rsp_magic = (int)FPVS_MAGIC;
    g_stale_rsp = 1;
    assert(s2_bridge_read_shm(0x61009000u, got, 8u, 800) == 0);
}

static void regression_xfer_fail_data(void) {
    sim_reset();
    usb_sysfs_setup();
    g_fail_data_after = 1;
    uint8_t b[32] = { 0 };
    assert(s2_bridge_write_shm(0x6100a000u, b, sizeof b, 400) < 0);
}

static void regression_xfer_status(void) {
    sim_reset();
    g_rsp_status = 3;
    assert(s2_bridge_tune_5g(5800u, 0u, NULL, 800) < 0);
    g_rsp_status = 0;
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
    assert(h->stream_slots);
}

int main(void) {
    char root[] = "/tmp/s2_usb_fuzz_XXXXXX";
    assert(mkdtemp(root));
    assert(chdir(root) == 0);
    usb_sysfs_setup();

    memset(&s2_fuzz_usb_hit, 0, sizeof s2_fuzz_usb_hit);
    regression_burst_slot_copy();
    regression_words_wire();
    regression_half_wire();
    regression_payload_wire();
    regression_sched_short_and_ext();
    regression_zlp_and_drain();
    regression_xfer_fail_data();
    regression_xfer_status();
    for (unsigned s = 0; s < 2u; s++) {
        g_rng = s ? SEED1 : SEED0;
        for (unsigned r = 0; r < ROUNDS; r++) {
            sim_reset();
            fuzz_xfer(r);
        }
    }

    for (unsigned k = 0; k < 6u; k++) {
        sim_reset();
        usb_sysfs_setup();
        fuzz_stream_once(k);
    }

    printf("s2_usb_fuzz: ok wire(f/w/b/h=%u/%u/%u/%u) unfold(w/b/s=%u/%u/%u) sched(s/b/e=%u/%u/%u) "
           "xfer(ok/m/c/l/d/a/dr/z/st=%u/%u/%u/%u/%u/%u/%u/%u/%u) stream=%u sink=%u\n",
           s2_fuzz_usb_hit.wire_full, s2_fuzz_usb_hit.wire_words, s2_fuzz_usb_hit.wire_burst,
           s2_fuzz_usb_hit.wire_half, s2_fuzz_usb_hit.unfold_words, s2_fuzz_usb_hit.unfold_burst,
           s2_fuzz_usb_hit.unfold_shift, s2_fuzz_usb_hit.sched_short, s2_fuzz_usb_hit.sched_base,
           s2_fuzz_usb_hit.sched_ext, s2_fuzz_usb_hit.xfer_ok, s2_fuzz_usb_hit.xfer_fail_magic,
           s2_fuzz_usb_hit.xfer_fail_cmd, s2_fuzz_usb_hit.xfer_fail_len, s2_fuzz_usb_hit.xfer_fail_data,
           s2_fuzz_usb_hit.xfer_fail_answer, s2_fuzz_usb_hit.xfer_drain, s2_fuzz_usb_hit.xfer_zlp,
           s2_fuzz_usb_hit.xfer_status, s2_fuzz_usb_hit.stream_slots, g_sink);
    assert_hit(&s2_fuzz_usb_hit);

    char cmd[96];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", root);
    assert(chdir("/") == 0 && system(cmd) == 0);
    puts("s2_usb_fuzz: OK");
    return 0;
}