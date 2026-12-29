/*
 * s2_loader_bridge_pay_test.c — Bridge command payloads over a fake USB bulk device
 * (RFC splice, scheduler ops, TX power query, burst sym0 patching). Builds
 * service/s2_loader.c with -D__ANDROID__ and the same hooks as s2_loader_host_test.c.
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
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <signal.h>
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

enum { FAKE_USB_FD = 160 };
static struct { uint32_t magic, cmd, a0, a1; } g_req;
static int g_have_req;
static size_t g_wr_off;
static uint8_t g_shm[1u << 20];

static size_t dev_shm_off(uint32_t addr) {
    uint32_t rel = addr;
    if (rel >= 0x61000000u) rel -= 0x61000000u;
    return (size_t)(rel & ((uint32_t)(sizeof g_shm) - 1u));
}
static uint32_t g_post_cmd, g_post_a0, g_post_len, g_post_off;
static int g_rfc_status_word;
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

static uint32_t pay_len(void) {
    if (g_req.cmd == FPVS_CMD_RFC_SPLICE) return 24u;
    if (g_req.cmd == FPVS_CMD_SCHED_CTL) return 80u;
    if (g_req.cmd == FPVS_CMD_TX_PWR) return (uint32_t)sizeof(struct fpvos_l1c_tx_tlm);
    if (g_req.cmd == FPVS_CMD_DSP_CTL) return 64u;
    if (g_req.cmd == FPVS_CMD_RDSHM) return g_req.a1;
    if (g_req.cmd == FPVS_CMD_WRSHM) return 0u;
    return g_req.a1;
}

static int bulk_out(struct usbdevfs_bulktransfer *b) {
    const uint8_t *p = (const uint8_t *)b->data;
    if (b->len == 16u && !g_have_req) {
        memcpy(&g_req, p, 16u);
        g_have_req = 1;
        g_wr_off = 0u;
        return 16;
    }
    if (g_have_req && g_req.cmd == FPVS_CMD_WRSHM && b->len > 0u) {
        const size_t off = dev_shm_off(g_req.a0) + g_wr_off;
        if (off + b->len <= sizeof g_shm) memcpy(g_shm + off, p, b->len);
        g_wr_off += b->len;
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
        else if (g_post_cmd == FPVS_CMD_RFC_SPLICE) {
            uint32_t w[6] = { (uint32_t)g_rfc_status_word, 0, 0, 0, 0, 0 };
            memcpy(o, (const uint8_t *)w + g_post_off, n);
        } else if (g_post_cmd == FPVS_CMD_TX_PWR) {
            struct fpvos_l1c_tx_tlm tlm;
            memset(&tlm, 0, sizeof tlm);
            tlm.magic = FPVOS_L1C_TX_TLM_MAGIC;
            memcpy(o, ((const uint8_t *)&tlm) + g_post_off, n);
        } else memset(o, 0, n);
        g_post_off += n;
        if (g_post_off >= g_post_len) g_post_len = 0u;
        return (int)n;
    }
    if (!g_have_req) {
        errno = EAGAIN;
        return -1;
    }
    if (b->len >= 16u) {
        struct { uint32_t magic, cmd, status, len; } rsp;
        rsp.magic = 0x53565046u;
        rsp.cmd = g_req.cmd;
        rsp.status = 0u;
        rsp.len = pay_len();
        memcpy(b->data, &rsp, 16u);
        g_post_cmd = g_req.cmd;
        g_post_a0 = g_req.a0;
        g_post_len = rsp.len;
        g_post_off = 0u;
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
    memset(g_shm, 0, sizeof g_shm);
    g_rfc_status_word = 1;
}

static void on_alarm(int sig) { (void)sig; _exit(124); }

int main(void) {
    signal(SIGALRM, on_alarm);
    alarm(120);
    char root[] = "/tmp/s2_bridge_pay_XXXXXX";
    assert(mkdtemp(root) && chdir(root) == 0);
    usb_ap();

    sim_zero();
    uint32_t spi[3] = { 0x10000u, 0x10001u, 0x10002u };
    uint32_t desc[6] = { 1u, 2u, 3u, 4u, 5u, 6u };
    s2_rfc_splice_res rr;
    assert(s2_bridge_rfc_splice(0x80000001u, spi, 3u, desc, 6u, &rr, 800) == 0);
    assert(rr.status == 1u);

    g_rfc_status_word = 0;
    assert(s2_bridge_rfc_splice(0u, spi, 3u, desc, 6u, NULL, 800) < 0);

    sim_zero();
    struct fpvos_l1c_tx_tlm tlm;
    assert(s2_bridge_tx_pwr_query(&tlm, 500) == 0);
    assert(tlm.magic == FPVOS_L1C_TX_TLM_MAGIC);

    sim_zero();
    static uint8_t boot[32];
    static uint8_t image[256];
    static uint32_t cells[FPVOS_BURST_CELLS_ALL];
    static uint32_t thin[FPVOS_BURST_THIN_ALL];
    memset(boot, 0, sizeof boot);
    memset(cells, 0, sizeof cells);
    memset(thin, 0, sizeof thin);
    memset(image, 0, sizeof image);
    uint32_t *hdr = (uint32_t *)(image + 0u);
    hdr[0] = 2u;
    hdr[1] = 64u;
    hdr[2] = FPVOS_BURST_AT_SYM0;
    assert(s2_bridge_burst_image(boot, sizeof boot, image, 128u, cells, thin) == 0);
    uint32_t row[4] = { 0x11111111u, 0x22222222u, 0x33333333u, 0x44444444u };
    const uint32_t sym_at = s2_bridge_burst_sym0(row, 4u);
    assert(sym_at == (uint32_t)TG_S2DSP_DSP_BURST_BASE + 32u);

    sim_zero();
    s2_sched_cfg cfg;
    uint32_t cspi[2] = { 1u, 2u };
    uint32_t cdesc[5] = { 1u, 2u, 3u, 4u, 5u };
    memset(&cfg, 0, sizeof cfg);
    cfg.flags = 0u;
    cfg.spi_words = cspi;
    cfg.desc_words = cdesc;
    cfg.spi_cnt = 2u;
    cfg.desc_cnt = 5u;
    cfg.period_q8 = 1000u;
    assert(s2_bridge_sched_config(&cfg, NULL, 500) == 0);

    char cmd[80];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", root);
    assert(chdir("/") == 0 && system(cmd) == 0);
    puts("s2_loader_bridge_pay_test: OK");
    return 0;
}