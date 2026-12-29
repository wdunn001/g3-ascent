/*
 * s2_loader_bridge_xfer_test.c — bridge_xfer_ex retry policy, answer/data faults,
 * SHM 4096-byte chunk edges, tune upper bound, sched rejection, and burst_check.
 * Fake USB bulk device; expectations from fpvos_bridge_cmd.h and s2_loader.h.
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
#include <time.h>
#include <unistd.h>

#include <linux/usbdevice_fs.h>

#include "fpvos_bridge_cmd.h"
#include "fpvos_burst.h"
#include "fpvos_l1c_lite.h"
#include "tg_fpvos_contract.h"

#undef TG_PATH_USB_SYSFS
#undef TG_PATH_USB_NODES
#define TG_PATH_USB_SYSFS "sys"
#define TG_PATH_USB_NODES "nodes"

#include "tg_contract.h"

#define PROP_VALUE_MAX 92
static int __system_property_set(const char *k, const char *v) { (void)k; (void)v; return -1; }
static int __system_property_get(const char *k, char *v) { (void)k; v[0] = 0; return 0; }

enum { FAKE_USB_FD = 151 };
static struct { uint32_t magic, cmd, a0, a1; } g_req;
static int g_have_req;
static size_t g_wr_off;
static uint8_t g_shm[1u << 20];

static size_t dev_shm_off(uint32_t addr) {
    uint32_t rel = addr;
    if (rel >= 0x61000000u) rel -= 0x61000000u;
    return (size_t)(rel & ((uint32_t)(sizeof g_shm) - 1u));
}
static uint32_t g_tune_words[11];
static uint32_t g_post_cmd, g_post_a0, g_post_len, g_post_off;
static int g_bulk_out_fail_once;
static int g_wrshm_short_once;
static unsigned g_wrshm_short_n;
static int g_rsp_status;
static int g_sched_status;
static int g_rsp_len_override;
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
    return mode ? real_open(path, flags, mode) : real_open(path, flags);
}

static int test_close(int fd) { return fd == FAKE_USB_FD ? 0 : close(fd); }

static uint32_t rsp_len(void) {
    if (g_rsp_len_override >= 0) return (uint32_t)g_rsp_len_override;
    if (g_req.cmd == FPVS_CMD_TUNE_5G) return (uint32_t)sizeof g_tune_words;
    if (g_req.cmd == FPVS_CMD_DSP_CTL) return 64u;
    if (g_req.cmd == FPVS_CMD_L1C_STAT) return 128u;
    if (g_req.cmd == FPVS_CMD_TX_INFO) return 44u;
    if (g_req.cmd == FPVS_CMD_SCHED_CTL) return 80u;
    if (g_req.cmd == FPVS_CMD_RDSHM) return g_req.a1;
    if (g_req.cmd == FPVS_CMD_WRSHM) return 0u;
    return g_req.a1;
}

static int bulk_out(struct usbdevfs_bulktransfer *b) {
    if (g_bulk_out_fail_once) {
        g_bulk_out_fail_once = 0;
        errno = EIO;
        return -1;
    }
    const uint8_t *p = (const uint8_t *)b->data;
    if (b->len == 16u && !g_have_req) {
        memcpy(&g_req, p, 16u);
        g_have_req = 1;
        g_wr_off = 0u;
        return 16;
    }
    if (g_have_req && g_req.cmd == FPVS_CMD_WRSHM && b->len > 0u) {
        if (g_wrshm_short_once) {
            g_wrshm_short_once = 0;
            const unsigned n = g_wrshm_short_n ? g_wrshm_short_n : 2u;
            const unsigned took = n < b->len ? n : b->len;
            const size_t off = dev_shm_off(g_req.a0) + g_wr_off;
            if (off + took <= sizeof g_shm) memcpy(g_shm + off, p, took);
            g_wr_off += took;
            return (int)took;
        }
        const size_t off = dev_shm_off(g_req.a0) + g_wr_off;
        if (off + b->len <= sizeof g_shm) memcpy(g_shm + off, p, b->len);
        g_wr_off += b->len;
        return (int)b->len;
    }
    return (int)b->len;
}

static int bulk_in(struct usbdevfs_bulktransfer *b) {
    if (!g_have_req && g_post_len > 0u) {
        const size_t rem = g_post_len - g_post_off;
        const size_t n = b->len < rem ? b->len : rem;
        uint8_t *o = (uint8_t *)b->data;
        if (g_post_cmd == FPVS_CMD_RDSHM) {
            const size_t off = dev_shm_off(g_post_a0) + g_post_off;
            if (off + n <= sizeof g_shm) memcpy(o, g_shm + off, n);
        }
        else if (g_post_cmd == FPVS_CMD_TUNE_5G) memcpy(o, (const uint8_t *)g_tune_words + g_post_off, n);
        else memset(o, 0, n);
        g_post_off += n;
        if (g_post_off >= g_post_len) g_post_len = 0u;
        return (int)n;
    }
    if (!g_have_req) {
        g_mono_us += (uint64_t)b->timeout * 1000u;
        errno = ETIMEDOUT;
        return -1;
    }
    if (b->len >= 16u) {
        struct { uint32_t magic, cmd, status, len; } rsp;
        rsp.magic = FPVS_MAGIC;
        rsp.cmd = g_req.cmd;
        rsp.status = (uint32_t)(g_req.cmd == FPVS_CMD_SCHED_CTL ? g_sched_status : g_rsp_status);
        rsp.len = rsp_len();
        memcpy(b->data, &rsp, 16u);
        if (g_req.cmd != FPVS_CMD_WRSHM) {
            g_post_cmd = g_req.cmd;
            g_post_a0 = g_req.a0;
            g_post_len = rsp.len;
            g_post_off = 0u;
        }
        g_have_req = 0;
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
    errno = EINVAL;
    return -1;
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
#define usleep test_usleep
#define clock_gettime test_clock_gettime
#undef _DEFAULT_SOURCE
#include "../service/s2_loader.c"
#undef open
#undef close
#undef ioctl
#undef usleep
#undef clock_gettime
#undef __ANDROID__

#include "s2_loader.h"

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

static void sim_zero(void) {
    g_have_req = 0;
    g_post_len = 0u;
    g_wr_off = 0u;
    g_rsp_status = 0;
    g_sched_status = 0;
    g_bulk_out_fail_once = 0;
    g_wrshm_short_once = 0;
    g_wrshm_short_n = 0;
    g_bridge_stale_ms = 0;
    g_rsp_len_override = -1;
    g_mono_us = 0u;
    memset(g_shm, 0, sizeof g_shm);
    memset(g_tune_words, 0, sizeof g_tune_words);
}

static void test_tune_upper_inclusive(void) {
    sim_zero();
    usb_ap();
    g_tune_words[0] = 2783u;
    assert(s2_bridge_tune_5g(5969u, 0u, NULL, 500) == 0);
    assert(s2_bridge_tune_5g(5970u, 0u, NULL, 100) < 0);
}

static void test_shm_4096_chunk(void) {
    sim_zero();
    usb_ap();
    uint8_t pay[4096];
    for (size_t i = 0; i < sizeof pay; i++) pay[i] = (uint8_t)(i & 0xffu);
    const uint32_t base = 0x61010000u;
    assert(s2_bridge_write_shm(base, pay, sizeof pay, 400) == 0);
    uint8_t got[4096];
    assert(s2_bridge_read_shm(base, got, sizeof got, 400) == 0);
    assert(memcmp(got, pay, sizeof pay) == 0);
}

static void test_wrshm_partial_payload_resumes(void) {
    sim_zero();
    usb_ap();
    g_wrshm_short_once = 1;
    g_wrshm_short_n = 4u;
    uint8_t pay[32];
    memset(pay, 0x7e, sizeof pay);
    assert(s2_bridge_write_shm(0x61030000u, pay, sizeof pay, 400) == 0);
    uint8_t got[32];
    memset(got, 0, sizeof got);
    assert(s2_bridge_read_shm(0x61030000u, got, sizeof got, 400) == 0);
    assert(memcmp(got, pay, sizeof pay) == 0);
}

static void test_unsent_retry_then_ok(void) {
    sim_zero();
    usb_ap();
    g_bulk_out_fail_once = 1;
    uint8_t pay[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    assert(s2_bridge_write_shm(0x61020000u, pay, sizeof pay, 800) == 0);
}

static void test_sched_rejected(void) {
    sim_zero();
    usb_ap();
    g_sched_status = 0xdeadbeefu;
    s2_sched_tlm tlm;
    assert(s2_bridge_sched_stop(&tlm, 400) < 0);
}

static void test_burst_check_ok(void) {
    sim_zero();
    usb_ap();
    static uint8_t boot[32], image[128];
    static uint32_t cells[FPVOS_BURST_CELLS_ALL], thin[FPVOS_BURST_THIN_ALL];
    memset(boot, 0, sizeof boot);
    memset(cells, 0, sizeof cells);
    memset(thin, 0, sizeof thin);
    memset(image, 0xaa, sizeof image);
    assert(s2_bridge_burst_image(boot, sizeof boot, image, sizeof image, cells, thin) == 0);
    assert(s2_bridge_burst_check() == 0);
}

static void test_dsp_status_short_answer(void) {
    sim_zero();
    usb_ap();
    uint32_t w[16];
    g_rsp_len_override = 60;
    assert(s2_bridge_dsp_status(w, 200) < 0);
    g_rsp_len_override = 64;
    assert(s2_bridge_dsp_status(w, 200) == 0);
}

int main(void) {
    signal(SIGALRM, on_alarm);
    alarm(120);
    char root[] = "/tmp/s2_bridge_xfer_XXXXXX";
    assert(mkdtemp(root) && chdir(root) == 0);
    test_tune_upper_inclusive();
    test_shm_4096_chunk();
    test_wrshm_partial_payload_resumes();
    test_unsent_retry_then_ok();
    test_sched_rejected();
    test_burst_check_ok();
    test_dsp_status_short_answer();
    char cmd[96];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", root);
    assert(chdir("/") == 0 && system(cmd) == 0);
    puts("s2_loader_bridge_xfer_test: OK");
    return 0;
}