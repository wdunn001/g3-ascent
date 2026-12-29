/*
 * s2_loader_host_test.c — Host tests for service/s2_loader.c: load-plan bounds, bridge
 * parameter checks, USB bridge transfer (fake device), SHM/DSP image staging validation,
 * FIQ slot wire formats, and scheduler telemetry parsing. Expectations follow public
 * headers/contracts, not local implementation quirks. Compiles the loader with
 * -D__ANDROID__ and sysfs/USB stand-ins.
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
#include "fpvos_tx_pwr.h"
#include "s2_loader.h"
#include "tg_fpvos_contract.h"

#undef TG_PATH_RADIO_RESET
#undef TG_PATH_RADIO_POWER_1
#undef TG_PATH_RADIO_POWER_2
#undef TG_PATH_RADIO_CONSOLE
#undef TG_PATH_USB_SYSFS
#undef TG_PATH_USB_NODES
#define TG_PATH_RADIO_RESET   "reset"
#define TG_PATH_RADIO_POWER_1 "power1"
#define TG_PATH_RADIO_POWER_2 "power2"
#define TG_PATH_RADIO_CONSOLE "console"
#define TG_PATH_USB_SYSFS     "sys"
#define TG_PATH_USB_NODES     "nodes"

#ifndef TG_CONTRACT_H
#define TG_CONTRACT_H
#define TG_PATH_RADIO_FIRMWARE          "fw"
#define TG_PATH_RADIO_FIRMWARE_SET      "fwset"
#define TG_PATH_RADIO_CALIBRATION       "cali"
#endif

#define PROP_VALUE_MAX 92
static int g_prop_set_rc;
static int g_prop_set_calls;
static int g_prop_fail_running;
static int g_usb_node_opens;
static int g_fake_claim_fails;
static int g_ioctl_fail;
static int g_bulk_out_fail;
static int g_bulk_short_left;
static unsigned g_bulk_short_return;
static int g_rsp_status;
static int g_rsp_len_override;
static int g_rsp_bad_magic;
static int g_rsp_bad_cmd;
static int g_rdshm_corrupt;
static uint64_t g_mono_us;
static uint32_t g_rfc_reply_status;
static uint32_t g_l1c_words[32];

static int __system_property_set(const char *k, const char *v) {
    (void)k;
    (void)v;
    g_prop_set_calls++;
    return g_prop_set_rc;
}
static int __system_property_get(const char *k, char *v) {
    (void)k;
    if (g_prop_fail_running) {
        strcpy(v, "running");
        return (int)strlen(v);
    }
    v[0] = 0;
    return 0;
}

struct fpvs_req_sim { uint32_t magic, cmd, a0, a1; };
struct fpvs_rsp_sim { uint32_t magic, cmd, status, len; };

enum { FAKE_USB_FD = 150 };
static struct fpvs_req_sim g_req;
static int g_have_req;
static size_t g_wrshm_got;                       /* bytes of the request's data so far */
static unsigned g_reqs;                          /* requests since sim_reset() */
/* The two parts of the radio's memory that the loader uses, 4 MB from 0x61000000 and 4 MB from 0x73000000. No two addresses
 * share a place (modulo 1 MB, the longest DSP image would lie over its boot loader). */
enum { DEV_PART = 4 << 20 };
static uint8_t g_dev_shm[2 * DEV_PART];
static uint8_t g_tx_mem[102400];                 /* the TX buffer: 25,600 samples (S2_TX_MAX_SAMPLES) */
static uint8_t g_pay[1024];                      /* the data of the last splice or scheduler command */

static size_t dev_shm_off(uint32_t addr) {
    const uint32_t part = (uint32_t)DEV_PART;
    if (addr >= 0x61000000u && addr - 0x61000000u < part) return (size_t)(addr - 0x61000000u);
    assert(addr >= 0x73000000u && addr - 0x73000000u < part); /* nothing else is read or written here */
    return (size_t)part + (size_t)(addr - 0x73000000u);
}
static uint32_t g_tune_words[11];
static uint32_t g_post_cmd;
static uint32_t g_post_a0;
static size_t g_post_len;
static size_t g_post_off;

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
    if (!strncmp(path, TG_PATH_USB_NODES "/", np > 0 ? np : 1)) {
        g_usb_node_opens++;
        return FAKE_USB_FD;
    }
    return mode ? real_open(path, flags, mode) : real_open(path, flags);
}

static int test_close(int fd) {
    if (fd == FAKE_USB_FD) return 0;
    return close(fd);
}

static int handle_bulk_inout(struct usbdevfs_bulktransfer *b);

static int handle_bulk_out(struct usbdevfs_bulktransfer *b) {
    if (g_bulk_out_fail) {
        g_bulk_out_fail = 0;
        errno = EIO;
        return -1;
    }
    const uint8_t *p = (const uint8_t *)b->data;
    if (b->len == (unsigned)sizeof g_req && g_have_req == 0) {
        uint32_t magic;
        memcpy(&magic, p, sizeof magic);
        if (magic != FPVS_MAGIC) return (int)b->len; /* a duplex packet: no request */
        memcpy(&g_req, p, sizeof g_req);
        g_have_req = 1;
        g_reqs++;
        g_wrshm_got = 0u;
        return (int)b->len;
    }
    if (g_have_req && g_req.cmd == FPVS_CMD_WRSHM && b->len > 0u) {
        if (g_bulk_short_left > 0) {
            g_bulk_short_left--;
            const unsigned n = g_bulk_short_return;
            if (n == 0u) return 0;
            const unsigned took = b->len > n ? n : b->len;
            const size_t base = dev_shm_off(g_req.a0);
            const size_t off = base + g_wrshm_got;
            if (off + took <= sizeof g_dev_shm) memcpy(g_dev_shm + off, p, took);
            g_wrshm_got += took;
            return (int)took;
        }
        const size_t base = dev_shm_off(g_req.a0);
        const size_t off = base + g_wrshm_got;
        if (off + b->len <= sizeof g_dev_shm) memcpy(g_dev_shm + off, p, b->len);
        g_wrshm_got += b->len;
        return (int)b->len;
    }
    if (g_have_req) {
        uint8_t *to = g_pay;
        size_t cap = sizeof g_pay, off = g_wrshm_got;
        if (g_req.cmd == FPVS_CMD_TX_STAGE) {
            to = g_tx_mem;
            cap = sizeof g_tx_mem;
            off += g_req.a0;
        } else if (g_req.cmd == FPVS_CMD_TX_STAGE_AT) {
            to = g_dev_shm;
            cap = sizeof g_dev_shm;
            off += dev_shm_off(g_req.a0);
        }
        assert(off + b->len <= cap);
        memcpy(to + off, p, b->len);
        g_wrshm_got += b->len;
    }
    return (int)b->len;
}

static int is_stream(uint32_t cmd) { return cmd == FPVS_CMD_STREAM_FIQ || cmd == FPVS_CMD_STREAM_DUPLEX; }

static uint32_t rsp_payload_len(const struct fpvs_req_sim *req) {
    if (g_rsp_len_override >= 0) return (uint32_t)g_rsp_len_override;
    if (req->cmd == FPVS_CMD_TUNE_5G) return (uint32_t)sizeof g_tune_words;
    if (req->cmd == FPVS_CMD_DSP_CTL) return 64u;
    if (req->cmd == FPVS_CMD_L1C_STAT) return 128u;
    if (req->cmd == FPVS_CMD_TX_INFO) return 44u;
    if (req->cmd == FPVS_CMD_RFC_SPLICE) return 24u;
    if (req->cmd == FPVS_CMD_SCHED_CTL) return 80u;
    if (req->cmd == FPVS_CMD_TX_PWR) return (uint32_t)sizeof(struct fpvos_l1c_tx_tlm);
    if (req->cmd == FPVS_CMD_RDSHM) return req->a1;
    if (req->cmd == FPVS_CMD_WRSHM) return 0u;
    if (req->cmd == FPVS_CMD_TX_STAGE) return 4u;    /* how many samples there are now */
    if (req->cmd == FPVS_CMD_TX_STAGE_AT) return 0u;
    if (is_stream(req->cmd)) return req->a1 == S2_DUPLEX_CONTINUOUS ? req->a1 : req->a1 * S2_FIQ_SLOT_BYTES;
    return req->a1;
}

static int handle_bulk_in(struct usbdevfs_bulktransfer *b) {
    if (g_ioctl_fail) {
        errno = EIO;
        return -1;
    }
    if (!g_have_req && g_post_len > 0u) {
        const size_t rem = g_post_len - g_post_off;
        const size_t n = b->len < rem ? b->len : rem;
        uint8_t *dst = (uint8_t *)b->data;
        if (g_post_cmd == FPVS_CMD_RDSHM) {
            const size_t base = dev_shm_off(g_post_a0) + g_post_off;
            if (base + n <= sizeof g_dev_shm) memcpy(dst, g_dev_shm + base, n);
            if (g_rdshm_corrupt && n > 0u) dst[0] ^= 0xffu;
        } else if (g_post_cmd == FPVS_CMD_TUNE_5G) {
            memcpy(dst, (const uint8_t *)g_tune_words + g_post_off, n);
        } else if (g_post_cmd == FPVS_CMD_RFC_SPLICE) {
            uint32_t w[6] = { g_rfc_reply_status, 0, 0, 0, 0, 0 };
            memcpy(dst, (const uint8_t *)w + g_post_off, n);
        } else if (g_post_cmd == FPVS_CMD_L1C_STAT) {
            memcpy(dst, (const uint8_t *)g_l1c_words + g_post_off, n);
        } else {
            memset(dst, 0, n);
        }
        g_post_off += n;
        if (g_post_off >= g_post_len) g_post_len = 0u;
        return (int)n;
    }
    if (!g_have_req) {
        g_mono_us += (uint64_t)b->timeout * 1000u;
        errno = ETIMEDOUT;
        return -1;
    }
    if (b->len >= (unsigned)sizeof(struct fpvs_rsp_sim)) {
        struct fpvs_rsp_sim rsp;
        const uint32_t pay = rsp_payload_len(&g_req);
        rsp.magic = g_rsp_bad_magic ? 0u : FPVS_MAGIC;
        rsp.cmd = g_rsp_bad_cmd ? g_req.cmd + 1u : g_req.cmd;
        rsp.status = (uint32_t)g_rsp_status;
        rsp.len = pay;
        memcpy(b->data, &rsp, sizeof rsp);
        if (g_req.cmd == FPVS_CMD_WRSHM || is_stream(g_req.cmd)) {
            g_have_req = 0; /* (this device has no asynchronous transfers: a stream ends after its answer) */
        } else {
            g_post_cmd = g_req.cmd;
            g_post_a0 = g_req.a0;
            g_post_len = pay;
            g_post_off = 0u;
            g_have_req = 0;
        }
        return (int)sizeof rsp;
    }
    return 0;
}

static int test_ioctl(int fd, unsigned long req, ...) {
    va_list ap;
    va_start(ap, req);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    if (fd != FAKE_USB_FD) return ioctl(fd, req, arg);
    if (g_ioctl_fail) {
        errno = EIO;
        return -1;
    }
    if (req == USBDEVFS_CLAIMINTERFACE) return g_fake_claim_fails ? -1 : 0;
    if (req == USBDEVFS_BULK) return handle_bulk_inout((struct usbdevfs_bulktransfer *)arg);
    errno = EINVAL;
    return -1;
}

static int handle_bulk_inout(struct usbdevfs_bulktransfer *b) {
    const int ep = (int)b->ep;
    if (ep == (int)TG_S2DSP_USB_EP_OUT) return handle_bulk_out(b);
    if (ep == (int)TG_S2DSP_USB_EP_IN) return handle_bulk_in(b);
    errno = EINVAL;
    return -1;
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

static uint32_t le32_rd(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void test_detect_region(void);

static void wr_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void slot_set_pay_len(uint8_t slot[S2_FIQ_SLOT_BYTES], uint32_t pay) {
    memset(slot, 0, S2_FIQ_SLOT_BYTES);
    wr_le32(slot + 28u, pay);
}

static void usb_sysfs_rm_dev(const char *dev) {
    char path[96];
    static const char *const k[] = { "idVendor", "idProduct", "busnum", "devnum" };
    for (size_t i = 0; i < sizeof k / sizeof *k; i++) {
        snprintf(path, sizeof path, "sys/%s/%s", dev, k[i]);
        (void)remove(path);
    }
    snprintf(path, sizeof path, "sys/%s", dev);
    (void)rmdir(path);
}

static void usb_sysfs_standalone_ap(void) {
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
    g_wrshm_got = 0u;
    g_post_len = 0u;
    g_post_off = 0u;
    g_rsp_status = 0;
    g_rsp_len_override = -1;
    g_rsp_bad_magic = 0;
    g_rsp_bad_cmd = 0;
    g_bulk_out_fail = 0;
    g_bulk_short_left = 0;
    g_ioctl_fail = 0;
    g_fake_claim_fails = 0;
    g_usb_node_opens = 0;
    g_rdshm_corrupt = 0;
    g_bridge_stale_ms = 0;
    g_rfc_reply_status = 0u;
    g_mono_us = 0u;
    memset(g_tune_words, 0, sizeof g_tune_words);
    memset(g_l1c_words, 0, sizeof g_l1c_words);
    memset(g_dev_shm, 0, sizeof g_dev_shm);
    memset(g_tx_mem, 0, sizeof g_tx_mem);
    memset(g_pay, 0, sizeof g_pay);
    memset(&g_req, 0, sizeof g_req);
    g_reqs = 0u;
}

/* The device is there and would answer well: a refused argument is refused before the device is even opened. */
#define REFUSED(call) do { \
    sim_reset(); \
    assert(call); \
    assert(g_usb_node_opens == 0 && g_reqs == 0u); \
} while (0)

static uint32_t pay_word(size_t i) { return le32_rd(g_pay + 4u * i); }

static int reaches_agent(const s2_load_plan *p) {
    g_usb_node_opens = 0;
    g_prop_set_calls = 0;
    g_prop_set_rc = -1;
    assert(s2_radio_load_volatile(p, NULL) < 0);
    assert(g_usb_node_opens == 0);
    return g_prop_set_calls > 0;
}

static void test_load_plan_bounds(void) {
    static const uint8_t img[512];
    const s2_load_plan ok = { .ap = img, .ap_len = sizeof img, .l1c = img, .l1c_len = sizeof img };
    assert(reaches_agent(&ok));

    s2_load_plan bad = ok;
    bad.ap_len = 255u;
    assert(!reaches_agent(&bad));
    bad = ok;
    bad.ap_len = (size_t)TG_S2DSP_AP_STANDALONE_MAX + 1u;
    assert(!reaches_agent(&bad));
    bad = ok;
    bad.ap = NULL;
    assert(!reaches_agent(&bad));
    bad = ok;
    bad.l1c = NULL;
    assert(!reaches_agent(&bad));
    bad = ok;
    bad.l1c_len = 255u;
    assert(!reaches_agent(&bad));
    bad = ok;
    bad.l1c_len = 65537u;
    assert(!reaches_agent(&bad));
    assert(!reaches_agent(NULL));
    bad = ok;
    bad.ap_len = 256u;
    assert(reaches_agent(&bad));
    bad.ap_len = (size_t)TG_S2DSP_AP_STANDALONE_MAX; /* (nothing is read of it: the agent does not stop) */
    assert(reaches_agent(&bad));
    bad = ok;
    bad.l1c_len = 256u;
    assert(reaches_agent(&bad));
    bad.l1c_len = 65536u;
    assert(reaches_agent(&bad));
}

static void test_usb_duplicate_devices(void) {
    usb_sysfs_standalone_ap();
    assert(mkdir("sys/ap2", 0755) == 0 || errno == EEXIST);
    FILE *f = fopen("sys/ap2/idVendor", "w");
    assert(f && fprintf(f, "%04x\n", (unsigned)TG_S2DSP_USB_VID) > 0 && fclose(f) == 0);
    f = fopen("sys/ap2/idProduct", "w");
    assert(f && fprintf(f, "%04x\n", (unsigned)TG_S2DSP_USB_PID) > 0 && fclose(f) == 0);
    f = fopen("sys/ap2/busnum", "w");
    assert(f && fputs("1\n", f) >= 0 && fclose(f) == 0);
    f = fopen("sys/ap2/devnum", "w");
    assert(f && fputs("3\n", f) >= 0 && fclose(f) == 0);
    int ep_in = 0, ep_out = 0;
    g_usb_node_opens = 0;
    assert(bridge_open(&ep_in, &ep_out) < 0);
    assert(g_usb_node_opens == 0);
    assert(remove("sys/ap2/idVendor") == 0);
    assert(remove("sys/ap2/idProduct") == 0);
    assert(remove("sys/ap2/busnum") == 0);
    assert(remove("sys/ap2/devnum") == 0);
    assert(rmdir("sys/ap2") == 0);
}

static void test_bridge_open_errors(void) {
    int ep_in = 0, ep_out = 0;
    usb_sysfs_rm_dev("ap");
    assert(mkdir("sys", 0755) == 0 || errno == EEXIST);
    assert(mkdir("sys/dji", 0755) == 0 || errno == EEXIST);
    FILE *f = fopen("sys/dji/idVendor", "w");
    assert(f && fputs("2ca3\n", f) >= 0 && fclose(f) == 0);
    f = fopen("sys/dji/idProduct", "w");
    assert(f && fputs("1020\n", f) >= 0 && fclose(f) == 0);
    f = fopen("sys/dji/busnum", "w");
    assert(f && fputs("9\n", f) >= 0 && fclose(f) == 0);
    f = fopen("sys/dji/devnum", "w");
    assert(f && fputs("9\n", f) >= 0 && fclose(f) == 0);
    g_usb_node_opens = 0;
    assert(bridge_open(&ep_in, &ep_out) < 0);
    assert(g_usb_node_opens == 0);

    usb_sysfs_standalone_ap();
    g_fake_claim_fails = 1;
    g_usb_node_opens = 0;
    assert(bridge_open(&ep_in, &ep_out) < 0);
    assert(g_usb_node_opens == 1);
    g_fake_claim_fails = 0;
}

static void test_shm_arg_checks(void) {
    static uint8_t buf[4100];
    const uint32_t at = 0x61000000u;
    usb_sysfs_standalone_ap();
    REFUSED(s2_bridge_read_shm(at, NULL, 4u, 100) < 0);
    REFUSED(s2_bridge_read_shm(at, buf, 0u, 100) < 0);
    REFUSED(s2_bridge_read_shm(at, buf, 4097u, 100) < 0);
    REFUSED(s2_bridge_write_shm(at, NULL, 4u, 100) < 0);
    REFUSED(s2_bridge_write_shm(at, buf, 0u, 100) < 0);
    REFUSED(s2_bridge_write_shm(at, buf, 4100u, 100) < 0); /* a multiple of 4: only too long */
    for (size_t odd = 1u; odd < 4u; odd++) REFUSED(s2_bridge_write_shm(at, buf, odd, 100) < 0);

    sim_reset();
    assert(s2_bridge_read_shm(at, buf, 1u, 100) == 0 && g_req.a1 == 1u);
    assert(s2_bridge_read_shm(at, buf, 4096u, 100) == 0 && g_req.a1 == 4096u);
    assert(s2_bridge_write_shm(at, buf, 4u, 100) == 0 && g_req.a1 == 4u);
    assert(s2_bridge_write_shm(at, buf, 4096u, 100) == 0 && g_req.a1 == 4096u);
    assert(g_reqs == 4u);
}

static void test_shm_roundtrip(void) {
    sim_reset();
    usb_sysfs_standalone_ap();
    const uint32_t addr = 0x61001000u;
    uint8_t pay[64];
    for (size_t i = 0; i < sizeof pay; i++) pay[i] = (uint8_t)(i ^ 0xa5u);
    assert(s2_bridge_write_shm(addr, pay, sizeof pay, 200) == 0);
    uint8_t got[64];
    memset(got, 0, sizeof got);
    assert(s2_bridge_read_shm(addr, got, sizeof got, 200) == 0);
    assert(memcmp(got, pay, sizeof pay) == 0);
}

static void test_shm_short_write_resumes(void) {
    sim_reset();
    usb_sysfs_standalone_ap();
    g_bulk_short_left = 1;
    g_bulk_short_return = 4u;
    uint8_t pay[32];
    memset(pay, 0x5a, sizeof pay);
    assert(s2_bridge_write_shm(0x61002000u, pay, sizeof pay, 500) == 0);
    uint8_t got[32];
    memset(got, 0, sizeof got);
    assert(s2_bridge_read_shm(0x61002000u, got, sizeof got, 500) == 0);
    assert(memcmp(got, pay, sizeof pay) == 0);
}

static void test_shm_unsent_retry_ok(void) {
    sim_reset();
    usb_sysfs_standalone_ap();
    g_bulk_out_fail = 1;
    uint8_t pay[8] = { 0 };
    assert(s2_bridge_write_shm(0x61006000u, pay, sizeof pay, 800) == 0);
}

static void test_shm_bad_answer(void) {
    sim_reset();
    usb_sysfs_standalone_ap();
    g_rsp_bad_magic = 1;
    uint8_t got[8];
    assert(s2_bridge_read_shm(0x61003000u, got, 8u, 400) < 0);
}

static void test_tune_5g_bounds(void) {
    usb_sysfs_standalone_ap();
    REFUSED(s2_bridge_tune_5g(0u, 0u, NULL, 100) < 0);
    REFUSED(s2_bridge_tune_5g(5129u, 0u, NULL, 100) < 0);
    REFUSED(s2_bridge_tune_5g(5970u, 0u, NULL, 100) < 0);
    REFUSED(s2_bridge_tune_5g(UINT32_MAX, 0u, NULL, 100) < 0);
    sim_reset();
    memset(g_tune_words, 0, sizeof g_tune_words);
    g_tune_words[0] = 5130u - 3186u;
    s2_rx_stats st;
    assert(s2_bridge_tune_5g(5130u, 5u, &st, 500) == 0);
    assert(g_req.cmd == FPVS_CMD_TUNE_5G);
    assert(g_req.a0 == 5130u - 3186u);
    assert(g_req.a1 == 5u);
    assert(st.cur_nf == 5130u - 3186u);
    g_rsp_status = 1;
    assert(s2_bridge_tune_5g(5800u, 0u, NULL, 500) < 0);
}

static void test_dsp_image_bounds(void) {
    /* as long as the longest that is refused: without the check it would go to the device */
    static uint8_t boot[0x1001], image[TG_S2DSP_DSP_MAPS_BASE - TG_S2DSP_DSP_IMAGE_BASE + 1];
    const size_t img_max = sizeof image - 1u;
    for (size_t i = 0; i < sizeof boot; i++) boot[i] = (uint8_t)(i * 7u + 1u);
    for (size_t i = 0; i < sizeof image; i++) image[i] = (uint8_t)(i * 5u + (i >> 8));
    usb_sysfs_standalone_ap();
    REFUSED(s2_bridge_dsp_image(NULL, 16u, image, 16u) < 0);
    REFUSED(s2_bridge_dsp_image(boot, 16u, NULL, 16u) < 0);
    REFUSED(s2_bridge_dsp_image(boot, 0u, image, 16u) < 0);
    REFUSED(s2_bridge_dsp_image(boot, 0x1001u, image, 16u) < 0);
    REFUSED(s2_bridge_dsp_image(boot, 16u, image, 0u) < 0);
    REFUSED(s2_bridge_dsp_image(boot, 16u, image, img_max + 1u) < 0);

    sim_reset();
    assert(s2_bridge_dsp_image(boot, 1u, image, 1u) == 0);
    sim_reset();
    assert(s2_bridge_dsp_image(boot, 0x1000u, image, img_max) == 0);
    assert(memcmp(g_dev_shm + dev_shm_off((uint32_t)TG_S2DSP_DSP_IMAGE_BOOT_BASE), boot, 0x1000u) == 0);
    assert(memcmp(g_dev_shm + dev_shm_off((uint32_t)TG_S2DSP_DSP_IMAGE_BASE), image, img_max) == 0);
    assert(g_req.cmd == FPVS_CMD_DSP_CTL && g_req.a0 == 0u && g_req.a1 == (uint32_t)TG_S2DSP_DSP_IMAGE_BOOT_BASE);
}

static void test_burst_image_bounds(void) {
    static uint8_t boot[0x801], image[TG_S2DSP_DSP_BURST_CELLS_BASE - TG_S2DSP_DSP_BURST_BASE + 1];
    static uint32_t cells[FPVOS_BURST_CELLS_ALL], thin[FPVOS_BURST_THIN_ALL];
    const size_t img_max = sizeof image - 1u;
    memset(image, 0x5a, sizeof image);
    for (size_t i = 0; i < FPVOS_BURST_CELLS_ALL; i++) cells[i] = 0x10000000u + (uint32_t)i;
    for (size_t i = 0; i < FPVOS_BURST_THIN_ALL; i++) thin[i] = 0x20000000u + (uint32_t)i;
    usb_sysfs_standalone_ap();
    /* no image yet: nothing to check or to change */
    REFUSED(s2_bridge_burst_check() < 0);
    REFUSED(s2_bridge_burst_sym0(cells, 4u) == 0u);

    REFUSED(s2_bridge_burst_image(NULL, 16u, image, 16u, cells, thin) < 0);
    REFUSED(s2_bridge_burst_image(boot, 16u, NULL, 16u, cells, thin) < 0);
    REFUSED(s2_bridge_burst_image(boot, 16u, image, 16u, NULL, thin) < 0);
    REFUSED(s2_bridge_burst_image(boot, 16u, image, 16u, cells, NULL) < 0);
    REFUSED(s2_bridge_burst_image(boot, 0u, image, 16u, cells, thin) < 0);
    REFUSED(s2_bridge_burst_image(boot, 0x801u, image, 16u, cells, thin) < 0);
    REFUSED(s2_bridge_burst_image(boot, 16u, image, 0u, cells, thin) < 0);
    REFUSED(s2_bridge_burst_image(boot, 16u, image, img_max + 1u, cells, thin) < 0);

    sim_reset();
    assert(s2_bridge_burst_image(boot, 0x800u, image, img_max, cells, thin) == 0);
    assert(g_req.cmd == FPVS_CMD_DSP_CTL && g_req.a0 == 0u && g_req.a1 == (uint32_t)TG_S2DSP_DSP_BURST_BOOT_BASE);
    assert(s2_bridge_burst_check() == 0);
    /* the last byte of each of its three parts */
    const size_t last[3] = {
        dev_shm_off((uint32_t)TG_S2DSP_DSP_BURST_BASE) + img_max - 1u,
        dev_shm_off((uint32_t)TG_S2DSP_DSP_BURST_CELLS_BASE) + sizeof cells - 1u,
        dev_shm_off((uint32_t)TG_S2DSP_DSP_BURST_THIN_BASE) + sizeof thin - 1u,
    };
    for (size_t i = 0; i < 3u; i++) {
        g_dev_shm[last[i]] ^= 1u;
        assert(s2_bridge_burst_check() == 1);
        g_dev_shm[last[i]] ^= 1u;
    }
    assert(s2_bridge_burst_check() == 0);
}

static void test_dsp_maps_words(void) {
    static uint32_t maps[FPVOS_MAPS_WORDS + 1];
    for (size_t i = 0; i < FPVOS_MAPS_WORDS; i++) maps[i] = 0x30000000u + (uint32_t)i;
    usb_sysfs_standalone_ap();
    REFUSED(s2_bridge_dsp_maps(NULL, FPVOS_MAPS_WORDS) == 0u);
    REFUSED(s2_bridge_dsp_maps(maps, 0u) == 0u);
    REFUSED(s2_bridge_dsp_maps(maps, FPVOS_MAPS_WORDS - 1u) == 0u);
    REFUSED(s2_bridge_dsp_maps(maps, FPVOS_MAPS_WORDS + 1u) == 0u);
    sim_reset();
    const uint32_t at = s2_bridge_dsp_maps(maps, FPVOS_MAPS_WORDS);
    assert(at == (uint32_t)TG_S2DSP_DSP_MAPS_BASE);
    const size_t first = 4u * FPVOS_MAPS_FIRST;
    assert(memcmp(g_dev_shm + dev_shm_off((uint32_t)TG_S2DSP_DSP_MAPS_BASE), maps, first) == 0);
    assert(memcmp(g_dev_shm + dev_shm_off((uint32_t)TG_S2DSP_DSP_MAPS2_BASE), maps + FPVOS_MAPS_FIRST, 4u * FPVOS_MAPS_WORDS - first) == 0);
}

static void test_sched_and_rfc_arg_checks(void) {
    uint32_t spi[65], desc[33], txdfe[2][36];
    for (uint32_t i = 0; i < 65u; i++) spi[i] = 0x100u + i;
    for (uint32_t i = 0; i < 33u; i++) desc[i] = 0x200u + i;
    for (uint32_t i = 0; i < 72u; i++) txdfe[i / 36u][i % 36u] = 0x300u + i;
    usb_sysfs_standalone_ap();

    s2_sched_cfg ok;
    memset(&ok, 0, sizeof ok);
    ok.period_q8 = 11u;
    ok.lat_total = 12u;
    ok.burst_ticks = 13u;
    ok.spi_words = spi;
    ok.desc_words = desc;
    ok.spi_cnt = 2u;
    ok.desc_cnt = 5u;
    ok.slot_addr[0] = S2_TX_SLOT0;
    ok.slot_addr[1] = S2_TX_SLOT1;
    ok.slot_nsamp[0] = 1024u;
    ok.slot_nsamp[1] = 2048u;
    ok.txdfe[0] = txdfe[0];
    ok.txdfe[1] = txdfe[1];
    s2_sched_cfg cfg = ok;
    REFUSED(s2_bridge_sched_config(NULL, NULL, 100) < 0);
    cfg.spi_words = NULL;
    REFUSED(s2_bridge_sched_config(&cfg, NULL, 100) < 0);
    cfg = ok;
    cfg.desc_words = NULL;
    REFUSED(s2_bridge_sched_config(&cfg, NULL, 100) < 0);
    cfg = ok;
    cfg.spi_cnt = 1u;
    REFUSED(s2_bridge_sched_config(&cfg, NULL, 100) < 0);
    cfg.spi_cnt = 65u;
    REFUSED(s2_bridge_sched_config(&cfg, NULL, 100) < 0);
    cfg = ok;
    cfg.desc_cnt = 4u;
    REFUSED(s2_bridge_sched_config(&cfg, NULL, 100) < 0);
    cfg.desc_cnt = 33u;
    REFUSED(s2_bridge_sched_config(&cfg, NULL, 100) < 0);
    for (int k = 0; k < 2; k++) { /* live, without one slot's descriptor */
        cfg = ok;
        cfg.flags = S2_SCHED_F_LIVE;
        cfg.txdfe[k] = NULL;
        REFUSED(s2_bridge_sched_config(&cfg, NULL, 100) < 0);
    }

    /* The words as sched_config() in dsp/m7/ap_fpvos.c takes them: 10, the SPI words, the descriptor, live 2 x 36 more */
    for (int most = 0; most < 2; most++) {
        const uint32_t ns = most ? 64u : 2u, nd = most ? 32u : 5u;
        sim_reset();
        cfg = ok;
        cfg.spi_cnt = ns;
        cfg.desc_cnt = nd;
        cfg.flags = most ? S2_SCHED_F_LIVE : 0u;
        assert(s2_bridge_sched_config(&cfg, NULL, 100) == 0 && g_reqs == 1u);
        assert(g_req.cmd == FPVS_CMD_SCHED_CTL && g_req.a0 == FPVS_SCHED_OP_CONFIG);
        assert(g_req.a1 == 4u * (10u + ns + nd + (most ? 72u : 0u)) && g_wrshm_got == g_req.a1);
        const uint32_t head[10] = { cfg.flags, 11u, 12u, 13u, ns, nd, S2_TX_SLOT0, S2_TX_SLOT1, 1024u, 2048u };
        for (size_t i = 0; i < 10u; i++) assert(pay_word(i) == head[i]);
        assert(pay_word(10u) == 0x100u && pay_word(10u + ns - 1u) == 0x100u + ns - 1u);
        assert(pay_word(10u + ns) == 0x200u && pay_word(10u + ns + nd - 1u) == 0x200u + nd - 1u);
        for (uint32_t i = 0; most && i < 72u; i++) assert(pay_word(10u + ns + nd + i) == 0x300u + i);
    }

#define SPLICE_REFUSED(spi_at, ns, desc_at, nd) do { \
    sim_reset(); \
    g_rfc_reply_status = 1u; /* it would be taken for done */ \
    assert(s2_bridge_rfc_splice(0u, spi_at, ns, desc_at, nd, NULL, 100) < 0); \
    assert(g_usb_node_opens == 0 && g_reqs == 0u); \
} while (0)
    SPLICE_REFUSED(NULL, 2u, desc, 5u);
    SPLICE_REFUSED(spi, 2u, NULL, 5u);
    SPLICE_REFUSED(spi, 0u, desc, 5u);
    SPLICE_REFUSED(spi, 1u, desc, 5u);
    SPLICE_REFUSED(spi, 65u, desc, 5u);
    SPLICE_REFUSED(spi, 2u, desc, 4u);
    SPLICE_REFUSED(spi, 2u, desc, 33u);
#undef SPLICE_REFUSED

    s2_rfc_splice_res out;
    for (int most = 0; most < 2; most++) {
        const uint32_t ns = most ? 64u : 2u, nd = most ? 32u : 5u;
        sim_reset();
        g_rfc_reply_status = 1u;
        memset(&out, 0, sizeof out);
        assert(s2_bridge_rfc_txdfe_splice(0x80000011u, spi, ns, desc, nd, most ? txdfe[0] : NULL, &out, 500) == 0);
        assert(g_reqs == 1u && g_req.cmd == FPVS_CMD_RFC_SPLICE);
        assert(g_req.a0 == (ns | (nd << 16) | (most ? 1u << 30 : 0u)));
        assert(g_req.a1 == 0x80000011u);
        assert(g_wrshm_got == 4u * (ns + nd + (most ? 36u : 0u)));
        assert(pay_word(0u) == 0x100u && pay_word(ns - 1u) == 0x100u + ns - 1u);
        assert(pay_word(ns) == 0x200u && pay_word(ns + nd - 1u) == 0x200u + nd - 1u);
        for (uint32_t i = 0; most && i < 36u; i++) assert(pay_word(ns + nd + i) == 0x300u + i);
        assert(out.status == 1u);
    }
    sim_reset(); /* answered, but not done */
    assert(s2_bridge_rfc_splice(0u, spi, 2u, desc, 5u, &out, 500) < 0 && g_reqs == 1u);
}

static void test_tx_stage_bounds(void) {
    _Static_assert(S2_TX_MAX_SAMPLES == 25600u, "1.6667 ms at 15.36 MS/s");
    static uint8_t iq[4 * (25600 + 1)];
    const size_t all = 4u * 25600u;
    for (size_t i = 0; i < sizeof iq; i++) iq[i] = (uint8_t)(i * 3u + (i >> 9) + 1u);
    usb_sysfs_standalone_ap();
    REFUSED(s2_bridge_tx_stage(NULL, 1u, 100) < 0);
    REFUSED(s2_bridge_tx_stage(iq, 0u, 100) < 0);
    REFUSED(s2_bridge_tx_stage(iq, 25601u, 100) < 0);
    REFUSED(s2_bridge_tx_stage(iq, SIZE_MAX / 4u + 2u, 100) < 0); /* 4 bytes, if it wrapped round */
    sim_reset();
    assert(s2_bridge_tx_stage(iq, 1u, 100) == 0);
    assert(g_reqs == 1u && g_req.cmd == FPVS_CMD_TX_STAGE && g_req.a0 == 0u && g_req.a1 == 4u);
    sim_reset();
    assert(s2_bridge_tx_stage(iq, 25600u, 100) == 0);
    assert(g_reqs == 25u && g_req.a0 == 24u * 4096u && g_req.a1 == 4096u);
    assert(memcmp(g_tx_mem, iq, all) == 0);

    REFUSED(s2_bridge_tx_stage_at(S2_TX_SLOT0, NULL, 4u, 100) < 0);
    REFUSED(s2_bridge_tx_stage_at(S2_TX_SLOT0, iq, 0u, 100) < 0);
    for (uint32_t odd = 1u; odd < 4u; odd++) {
        REFUSED(s2_bridge_tx_stage_at(S2_TX_SLOT0 + odd, iq, 4u, 100) < 0);
        REFUSED(s2_bridge_tx_stage_at(S2_TX_SLOT0, iq, odd, 100) < 0);
    }
    sim_reset();
    assert(s2_bridge_tx_stage_at(S2_TX_SLOT1, iq, 4u, 100) == 0);
    assert(g_reqs == 1u && g_req.cmd == FPVS_CMD_TX_STAGE_AT && g_req.a0 == S2_TX_SLOT1 && g_req.a1 == 4u);
    sim_reset(); /* a whole slot: six chunks of S2_DUPLEX_MAX_CHUNK and a rest */
    assert(s2_bridge_tx_stage_at(S2_TX_SLOT1, iq, all, 100) == 0);
    assert(g_reqs == 7u && g_req.a0 == S2_TX_SLOT1 + 6u * 16384u && g_req.a1 == all - 6u * 16384u);
    assert(memcmp(g_dev_shm + dev_shm_off(S2_TX_SLOT1), iq, all) == 0);
}

static int test_slot_cb(const uint8_t slot[S2_FIQ_SLOT_BYTES], void *ctx) {
    (void)slot;
    (void)ctx;
    return 0;
}

static int test_pull_cb(void *ctx, s2_duplex_pkt *pkt) {
    (void)ctx;
    (void)pkt;
    return 0;
}

static void test_stream_arg_checks(void) {
    static uint8_t buf[S2_FIQ_SLOT_BYTES];
    usb_sysfs_standalone_ap();
    REFUSED(s2_bridge_stream_fiq_cb(0u, 1u, NULL, NULL, NULL, NULL, 100) < 0);
    REFUSED(s2_bridge_stream_fiq_cb(0u, 0u, test_slot_cb, NULL, NULL, NULL, 100) < 0);
    REFUSED(s2_bridge_stream_fiq_cb(0u, S2_FIQ_MAX_FRAMES + 1u, test_slot_cb, NULL, NULL, NULL, 100) < 0);
    REFUSED(s2_bridge_stream_fiq_cb(0u, S2_DUPLEX_CONTINUOUS, test_slot_cb, NULL, NULL, NULL, 100) < 0);
    REFUSED(s2_bridge_stream_fiq(0u, 1u, NULL, sizeof buf, NULL, 100) < 0);
    REFUSED(s2_bridge_stream_fiq(0u, 0u, buf, sizeof buf, NULL, 100) < 0);
    REFUSED(s2_bridge_stream_fiq(0u, 1u, buf, sizeof buf - 1u, NULL, 100) < 0);
    REFUSED(s2_bridge_stream_fiq(0u, 2u, buf, sizeof buf, NULL, 100) < 0);
    REFUSED(s2_bridge_stream_duplex(0u, 1u, NULL, NULL, test_pull_cb, NULL, NULL, NULL, 100) < 0);
    REFUSED(s2_bridge_stream_duplex(0u, 1u, test_slot_cb, NULL, NULL, NULL, NULL, NULL, 100) < 0);
    REFUSED(s2_bridge_stream_duplex(0u, 0u, test_slot_cb, NULL, test_pull_cb, NULL, NULL, NULL, 100) < 0);
    REFUSED(s2_bridge_stream_duplex(0u, S2_DUPLEX_MAX_FRAMES + 1u,
                                    test_slot_cb, NULL, test_pull_cb, NULL, NULL, NULL, 100) < 0);
    REFUSED(s2_bridge_stream_duplex(0u, S2_DUPLEX_CONTINUOUS - 1u,
                                    test_slot_cb, NULL, test_pull_cb, NULL, NULL, NULL, 100) < 0);

    /* What is allowed goes to the device. It has no asynchronous transfers, so the stream fails after its answer;
     * s2_loader_stream_urb_test.c has whole ones. */
    static const uint32_t k_fiq[] = { 1u, S2_FIQ_MAX_FRAMES }, k_duplex[] = { 1u, S2_DUPLEX_MAX_FRAMES, S2_DUPLEX_CONTINUOUS };
    for (size_t i = 0; i < sizeof k_fiq / sizeof k_fiq[0]; i++) {
        sim_reset();
        assert(s2_bridge_stream_fiq_cb(3u, k_fiq[i], test_slot_cb, NULL, NULL, NULL, 100) < 0);
        assert(g_reqs == 1u && g_req.cmd == FPVS_CMD_STREAM_FIQ && g_req.a0 == 3u && g_req.a1 == k_fiq[i]);
    }
    sim_reset();
    assert(s2_bridge_stream_fiq(0u, 1u, buf, sizeof buf, NULL, 100) < 0 && g_reqs == 1u);
    for (size_t i = 0; i < sizeof k_duplex / sizeof k_duplex[0]; i++) {
        sim_reset();
        assert(s2_bridge_stream_duplex(3u, k_duplex[i], test_slot_cb, NULL, test_pull_cb, NULL, NULL, NULL, 100) < 0);
        assert(g_reqs == 1u && g_req.cmd == FPVS_CMD_STREAM_DUPLEX && g_req.a0 == 3u && g_req.a1 == k_duplex[i]);
    }
}

static void test_slot_wire_and_sched_tlm(void) {
    _Static_assert(S2_FIQ_WORDS_OFF + 16u <= S2_WIRE_WORDS_TLM, "words tlm fits short slot");
    _Static_assert(S2_WIRE_WORDS_TLM + S2_WIRE_TLM_BYTES + 4u <= S2_WIRE_WORDS, "tail fits short slot");

    uint8_t src[S2_FIQ_SLOT_BYTES], dst[S2_FIQ_SLOT_BYTES];
    slot_set_pay_len(src, S2_FIQ_PAYLOAD_BYTES);
    src[0] = 0xaa;
    wr_le32(src + (S2_FIQ_SLOT_BYTES - 4u), 0x12345678u);
    s2_fiq_slot_copy(dst, src);
    assert(dst[0] == 0xaa);
    assert(memcmp(dst + 64u, src + 64u, 64u) == 0);

    slot_set_pay_len(src, S2_FIQ_WORDS_BYTES);
    memset(src + S2_WIRE_WORDS_TLM, 0x11, S2_WIRE_TLM_BYTES);
    wr_le32(src + S2_WIRE_WORDS - 4u, 0xaabbccddu);
    memset(src + S2_FIQ_TLM_OFF, 0xee, S2_WIRE_TLM_BYTES);
    wr_le32(src + S2_FIQ_SLOT_BYTES - 4u, 0x11223344u);
    s2_fiq_slot_copy(dst, src);
    assert(dst[S2_FIQ_TLM_OFF] == 0xee);
    assert(le32_rd(dst + S2_FIQ_SLOT_BYTES - 4u) == 0x11223344u);

    slot_set_pay_len(src, FPVOS_BURST_BYTES);
    memset(src + FPVOS_BURST_SLOT_TLM, 0x22, S2_WIRE_TLM_BYTES);
    wr_le32(src + FPVOS_BURST_SLOT - 4u, 0xdeadbeefu);
    memset(src + S2_FIQ_TLM_OFF, 0xee, S2_WIRE_TLM_BYTES);
    wr_le32(src + S2_FIQ_SLOT_BYTES - 4u, 0x55667788u);
    s2_fiq_slot_copy(dst, src);
    assert(dst[S2_FIQ_TLM_OFF] == 0xee);
    assert(le32_rd(dst + S2_FIQ_SLOT_BYTES - 4u) == 0x55667788u);

    slot_set_pay_len(src, S2_FIQ_DDC_BYTES);
    memset(src + S2_FIQ_TLM_OFF, 0x33, S2_WIRE_TLM_BYTES);
    s2_fiq_slot_copy(dst, src);
    assert(dst[S2_FIQ_TLM_OFF] == 0x33);

    slot_set_pay_len(src, S2_FIQ_SEEK_BYTES);
    memset(src + S2_WIRE_WORDS_TLM, 0x44, S2_WIRE_TLM_BYTES);
    wr_le32(src + S2_WIRE_WORDS - 4u, 0x5e000001u);
    memset(src + S2_FIQ_TLM_OFF, 0x66, S2_WIRE_TLM_BYTES);
    s2_fiq_slot_copy(dst, src);
    assert(dst[S2_FIQ_TLM_OFF] == 0x66);

    slot_set_pay_len(src, S2_FIQ_BINS_BYTES);
    memset(src + S2_FIQ_TLM_OFF, 0x55, S2_WIRE_TLM_BYTES);
    s2_fiq_slot_copy(dst, src);
    assert(dst[S2_FIQ_TLM_OFF] == 0x55);

    uint32_t tlm[16];
    for (unsigned i = 0; i < 16u; i++) tlm[i] = 0x10000u + i;
    tlm[14] = 0x31535854u;
    tlm[15] = (3u << 4) | (0x2a3u << 8) | (0x155u << 22);
    memcpy(src + S2_FIQ_TLM_OFF, tlm, sizeof tlm);
    s2_sched_tlm out;
    s2_sched_tlm_from_slot(src, &out);
    assert(out.cur_gen == 0x10000u);
    assert(out.enabled == 1u);
    assert(out.slot_state[1] == 3u);
    assert(out.slot_seq_lo[0] == (0x2a3u & 0x3fffu));
    s2_sched_tlm_from_slot(NULL, &out);
    assert(out.cur_gen == 0u && out.enabled == 0u);
}

static void test_dsp_image_readback_mismatch(void) {
    sim_reset();
    usb_sysfs_standalone_ap();
    static uint8_t boot[32], image[64];
    memset(boot, 0x11, sizeof boot);
    memset(image, 0x22, sizeof image);
    g_rdshm_corrupt = 1;
    assert(s2_bridge_dsp_image(boot, sizeof boot, image, sizeof image) < 0);
    g_rdshm_corrupt = 0;
}

static void test_read_shm_rsp_len_over_cap(void) {
    sim_reset();
    usb_sysfs_standalone_ap();
    g_rsp_len_override = 32;
    uint8_t got[16];
    assert(s2_bridge_read_shm(0x61005000u, got, 16u, 400) < 0);
}

static void test_sched_tlm_bridge_words(void) {
    sim_reset();
    usb_sysfs_standalone_ap();
    s2_sched_tlm tlm;
    memset(&tlm, 0, sizeof tlm);
    assert(s2_bridge_sched_stop(&tlm, 500) == 0);
}

static void test_dsp_image_stage_ok(void) {
    sim_reset();
    usb_sysfs_standalone_ap();
    static uint8_t boot[64], image[128];
    for (size_t i = 0; i < sizeof boot; i++) boot[i] = (uint8_t)i;
    for (size_t i = 0; i < sizeof image; i++) image[i] = (uint8_t)(255u - i);
    assert(s2_bridge_dsp_image(boot, sizeof boot, image, sizeof image) == 0);
}

static void test_read_shm_len_mismatch(void) {
    sim_reset();
    usb_sysfs_standalone_ap();
    g_rsp_len_override = 8;
    uint8_t got[16];
    assert(s2_bridge_read_shm(0x61004000u, got, 16u, 400) < 0);
}

static void test_l1c_stat_null(void) {
    usb_sysfs_standalone_ap();
    REFUSED(s2_bridge_l1c_stat(NULL, 100) < 0);
    sim_reset();
    for (uint32_t i = 0; i < 32u; i++) g_l1c_words[i] = 0x100u + i;
    s2_l1c_stat st;
    memset(&st, 0, sizeof st);
    assert(s2_bridge_l1c_stat(&st, 500) == 0);
    assert(st.magic == 0x100u);
    assert(st.last_banks[3] == 0x10bu);
    assert(st.rfc_sample[5] == 0x119u);
    assert(st.ap_tx_ok == 0x11eu);
    assert(st.ap_tx_err == 0x11fu);
}

static void test_tx_info(void) {
    usb_sysfs_standalone_ap();
    REFUSED(s2_bridge_tx_info(NULL, 100) < 0);
    sim_reset();
    s2_tx_info info;
    assert(s2_bridge_tx_info(&info, 500) == 0);
}

static void on_alarm(int sig) { (void)sig; _exit(124); }

int main(void) {
    signal(SIGALRM, on_alarm);
    alarm(180);
    char root[] = "/tmp/s2_loader_host_XXXXXX";
    assert(mkdtemp(root));
    assert(chdir(root) == 0);
    sim_reset();
    test_load_plan_bounds();
    test_detect_region();
    test_usb_duplicate_devices();
    test_bridge_open_errors();
    test_shm_arg_checks();
    test_shm_roundtrip();
    test_shm_short_write_resumes();
    test_shm_unsent_retry_ok();
    test_shm_bad_answer();
    test_tune_5g_bounds();
    test_dsp_image_bounds();
    test_burst_image_bounds();
    test_dsp_maps_words();
    test_sched_and_rfc_arg_checks();
    test_tx_stage_bounds();
    test_stream_arg_checks();
    test_slot_wire_and_sched_tlm();
    test_dsp_image_stage_ok();
    test_dsp_image_readback_mismatch();
    test_read_shm_rsp_len_over_cap();
    test_sched_tlm_bridge_words();
    test_read_shm_len_mismatch();
    test_l1c_stat_null();
    test_tx_info();
    char cmd[80];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", root);
    assert(chdir("/") == 0 && system(cmd) == 0);
    puts("s2_loader_host_test: OK");
    return 0;
}

static void test_detect_region(void) {
    char cc[4] = { 'A', 'B', 'C', 'D' };
    uint32_t reg = s2_detect_region_block(cc);
    assert(reg == FPVOS_TX_REGION_CE);
    assert(cc[0] == '-' && cc[1] == '-' && cc[2] == 0);

    assert(mkdir("cali", 0755) == 0 || errno == EEXIST);
    uint8_t nv[0x54];
    memset(nv, 0, sizeof nv);
    memcpy(nv, "SDRH", 4u);
    nv[0x52] = 'U';
    nv[0x53] = 'S';
    FILE *f = fopen("cali/cp_nvram.bin", "wb");
    assert(f && fwrite(nv, 1, sizeof nv, f) == sizeof nv && fclose(f) == 0);
    cc[0] = cc[1] = '?';
    reg = s2_detect_region_block(cc);
    assert(reg == FPVOS_TX_REGION_FCC);
    assert(cc[0] == 'U' && cc[1] == 'S');

    uint8_t bad[0x54];
    memset(bad, 0, sizeof bad);
    memcpy(bad, "SDRH", 4u);
    bad[0x52] = '1';
    bad[0x53] = '2';
    f = fopen("cali/cp_nvram.bin", "wb");
    assert(f && fwrite(bad, 1, sizeof bad, f) == sizeof bad && fclose(f) == 0);
    reg = s2_detect_region_block(cc);
    assert(reg == FPVOS_TX_REGION_CE);
}

/* bridge_open() is static in the included translation unit; callable here only. */