/*
 * s2_loader_bridge_xfer_test.c — which bridge commands are sent again after a fault and
 * which never (requests are counted at the fake device): lost and damaged answers, data
 * that stops, requests that do not leave. Also SHM 4096-byte chunk edges, tune upper
 * bound, sched rejection, and burst_check.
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

/* What is wrong with an answer */
enum { ANS_LOST, ANS_SHORT, ANS_MAGIC, ANS_CMD, ANS_LEN, ANS_NO_DATA, ANS_FAULTS };
static unsigned g_reqs;           /* requests that reached the device */
static int g_ans_fault;
static unsigned g_ans_fault_left; /* so many answers have it */
static unsigned g_ans_fault_skip; /* after so many good ones */
static unsigned g_data_fault_at;  /* this transfer of a request's data fails (1: the first); 0: none */
static int g_data_fault_zero;     /* it takes nothing, instead of an error */
static uint64_t g_late_at;        /* when the AP stops waiting for the rest of the data and answers; 0: it does not wait */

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
    if (g_req.cmd == FPVS_CMD_WRSHM || g_req.cmd == FPVS_CMD_TX_STAGE_AT) return 0u;
    if (g_req.cmd == FPVS_CMD_TX_STAGE) return 4u;
    if (g_req.cmd == FPVS_CMD_RFC_SPLICE) return 24u;
    if (g_req.cmd == FPVS_CMD_TX_PWR) return (uint32_t)sizeof(struct fpvos_l1c_tx_tlm);
    return g_req.a1;
}

static int bulk_out(struct usbdevfs_bulktransfer *b) {
    if (g_bulk_out_fail_once) {
        g_bulk_out_fail_once--;
        errno = EIO;
        return -1;
    }
    const uint8_t *p = (const uint8_t *)b->data;
    if (b->len == 16u && !g_have_req) {
        assert(g_late_at == 0u); /* the AP would take this request for the rest of the last one's data */
        memcpy(&g_req, p, 16u);
        g_have_req = 1;
        g_wr_off = 0u;
        g_reqs++;
        return 16;
    }
    if (g_have_req && g_data_fault_at && --g_data_fault_at == 0u) {
        g_have_req = 0;
        g_late_at = g_mono_us + 3000000u;
        if (g_data_fault_zero) return 0;
        errno = EIO;
        return -1;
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
    if (g_late_at) {
        const uint64_t until = g_mono_us + (uint64_t)b->timeout * 1000u;
        if (until < g_late_at) {
            g_mono_us = until;
            errno = ETIMEDOUT;
            return -1;
        }
        if (g_mono_us < g_late_at) g_mono_us = g_late_at;
        g_late_at = 0u;
        const uint32_t late[4] = { FPVS_MAGIC, g_req.cmd, 0xe000000au, 0u };
        assert(b->len >= sizeof late);
        memcpy(b->data, late, sizeof late);
        return (int)sizeof late;
    }
    if (!g_have_req && g_post_len > 0u) {
        const size_t rem = g_post_len - g_post_off;
        const size_t n = b->len < rem ? b->len : rem;
        uint8_t *o = (uint8_t *)b->data;
        if (g_post_cmd == FPVS_CMD_RDSHM) {
            const size_t off = dev_shm_off(g_post_a0) + g_post_off;
            if (off + n <= sizeof g_shm) memcpy(o, g_shm + off, n);
        }
        else if (g_post_cmd == FPVS_CMD_TUNE_5G) memcpy(o, (const uint8_t *)g_tune_words + g_post_off, n);
        else {
            memset(o, 0, n);
            if (g_post_cmd == FPVS_CMD_RFC_SPLICE && g_post_off == 0u) o[0] = 1u; /* done */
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
    if (b->len >= 16u) {
        struct { uint32_t magic, cmd, status, len; } rsp;
        rsp.magic = FPVS_MAGIC;
        rsp.cmd = g_req.cmd;
        rsp.status = (uint32_t)(g_req.cmd == FPVS_CMD_SCHED_CTL ? g_sched_status : g_rsp_status);
        rsp.len = rsp_len();
        if (g_ans_fault_left && g_ans_fault_skip) g_ans_fault_skip--;
        else if (g_ans_fault_left) {
            g_ans_fault_left--;
            g_have_req = 0;
            if (g_ans_fault == ANS_LOST) {
                g_mono_us += (uint64_t)b->timeout * 1000u;
                errno = ETIMEDOUT;
                return -1;
            }
            if (g_ans_fault == ANS_MAGIC) rsp.magic ^= 1u;
            if (g_ans_fault == ANS_CMD) rsp.cmd++;
            if (g_ans_fault == ANS_LEN) rsp.len = 0xffffffffu;
            memcpy(b->data, &rsp, 16u);
            return g_ans_fault == ANS_SHORT ? 8 : 16; /* and no data after it */
        }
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
    g_reqs = 0u;
    g_ans_fault_left = g_ans_fault_skip = 0u;
    g_data_fault_at = 0u;
    g_data_fault_zero = 0;
    g_late_at = 0u;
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
    assert(g_reqs == 1u);
    assert(s2_bridge_sched_start(1u, 2u, 3u, &tlm, 60000) < 0);
    assert(g_reqs == 2u); /* it was answered: a refusal is no reason to send it again */
}

/* Every command, and whether a second run of it does the same as the first (include/fpvos_bridge_cmd.h): not so the splice,
 * what sets the transmit scheduler, and the loopback. */
static uint32_t g_words[72];
static int run_read(int ms) { uint8_t b[16]; return s2_bridge_read_shm(0x61040000u, b, sizeof b, ms); }
static int run_write(int ms) { return s2_bridge_write_shm(0x61040000u, g_words, 32u, ms); }
static int run_tune(int ms) { return s2_bridge_tune_5g(5800u, 0u, NULL, ms); }
static int run_tx_info(int ms) { s2_tx_info i; return s2_bridge_tx_info(&i, ms); }
static int run_l1c_stat(int ms) { s2_l1c_stat s; return s2_bridge_l1c_stat(&s, ms); }
static int run_dsp_status(int ms) { uint32_t w[16]; return s2_bridge_dsp_status(w, ms); }
static int run_stage(int ms) { return s2_bridge_tx_stage(g_words, 16u, ms); }
static int run_stage_at(int ms) { return s2_bridge_tx_stage_at(S2_TX_SLOT0, g_words, 64u, ms); }
static int run_splice(int ms) { return s2_bridge_rfc_splice(0u, g_words, 2u, g_words, 5u, NULL, ms); }
static int run_sched_config(int ms) {
    s2_sched_cfg c;
    memset(&c, 0, sizeof c);
    c.spi_words = c.desc_words = g_words;
    c.spi_cnt = 2u;
    c.desc_cnt = 5u;
    return s2_bridge_sched_config(&c, NULL, ms);
}
static int run_sched_start(int ms) { return s2_bridge_sched_start(1u, 2u, 3u, NULL, ms); }
static int run_sched_ready(int ms) { return s2_bridge_sched_ready(0u, 1u, NULL, ms); }
static int run_sched_stop(int ms) { return s2_bridge_sched_stop(NULL, ms); }
static int run_pwr_query(int ms) { return s2_bridge_tx_pwr_query(NULL, ms); }
static int run_pwr_init(int ms) { return s2_bridge_tx_pwr_init(1u, 25, NULL, ms); }
static int run_pwr_set(int ms) { return s2_bridge_tx_pwr_set(5800000u, 0u, 0u, 0u, 0u, 0, 0u, 1, NULL, ms); }
static int run_cal_set(int ms) { return s2_bridge_tx_cal_set(0u, 0u, 0, 0u, 0, 0, 0, NULL, ms); }
static int run_loopback(int ms) { return s2_bridge_tx_loopback(0u, 0u, 0, 1, 0, 0, 0, 0u, 0, NULL, ms); }

static const struct {
    const char *name;
    int (*run)(int timeout_ms);
    int again;    /* may be sent again when it has most likely run */
    int has_data; /* data go with the request */
    int answers;  /* data come with the answer */
} k_cmds[] = {
    { "read shm", run_read, 1, 0, 1 },
    { "write shm", run_write, 1, 1, 0 },
    { "tune", run_tune, 1, 0, 1 },
    { "tx info", run_tx_info, 1, 0, 1 },
    { "l1c stat", run_l1c_stat, 1, 0, 1 },
    { "dsp status", run_dsp_status, 1, 0, 1 },
    { "tx stage", run_stage, 1, 1, 1 },
    { "tx stage at", run_stage_at, 1, 1, 0 },
    { "rfc splice", run_splice, 0, 1, 1 },
    { "sched config", run_sched_config, 0, 1, 1 },
    { "sched start", run_sched_start, 0, 1, 1 },
    { "sched ready", run_sched_ready, 0, 1, 1 },
    { "sched stop", run_sched_stop, 1, 0, 1 },
    { "tx pwr query", run_pwr_query, 1, 0, 1 },
    { "tx pwr init", run_pwr_init, 1, 1, 1 },
    { "tx pwr set", run_pwr_set, 1, 1, 1 },
    { "tx cal set", run_cal_set, 1, 1, 1 },
    { "tx loopback", run_loopback, 0, 1, 1 },
};
#define N_CMDS (sizeof k_cmds / sizeof k_cmds[0])

/* The result and the number of requests, with the command's name if they are wrong */
static void expect(const char *what, size_t c, int rc, int want_ok, unsigned want_reqs) {
    if ((rc == 0) == (want_ok != 0) && g_reqs == want_reqs) return;
    fprintf(stderr, "%s, %s: rc %d, %u requests; expected %s, %u\n", what, k_cmds[c].name, rc, g_reqs, want_ok ? "0" : "an error", want_reqs);
    abort();
}

static void test_each_command_once(void) {
    for (size_t c = 0; c < N_CMDS; c++) {
        sim_zero();
        const int rc = k_cmds[c].run(60000);
        expect("no fault", c, rc, 1, 1u);
    }
}

static void test_answer_faults(void) {
    static const char *const names[ANS_FAULTS] = {
        "answer lost", "answer short", "answer's magic", "answer's command", "answer's length", "answer's data lost",
    };
    for (int f = 0; f < ANS_FAULTS; f++) {
        for (size_t c = 0; c < N_CMDS; c++) {
            if (f == ANS_NO_DATA && !k_cmds[c].answers) continue;
            sim_zero();
            g_ans_fault = f;
            g_ans_fault_left = 1u;
            const int rc = k_cmds[c].run(60000); /* time enough for many more tries */
            expect(names[f], c, rc, k_cmds[c].again, k_cmds[c].again ? 2u : 1u);
            /* the next command is not harmed */
            const unsigned before = g_reqs;
            assert(run_read(1000) == 0 && g_reqs == before + 1u);
        }
    }
}

/* No answer ever: the tries end with the time given (an answer is waited for 4 s) */
static void test_answers_never_come(void) {
    for (size_t c = 0; c < N_CMDS; c++) {
        sim_zero();
        g_ans_fault = ANS_LOST;
        g_ans_fault_left = 1000u;
        const int rc = k_cmds[c].run(10000);
        assert(rc != 0);
        assert(k_cmds[c].again ? g_reqs > 1u && g_mono_us >= 10000000u : g_reqs == 1u);
        assert(g_mono_us < 15000000u);
    }
}

/* The data stop: the AP waits 3 s for the rest and takes whatever comes for it. So no command is sent again, and the next one
 * waits until the AP has given up (bulk_out() looks after that) */
static void test_data_faults(void) {
    for (int zero = 0; zero < 2; zero++) {
        for (size_t c = 0; c < N_CMDS; c++) {
            if (!k_cmds[c].has_data) continue;
            sim_zero();
            g_data_fault_at = 1u;
            g_data_fault_zero = zero;
            const int rc = k_cmds[c].run(60000);
            expect("data stop", c, rc, 0, 1u);
            assert(g_late_at != 0u);
            assert(run_read(1000) == 0 && g_reqs == 2u && g_late_at == 0u);
            assert(g_mono_us >= 3000000u);
        }
    }
}

static void test_requests_unsent(void) {
    for (size_t c = 0; c < N_CMDS; c++) {
        sim_zero();
        g_bulk_out_fail_once = 3; /* the AP knows nothing of these: any command may go again */
        int rc = k_cmds[c].run(60000);
        expect("unsent three times", c, rc, 1, 1u);
        sim_zero();
        g_bulk_out_fail_once = 1000000;
        rc = k_cmds[c].run(500);
        expect("never sent", c, rc, 0, 0u);
    }
}

/* Long data go in several commands: a fault in one ends it all or repeats that one only */
static void test_faults_between_chunks(void) {
    static uint8_t iq[2 * 16384 + 4];
    for (size_t i = 0; i < sizeof iq; i++) iq[i] = (uint8_t)(i * 11u + 1u);
    sim_zero();
    g_ans_fault = ANS_LOST;
    g_ans_fault_skip = 1u;
    g_ans_fault_left = 1u;
    assert(s2_bridge_tx_stage_at(S2_TX_SLOT0, iq, sizeof iq, 60000) == 0);
    assert(g_reqs == 4u && g_req.a0 == S2_TX_SLOT0 + 2u * 16384u && g_req.a1 == 4u);

    sim_zero();
    g_data_fault_at = 6u; /* the second command's second 4096 bytes */
    assert(s2_bridge_tx_stage_at(S2_TX_SLOT0, iq, sizeof iq, 60000) < 0);
    assert(g_reqs == 2u && g_req.a0 == S2_TX_SLOT0 + 16384u);

    sim_zero();
    g_data_fault_at = 2u;
    assert(s2_bridge_tx_stage(iq, 3u * 1024u, 60000) < 0);
    assert(g_reqs == 2u && g_req.a0 == 4096u);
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
    test_each_command_once();
    test_answer_faults();
    test_answers_never_come();
    test_data_faults();
    test_requests_unsent();
    test_faults_between_chunks();
    test_burst_check_ok();
    test_dsp_status_short_answer();
    char cmd[96];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", root);
    assert(chdir("/") == 0 && system(cmd) == 0);
    puts("s2_loader_bridge_xfer_test: OK");
    return 0;
}