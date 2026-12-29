/*
 * s2_loader_stream_urb_test.c — FIQ stream reassembly over async USBDEVFS URBs
 * (short-wire slot normalization, full-slot multi-URB fill, callback abort).
 * Fake IN/OUT bulk + URB.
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
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <poll.h>
#include <time.h>
#include <unistd.h>

#include <linux/usbdevice_fs.h>

#include "fpvos_bridge_cmd.h"
#include "s2_loader.h"
#include "tg_fpvos_contract.h"

#undef TG_PATH_USB_SYSFS
#undef TG_PATH_USB_NODES
#define TG_PATH_USB_SYSFS "sys"
#define TG_PATH_USB_NODES "nodes"

#include "tg_contract.h"

#define PROP_VALUE_MAX 92
static int __system_property_set(const char *k, const char *v) { (void)k; (void)v; return -1; }
static int __system_property_get(const char *k, char *v) { (void)k; v[0] = 0; return 0; }

enum { FAKE_USB_FD = 152, MAX_PEND_URBS = 48 };
static struct usbdevfs_urb *g_pending[MAX_PEND_URBS];
static int g_pend_n;
static struct { uint32_t magic, cmd, a0, a1; } g_stream_req;
static uint8_t g_wire_frame[S2_FIQ_SLOT_BYTES];
static size_t g_wire_frame_len;
static size_t g_wire_send_len;
static size_t g_wire_off;
static int g_stream_live;
static uint64_t g_mono_us;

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
    const size_t np = sizeof TG_PATH_USB_NODES;
    if (!strncmp(path, TG_PATH_USB_NODES "/", np > 0 ? np : 1)) return FAKE_USB_FD;
    return mode ? real_open(path, flags, mode) : open(path, flags);
}

static int test_close(int fd) { return fd == FAKE_USB_FD ? 0 : close(fd); }

static void wr_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static int complete_in_urb(struct usbdevfs_urb *u) {
    if (!g_stream_live || g_wire_off >= g_wire_send_len) {
        u->actual_length = 0;
        u->status = 0;
        return 0;
    }
    const size_t rem = g_wire_send_len - g_wire_off;
    const size_t n = (size_t)u->buffer_length < rem ? (size_t)u->buffer_length : rem;
    size_t out = 0u;
    while (out < n) {
        const size_t frame_off = (g_wire_off + out) % g_wire_frame_len;
        size_t take = g_wire_frame_len - frame_off;
        if (take > n - out) take = n - out;
        memcpy((uint8_t *)u->buffer + out, g_wire_frame + frame_off, take);
        out += take;
    }
    g_wire_off += n;
    u->actual_length = (int)n;
    u->status = 0;
    return (int)n;
}

static int bulk_out(struct usbdevfs_bulktransfer *b) {
    if (b->len == 16u) {
        uint32_t cmd;
        memcpy(&cmd, (const uint8_t *)b->data + 4u, 4u);
        if (cmd == FPVS_CMD_STREAM_FIQ) memcpy(&g_stream_req, b->data, 16u);
    }
    return (int)b->len;
}

static int bulk_in(struct usbdevfs_bulktransfer *b) {
    if (b->len >= 16u && g_stream_req.cmd == FPVS_CMD_STREAM_FIQ) {
        struct { uint32_t magic, cmd, status, len; } rsp;
        rsp.magic = FPVS_MAGIC;
        rsp.cmd = FPVS_CMD_STREAM_FIQ;
        rsp.status = 0u;
        const uint32_t n_frames = g_stream_req.a1;
        rsp.len = n_frames * S2_FIQ_SLOT_BYTES;
        g_wire_send_len = (size_t)n_frames * g_wire_frame_len;
        g_wire_off = 0u;
        g_stream_live = 1;
        memcpy(b->data, &rsp, 16u);
        g_stream_req.cmd = 0u;
        return 16;
    }
    return 0;
}

static int bulk_io(struct usbdevfs_bulktransfer *b) {
    if ((int)b->ep == (int)TG_S2DSP_USB_EP_OUT) return bulk_out(b);
    if ((int)b->ep == (int)TG_S2DSP_USB_EP_IN) return bulk_in(b);
    errno = EINVAL;
    return -1;
}

static int test_ioctl(int fd, unsigned long req, ...) {
    va_list ap;
    va_start(ap, req);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    if (fd != FAKE_USB_FD) return ioctl(fd, req, arg);
    if (req == USBDEVFS_CLAIMINTERFACE) return 0;
    if (req == USBDEVFS_BULK) return bulk_io((struct usbdevfs_bulktransfer *)arg);
    if (req == USBDEVFS_SUBMITURB) {
        assert(g_pend_n < MAX_PEND_URBS);
        g_pending[g_pend_n++] = (struct usbdevfs_urb *)arg;
        return 0;
    }
    if (req == USBDEVFS_REAPURBNDELAY || req == USBDEVFS_REAPURB) {
        if (g_pend_n == 0) {
            errno = EAGAIN;
            return -1;
        }
        struct usbdevfs_urb **slot = (struct usbdevfs_urb **)arg;
        struct usbdevfs_urb *u = g_pending[0];
        memmove(g_pending, g_pending + 1, (size_t)(g_pend_n - 1) * sizeof(g_pending[0]));
        g_pend_n--;
        if ((unsigned char)u->endpoint == (unsigned char)TG_S2DSP_USB_EP_IN)
            complete_in_urb(u);
        *slot = u;
        return 0;
    }
    if (req == USBDEVFS_DISCARDURB) return 0;
    errno = EINVAL;
    return -1;
}

static int test_poll(struct pollfd *fds, nfds_t nfds, int timeout_ms) {
    (void)timeout_ms;
    for (nfds_t i = 0; i < nfds; i++) fds[i].revents = fds[i].events;
    return 1;
}

static int test_usleep(useconds_t us) { g_mono_us += us; return 0; }
static int test_clock_gettime(clockid_t c, struct timespec *ts) {
    if (c == CLOCK_MONOTONIC) {
        ts->tv_sec = (time_t)(g_mono_us / 1000000u);
        ts->tv_nsec = (long)((g_mono_us % 1000000u) * 1000u);
        return 0;
    }
    return clock_gettime(c, ts);
}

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

static void on_alarm(int sig) { (void)sig; _exit(124); }

static void usb_ap(void) {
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

static void build_short_wire_slot(void) {
    memset(g_wire_frame, 0, sizeof g_wire_frame);
    wr_le32(g_wire_frame + 28u, S2_FIQ_WORDS_BYTES);
    memset(g_wire_frame + S2_WIRE_WORDS_TLM, 0x7a, S2_WIRE_TLM_BYTES);
    wr_le32(g_wire_frame + S2_WIRE_WORDS - 4u, 0xcafebabeu);
    g_wire_frame_len = S2_WIRE_WORDS;
}

static void build_full_slot_wire(void) {
    memset(g_wire_frame, 0, sizeof g_wire_frame);
    wr_le32(g_wire_frame + 28u, S2_FIQ_PAYLOAD_BYTES);
    g_wire_frame[64u] = 0x41;
    g_wire_frame[32000u] = 0x52;
    g_wire_frame[40000u] = 0x63;
    memset(g_wire_frame + S2_FIQ_TLM_OFF, 0x9b, S2_WIRE_TLM_BYTES);
    wr_le32(g_wire_frame + S2_FIQ_SLOT_BYTES - 4u, 0xfacec0deu);
    g_wire_frame_len = S2_FIQ_SLOT_BYTES;
}

static int g_cb_slots;
static int g_expect_full_slot;
static int count_cb(const uint8_t slot[S2_FIQ_SLOT_BYTES], void *ctx) {
    (void)ctx;
    g_cb_slots++;
    if (!g_expect_full_slot) {
        assert(slot[S2_FIQ_TLM_OFF] == 0x7a);
        uint32_t tail = (uint32_t)slot[S2_FIQ_SLOT_BYTES - 4u] | ((uint32_t)slot[S2_FIQ_SLOT_BYTES - 3] << 8) |
                        ((uint32_t)slot[S2_FIQ_SLOT_BYTES - 2] << 16) | ((uint32_t)slot[S2_FIQ_SLOT_BYTES - 1] << 24);
        assert(tail == 0xcafebabeu);
    } else {
        assert(slot[64u] == 0x41);
        assert(slot[32000u] == 0x52);
        assert(slot[40000u] == 0x63);
        assert(slot[S2_FIQ_TLM_OFF] == 0x9b);
        uint32_t tail = (uint32_t)slot[S2_FIQ_SLOT_BYTES - 4u] | ((uint32_t)slot[S2_FIQ_SLOT_BYTES - 3] << 8) |
                        ((uint32_t)slot[S2_FIQ_SLOT_BYTES - 2] << 16) | ((uint32_t)slot[S2_FIQ_SLOT_BYTES - 1] << 24);
        assert(tail == 0xfacec0deu);
    }
    return 0;
}

static int abort_cb(const uint8_t slot[S2_FIQ_SLOT_BYTES], void *ctx) {
    (void)slot;
    (void)ctx;
    return -1;
}

static void sim_reset(void) {
    g_pend_n = 0;
    memset(&g_stream_req, 0, sizeof g_stream_req);
    g_stream_live = 0;
    g_wire_off = 0u;
    g_wire_send_len = 0u;
    g_cb_slots = 0;
    g_expect_full_slot = 0;
}

int main(void) {
    signal(SIGALRM, on_alarm);
    alarm(120);
    char root[] = "/tmp/s2_stream_urb_XXXXXX";
    assert(mkdtemp(root) && chdir(root) == 0);
    usb_ap();
    build_short_wire_slot();

    sim_reset();
    uint32_t got = 0u;
    assert(s2_bridge_stream_fiq_cb(0u, 1u, count_cb, NULL, NULL, &got, 5000) == 0);
    assert(got == 1u && g_cb_slots == 1);

    build_full_slot_wire();
    sim_reset();
    g_expect_full_slot = 1;
    got = 0u;
    assert(s2_bridge_stream_fiq_cb(0u, 1u, count_cb, NULL, NULL, &got, 5000) == 0);
    assert(got == 1u && g_cb_slots == 1);

    build_short_wire_slot();
    sim_reset();
    got = 0u;
    assert(s2_bridge_stream_fiq_cb(0u, 2u, abort_cb, NULL, NULL, &got, 5000) < 0);
    assert(got < 2u);

    char cmd[96];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", root);
    assert(chdir("/") == 0 && system(cmd) == 0);
    puts("s2_loader_stream_urb_test: OK");
    return 0;
}