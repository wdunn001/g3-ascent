/*
 * s2_loader_load_test.c — s2_radio_load_volatile() and s2_radio_stock() against a fake radio:
 * its ROM, fastboot, the LK console, its memory and the two M7 cores we start. Every single
 * device operation fails once, in two ways; whatever fails, the AP is never started on
 * images that are not whole. Also short writes, files that are missing or too large, images
 * that read back wrong, cores that do not come up, and the stop flag.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#undef NDEBUG
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include <linux/usbdevice_fs.h>

#include "fpvos_bridge_cmd.h"
#include "fpvos_l1c_lite.h"
#include "fpvos_tx_pwr.h"
#include "s2_loader.h"
#include "tg_contract.h"
#include "tg_fpvos_contract.h"

#define PROP_VALUE_MAX 92

enum { FD_USB = 150, FD_CONSOLE = 151, FD_RESET = 152 };
enum { DEV_GONE, DEV_ROM, DEV_LK, DEV_AP, DEV_STOCK };
enum { FAIL_NOT, FAIL_ERROR, FAIL_MUTE }; /* an error; nothing taken or no answer */

static uint64_t g_mono_us;
static int g_dev, g_open_fds;

/* The fault */
static unsigned g_ops, g_fail_at;
static int g_fail_mode;
static int g_hit;                /* it has come */
static int g_hit_lax;            /* and in a place where the load may go on without */
static int g_lax;                /* now at the power table or the CP, which it can do without */

/* The agent */
static int g_agent, g_agent_stuck, g_prop_fails;

/* USB */
static unsigned g_rom_step, g_rom_refuses;       /* 1 to 3: this answer of the ROM is another */
static uint32_t g_rom_len, g_rom_sum;
static char g_q[8][64];
static unsigned g_q_n;
static uint8_t g_dl[2u << 20];
static size_t g_dl_n, g_dl_left;
static int g_short;                              /* data are taken in part */
static int g_pwr_next;
static const char *g_refuse_part;
static struct { char name[40]; size_t n; uint8_t d[4096]; } g_flash[8];
static unsigned g_flash_n;

/* The console, the memory and the cores */
static char g_con[4096];
static size_t g_con_n, g_con_at;
static uint8_t g_mem_ap[TG_S2DSP_AP_STANDALONE_MAX], g_mem_l1c[65536], g_mem_ctrl[1536];
static uint8_t g_mem_pwr[8192], g_mem_cp[65536], g_mem_cpctl[256];
static uint32_t g_corrupt;                       /* the byte here is wrong once it is written */
static unsigned g_l1c_set, g_cp_set;             /* which of the four registers that start it are written */
static uint32_t g_l1c_magic, g_l1c_ver, g_l1c_hb, g_cp_hb;
static int g_l1c_frozen, g_cp_frozen;
static int g_chained;

static s2_load_plan g_plan;

static int op(int lax) {
    if (++g_ops != g_fail_at) return FAIL_NOT;
    g_hit = 1;
    g_hit_lax = lax;
    return g_fail_mode;
}

static void put_file(const char *path, const void *p, size_t n) {
    FILE *f = fopen(path, "wb");
    assert(f);
    assert(n == 0u || fwrite(p, 1u, n, f) == n);
    assert(fclose(f) == 0);
}

static void put_hex(const char *path, const char *fmt, unsigned v) {
    char t[16];
    const int n = snprintf(t, sizeof t, fmt, v);
    assert(n > 0 && n < (int)sizeof t);
    put_file(path, t, (size_t)n);
}

static void set_dev(int dev) {
    static const struct { unsigned vid, pid; } ids[] = {
        { 0u, 0u }, { 0x2ca3u, 0x0040u }, { 0x18d1u, 0xd00du }, { 0x1209u, 0x5332u }, { 0x2ca3u, 0x1020u },
    };
    g_dev = dev;
    g_rom_step = 0u;
    g_q_n = 0u;
    put_hex("sys/radio/idVendor", "%04x\n", ids[dev].vid);
    put_hex("sys/radio/idProduct", "%04x\n", ids[dev].pid);
}

static int __system_property_set(const char *k, const char *v) {
    assert(!strcmp(k, "dji.sdrs_agent_service"));
    assert(!strcmp(v, "0") || !strcmp(v, "1"));
    if (g_prop_fails) return -1;
    if (g_agent_stuck) return 0;
    g_agent = v[0] == '1';
    if (g_agent && g_dev == DEV_ROM) set_dev(DEV_STOCK); /* DJI's agent loads DJI's firmware */
    return 0;
}

static int __system_property_get(const char *k, char *v) {
    v[0] = 0;
    if (!strcmp(k, "init.svc.dji_sdrs_agent")) strcpy(v, g_agent ? "running" : "stopped");
    return (int)strlen(v);
}

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint8_t *mem_at(uint32_t at, uint32_t n) {
    const struct { uint32_t base; uint8_t *p; size_t size; } k[] = {
        { (uint32_t)TG_S2DSP_AP_STANDALONE_BASE, g_mem_ap, sizeof g_mem_ap },
        { (uint32_t)TG_S2DSP_L1C_ITCM_GLOBAL, g_mem_l1c, sizeof g_mem_l1c },
        { (uint32_t)TG_S2DSP_L1C_CTRL_BASE, g_mem_ctrl, sizeof g_mem_ctrl },
        { (uint32_t)TG_S2DSP_PWR_TABLE_SHM_BASE, g_mem_pwr, sizeof g_mem_pwr },
        { (uint32_t)TG_S2DSP_CP_ITCM_GLOBAL, g_mem_cp, sizeof g_mem_cp },
        { (uint32_t)TG_S2DSP_CP_CTRL_GLOBAL, g_mem_cpctl, sizeof g_mem_cpctl },
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        if (at < k[i].base || at - k[i].base >= k[i].size) continue;
        return n <= k[i].size - (at - k[i].base) ? k[i].p + (at - k[i].base) : NULL;
    }
    return NULL;
}

static uint32_t word_at(uint32_t at) {
    const uint32_t l1c = (uint32_t)TG_S2DSP_L1C_DTCM_GLOBAL, cp = (uint32_t)TG_S2DSP_CP_CTRL_GLOBAL;
    if (g_l1c_set == 15u) {
        if (at == l1c) return g_l1c_magic;
        if (at == l1c + 4u) return g_l1c_ver;
        if (at == l1c + 8u) return g_l1c_frozen ? g_l1c_hb : ++g_l1c_hb;
    }
    if (g_cp_set == 15u) {
        if (at == cp) return (uint32_t)TG_S2DSP_CP_MRC_MAGIC;
        if (at == cp + 4u || at == cp + 8u) return 1u;
        if (at == cp + 12u) return g_cp_frozen ? g_cp_hb : ++g_cp_hb;
    }
    const uint8_t *p = mem_at(at, 4u);
    return p ? le32(p) : 0u;
}

static void reg_write(uint32_t at) {
    static const uint32_t l1c[4] = {
        (uint32_t)TG_S2DSP_L1C_SYS_GATE1, (uint32_t)TG_S2DSP_L1C_RST_CLR, (uint32_t)TG_S2DSP_L1C_RST_SET, (uint32_t)TG_S2DSP_L1C_SYS_GATE0,
    };
    static const uint32_t cp[4] = {
        (uint32_t)TG_S2DSP_CP_SYS_GATE1, (uint32_t)TG_S2DSP_CP_RST_CLR, (uint32_t)TG_S2DSP_CP_RST_SET, (uint32_t)TG_S2DSP_CP_SYS_GATE0,
    };
    for (unsigned i = 0; i < 4u; i++) {
        if (at == l1c[i]) g_l1c_set |= 1u << i;
        if (at == cp[i]) g_cp_set |= 1u << i;
    }
    /* A core runs only on the image it was given */
    if (g_l1c_set) assert(!memcmp(g_mem_l1c, g_plan.l1c, g_plan.l1c_len));
    if (g_cp_set) assert(g_plan.cp && !memcmp(g_mem_cp, g_plan.cp, g_plan.cp_len));
}

static void con_put(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(g_con + g_con_n, sizeof g_con - g_con_n, fmt, ap);
    va_end(ap);
    assert(n >= 0 && (size_t)n < sizeof g_con - g_con_n);
    g_con_n += (size_t)n;
}

static void console_run(const char *cmd) {
    unsigned a = 0u, b = 0u, n = 0u;
    if (!strcmp(cmd, "chain 0x400")) {
        assert(!memcmp(g_mem_ap, g_plan.ap, g_plan.ap_len));
        assert(!memcmp(g_mem_l1c, g_plan.l1c, g_plan.l1c_len));
        assert(g_l1c_set == 15u && !g_agent);
        g_chained = 1;
        set_dev(DEV_AP);
        return;
    }
    con_put("%s\r\n", cmd); /* the echo */
    if (sscanf(cmd, "mc %x %x %x", &a, &b, &n) == 3) {
        uint8_t *to = mem_at(b, n);
        assert(a == 0x61128000u && to); /* from where fastboot puts it, and not past the end of any memory */
        memcpy(to, g_dl, n);
        if (g_corrupt >= b && g_corrupt - b < n) to[g_corrupt - b] ^= 0x10u;
    } else if (sscanf(cmd, "mw %x %x", &a, &b) == 2) {
        reg_write(a);
    } else if (sscanf(cmd, "dw %x %u", &a, &n) == 2) {
        con_put("0x%08x:", a);
        for (unsigned i = 0; i < n; i += 4u) con_put(" %08x", (unsigned)word_at(a + i));
    } else assert(cmd[0] == 0);
    con_put("\r\n] ");
}

static ssize_t console_write(const char *p, size_t n) {
    char cmd[128], hb[32], afe[32];
    assert(n > 0u && n < sizeof cmd && g_dev == DEV_LK);
    memcpy(cmd, p, n);
    assert(cmd[n - 1u] == '\r');
    cmd[n - 1u] = 0;
    /* It asks for the prompt and the heartbeat more than once, and what the front end says is for the log only */
    snprintf(hb, sizeof hb, "dw 0x%x 12", (unsigned)TG_S2DSP_L1C_DTCM_GLOBAL);
    snprintf(afe, sizeof afe, "dw 0x%x 4", (unsigned)TG_S2DSP_L1C_DTCM_GLOBAL + 0x2cu);
    const int again = !strcmp(cmd, hb) || !strcmp(cmd, afe) || (cmd[0] == 0 && g_fail_mode == FAIL_MUTE);
    const int f = op(g_lax || again);
    if (f == FAIL_ERROR) {
        errno = EIO;
        return -1;
    }
    if (f == FAIL_NOT) console_run(cmd);
    return (ssize_t)n;
}

static void answer(const char *s) {
    assert(g_q_n < sizeof g_q / sizeof g_q[0] && strlen(s) < sizeof g_q[0]);
    strcpy(g_q[g_q_n++], s);
}

static int rom_out(const uint8_t *p, unsigned n) {
    int good = 0;
    if (g_rom_step == 0u) good = n == 4u && le32(p) == 0x7c2a5260u;
    else if (g_rom_step == 1u) {
        good = n == 16u && le32(p) == 0x7c2a5242u && le32(p + 12u) == le32(p) + le32(p + 4u) + le32(p + 8u);
        if (good) {
            g_rom_len = le32(p + 4u);
            g_rom_sum = le32(p + 8u);
        }
    } else if (g_rom_step == 2u) {
        uint32_t sum = 0u;
        for (unsigned i = 0; i + 3u < n; i += 4u) sum += le32(p + i);
        good = n == g_rom_len && sum == g_rom_sum;
    }
    assert(good);
    static const char *const k[3] = { "D", "J", "I" };
    answer(++g_rom_step == g_rom_refuses ? "E" : k[g_rom_step - 1u]);
    return (int)n;
}

static int lk_out(const uint8_t *p, unsigned n) {
    if (g_dl_left > 0u) {
        if (n > g_dl_left) { /* more than was said: only after a fault, when the two disagree about what comes next */
            assert(g_hit);
            errno = EOVERFLOW;
            return -1;
        }
        if (g_short && n > 1u) n /= 2u;
        memcpy(g_dl + g_dl_n, p, n);
        g_dl_n += n;
        g_dl_left -= n;
        if (g_dl_left == 0u) answer("OKAY");
        return (int)n;
    }
    char cmd[96];
    assert(n < sizeof cmd);
    memcpy(cmd, p, n);
    cmd[n] = 0;
    if (!strncmp(cmd, "download:", 9u)) {
        assert(n == 17u);
        g_dl_left = strtoul(cmd + 9, NULL, 16);
        g_dl_n = 0u;
        assert(g_dl_left > 0u && g_dl_left <= sizeof g_dl);
        answer("DATA");
    } else {
        assert(!strncmp(cmd, "flash:", 6u) && g_flash_n < sizeof g_flash / sizeof g_flash[0] && g_dl_n <= sizeof g_flash[0].d);
        if (g_refuse_part && !strcmp(cmd + 6, g_refuse_part)) {
            answer("FAILno such partition");
            return (int)n;
        }
        assert(strlen(cmd + 6) < sizeof g_flash[0].name);
        strcpy(g_flash[g_flash_n].name, cmd + 6);
        g_flash[g_flash_n].n = g_dl_n;
        memcpy(g_flash[g_flash_n].d, g_dl, g_dl_n);
        g_flash_n++;
        g_pwr_next = !strcmp(cmd + 6, "modem-sparrow-ipc");
        answer("INFOwriting");
        answer("OKAY");
    }
    return (int)n;
}

static int usb_out(const uint8_t *p, unsigned n) {
    if (g_dev == DEV_LK && g_dl_left == 0u && n == 17u && !memcmp(p, "download:", 9u)) {
        char hex[9];
        memcpy(hex, p + 9, 8u);
        hex[8] = 0;
        const size_t len = strtoul(hex, NULL, 16);
        if (len == sizeof g_mem_ctrl || len == g_plan.ap_len) g_lax = 0; /* the L1C's part begins, or the AP's */
        if (len == sizeof g_mem_cpctl) g_lax = 1;                        /* the CP's */
    }
    const int f = op(g_lax);
    if (f == FAIL_MUTE) return 0;
    if (f == FAIL_NOT && g_dev == DEV_ROM) return rom_out(p, n);
    if (f == FAIL_NOT && g_dev == DEV_LK) return lk_out(p, n);
    errno = EIO;
    return -1;
}

static int usb_in(uint8_t *p, unsigned cap, unsigned ms) {
    const int f = op(g_lax);
    if (f == FAIL_MUTE) return 0;
    if (f == FAIL_ERROR) {
        errno = EIO;
        return -1;
    }
    if (g_q_n == 0u) {
        g_mono_us += (uint64_t)ms * 1000u;
        errno = ETIMEDOUT;
        return -1;
    }
    char s[sizeof g_q[0]];
    memcpy(s, g_q[0], sizeof s);
    g_q_n--;
    memmove(g_q, g_q + 1, g_q_n * sizeof g_q[0]);
    const size_t n = strlen(s);
    assert(n <= cap);
    memcpy(p, s, n);
    if (g_dev == DEV_ROM && s[0] == 'I') set_dev(DEV_LK);
    if (g_q_n == 0u && g_pwr_next) {
        g_pwr_next = 0;
        g_lax = 1;
    }
    return (int)n;
}

static int test_open(const char *path, int flags, ...) {
    int fd = -1, lax = 0;
    if (!strncmp(path, "nodes/", 6u)) {
        assert(!strcmp(path, "nodes/001/002"));
        fd = FD_USB;
        lax = 1; /* it is tried again */
    } else if (!strcmp(path, TG_PATH_RADIO_CONSOLE)) fd = FD_CONSOLE;
    else if (!strcmp(path, TG_PATH_RADIO_RESET)) fd = FD_RESET;
    if (fd < 0) return open(path, flags); /* the loader makes no files */
    if (op(lax) != FAIL_NOT) {
        errno = EACCES;
        return -1;
    }
    g_open_fds++;
    return fd;
}

static int test_close(int fd) {
    if (fd != FD_USB && fd != FD_CONSOLE && fd != FD_RESET) return close(fd);
    assert(--g_open_fds >= 0);
    return 0;
}

static ssize_t test_write(int fd, const void *p, size_t n) {
    if (fd == FD_CONSOLE) return console_write((const char *)p, n);
    if (fd != FD_RESET) return write(fd, p, n);
    const int f = op(0);
    if (f == FAIL_MUTE) return 0;
    if (f == FAIL_ERROR) {
        errno = EIO;
        return -1;
    }
    const char v = *(const char *)p;
    assert(n == 1u && (v == '0' || v == '1'));
    if (v == '0') set_dev(DEV_GONE);
    else if (g_dev == DEV_GONE) set_dev(DEV_ROM);
    return 1;
}

static ssize_t test_read(int fd, void *p, size_t n) {
    if (fd != FD_CONSOLE) return read(fd, p, n);
    size_t k = g_con_n - g_con_at;
    if (k == 0u) {
        errno = EAGAIN;
        return -1;
    }
    if (k > n) k = n;
    if (k > 50u) k = 50u; /* in pieces */
    memcpy(p, g_con + g_con_at, k);
    g_con_at += k;
    return (ssize_t)k;
}

static int test_poll(struct pollfd *p, nfds_t n, int ms) {
    assert(n == 1u && p->fd == FD_CONSOLE);
    if (g_con_n > g_con_at) {
        p->revents = POLLIN;
        return 1;
    }
    g_mono_us += (uint64_t)ms * 1000u;
    p->revents = 0;
    return 0;
}

static int test_ioctl(int fd, unsigned long req, ...) {
    va_list ap;
    va_start(ap, req);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    assert(fd == FD_USB);
    if (req == USBDEVFS_CLAIMINTERFACE) {
        if (op(1) == FAIL_NOT) return 0;
        errno = EBUSY;
        return -1;
    }
    assert(req == USBDEVFS_BULK);
    struct usbdevfs_bulktransfer *b = arg;
    assert(b->ep == 0x01u || b->ep == 0x81u);
    return b->ep == 0x01u ? usb_out(b->data, b->len) : usb_in(b->data, b->len, b->timeout);
}

static int test_tcgetattr(int fd, struct termios *t) {
    assert(fd == FD_CONSOLE);
    memset(t, 0, sizeof *t);
    if (op(0) == FAIL_NOT) return 0;
    errno = ENOTTY;
    return -1;
}

static int test_tcsetattr(int fd, int when, const struct termios *t) {
    (void)when;
    assert(fd == FD_CONSOLE && (t->c_cflag & CREAD));
    return 0;
}

static int test_tcflush(int fd, int which) {
    assert(fd == FD_CONSOLE && which == TCIFLUSH);
    g_con_n = g_con_at = 0u;
    return 0;
}

static int test_usleep(useconds_t us) {
    g_mono_us += us;
    return 0;
}

static int test_clock_gettime(clockid_t c, struct timespec *ts) {
    assert(c == CLOCK_MONOTONIC);
    ts->tv_sec = (time_t)(g_mono_us / 1000000u);
    ts->tv_nsec = (long)((g_mono_us % 1000000u) * 1000u);
    return 0;
}

#define __ANDROID__ 1
#define open  test_open
#define close test_close
#define read  test_read
#define write test_write
#define poll  test_poll
#define ioctl test_ioctl
#define usleep test_usleep
#define clock_gettime test_clock_gettime
#define tcgetattr test_tcgetattr
#define tcsetattr test_tcsetattr
#define tcflush test_tcflush
#undef _DEFAULT_SOURCE
#include "../service/s2_loader.c"
#undef open
#undef close
#undef read
#undef write
#undef poll
#undef ioctl
#undef usleep
#undef clock_gettime
#undef tcgetattr
#undef tcsetattr
#undef tcflush
#undef __ANDROID__

static uint8_t g_ap[TG_S2DSP_AP_STANDALONE_MAX], g_l1c[65536], g_cp[65537];
static uint8_t g_pwr[0x160 + 2 * 8192];

static const struct { const char *part, *path; size_t n; } k_files[6] = {
    { "modem-pub_key", "fw/bootarea.img", 1000u },
    { "modem-sparrow-scp", "fwset/scp.img", 900u },
    { "modem-sparrow-info", "fwset/share_info.bin", 33u },
    { "modem-sparrow-amt", "cali/amt.bin", 700u },
    { "modem-sparrow-rfnvram", "cali/rf_nvram.bin", 4096u },
    { "modem-sparrow-ipc", "fwset/ipc.bin", 1u },
};

static void pattern(uint8_t *p, size_t n, unsigned seed) {
    for (size_t i = 0; i < n; i++) p[i] = (uint8_t)(i * 13u + (i >> 8) * 7u + seed);
}

static void put_country(const char *cc) {
    uint8_t nv[0x54];
    memset(nv, 0, sizeof nv);
    memcpy(nv, "SDRH", 4u);
    memcpy(nv + 0x52, cc, 2u);
    put_file("cali/cp_nvram.bin", nv, sizeof nv);
}

/* The goggles as they are with DJI's radio running, and images of odd lengths with a CP */
static void sim_reset(void) {
    g_mono_us = 0u;
    g_open_fds = 0;
    g_ops = g_fail_at = 0u;
    g_fail_mode = FAIL_NOT;
    g_hit = g_hit_lax = g_lax = 0;
    g_agent = 1;
    g_agent_stuck = g_prop_fails = 0;
    g_rom_refuses = 0u;
    g_dl_n = g_dl_left = 0u;
    g_short = g_pwr_next = 0;
    g_refuse_part = NULL;
    g_flash_n = 0u;
    g_con_n = g_con_at = 0u;
    memset(g_dl, 0xee, sizeof g_dl);
    memset(g_mem_ap, 0xdd, sizeof g_mem_ap);
    memset(g_mem_l1c, 0xdd, sizeof g_mem_l1c);
    memset(g_mem_ctrl, 0xdd, sizeof g_mem_ctrl);
    memset(g_mem_pwr, 0xdd, sizeof g_mem_pwr);
    memset(g_mem_cp, 0xdd, sizeof g_mem_cp);
    memset(g_mem_cpctl, 0xdd, sizeof g_mem_cpctl);
    g_corrupt = 0u;
    g_l1c_set = g_cp_set = 0u;
    g_l1c_magic = FPVOS_L1C_MAGIC;
    g_l1c_ver = FPVOS_L1C_VERSION;
    g_l1c_hb = g_cp_hb = 5u;
    g_l1c_frozen = g_cp_frozen = 0;
    g_chained = 0;
    set_dev(DEV_STOCK);
    for (size_t i = 0; i < 6u; i++) {
        uint8_t d[4096];
        pattern(d, k_files[i].n, (unsigned)i * 17u);
        put_file(k_files[i].path, d, k_files[i].n);
    }
    put_file("fw/pwr.bin", g_pwr, sizeof g_pwr);
    put_country("US");
    put_file("power1", "0", 1u);
    put_file("power2", "1", 1u);
    g_plan = (s2_load_plan){ .ap = g_ap, .ap_len = 5001u, .l1c = g_l1c, .l1c_len = 4099u, .cp = g_cp, .cp_len = 301u };
}

static int load(const volatile int *stop) {
    const int rc = s2_radio_load_volatile(&g_plan, stop);
    assert(g_open_fds == 0); /* nothing is left open */
    assert((rc == 0) == (g_chained != 0)); /* (whether the images are whole is looked at when the AP is started) */
    return rc;
}

static void check_flashed(void) {
    assert(g_flash_n == 6u);
    for (size_t i = 0; i < 6u; i++) {
        uint8_t d[4096];
        pattern(d, k_files[i].n, (unsigned)i * 17u);
        size_t at = 0u;
        while (at < 6u && strcmp(g_flash[at].name, k_files[i].part)) at++;
        assert(at < 6u && g_flash[at].n == k_files[i].n && !memcmp(g_flash[at].d, d, k_files[i].n));
    }
}

static int all_are(const uint8_t *p, size_t n, uint8_t v) {
    for (size_t i = 0; i < n; i++) if (p[i] != v) return 0;
    return 1;
}

static char file_char(const char *path) {
    FILE *f = fopen(path, "rb");
    assert(f);
    const int c = fgetc(f);
    fclose(f);
    return (char)c;
}

static unsigned test_clean(void) {
    sim_reset();
    assert(load(NULL) == 0);
    check_flashed();
    assert(all_are(g_mem_ctrl, sizeof g_mem_ctrl, 0u));
    assert(!memcmp(g_mem_pwr, g_pwr + 0x160, sizeof g_mem_pwr)); /* US: block 0 */
    assert(g_cp_set == 15u);
    assert(file_char("power1") == '1' && file_char("power2") == '1');
    return g_ops;
}

static void test_region_block(void) {
    sim_reset();
    put_country("DE");
    assert(load(NULL) == 0 && !memcmp(g_mem_pwr, g_pwr + 0x160 + 8192, sizeof g_mem_pwr));

    /* without a whole table there is none (the L1C then does not transmit), and the load goes on */
    for (int k = 0; k < 3; k++) {
        sim_reset();
        if (k == 0) assert(remove("fw/pwr.bin") == 0);
        if (k == 1) put_file("fw/pwr.bin", g_pwr, 0x160u + 8191u);
        if (k == 2) put_file("fw/pwr.bin", g_pwr + 1, sizeof g_pwr - 1u);
        assert(load(NULL) == 0 && all_are(g_mem_pwr, sizeof g_mem_pwr, 0xddu));
    }
}

static void test_sizes(void) {
    sim_reset();
    g_plan.ap_len = sizeof g_ap;
    g_plan.l1c_len = sizeof g_l1c;
    g_plan.cp_len = 65536u;
    assert(load(NULL) == 0 && g_cp_set == 15u);
    sim_reset();
    g_plan.ap_len = g_plan.l1c_len = 256u;
    g_plan.cp = NULL;
    assert(load(NULL) == 0 && g_cp_set == 0u);
    /* a CP image that cannot be one is left out */
    static const size_t k_bad[] = { 0u, 255u, 65537u };
    for (size_t i = 0; i < sizeof k_bad / sizeof k_bad[0]; i++) {
        sim_reset();
        g_plan.cp_len = k_bad[i];
        assert(load(NULL) == 0 && g_cp_set == 0u && all_are(g_mem_cp, sizeof g_mem_cp, 0xddu));
    }
}

static void test_short_writes(void) {
    sim_reset();
    g_short = 1;
    g_plan.ap_len = 40001u; /* more than two chunks */
    assert(load(NULL) == 0);
    check_flashed();
    assert(!memcmp(g_mem_pwr, g_pwr + 0x160, sizeof g_mem_pwr) && g_cp_set == 15u);
}

static void test_every_fault(unsigned ops) {
    unsigned went_on = 0u;
    assert(ops > 60u);
    for (int mode = FAIL_ERROR; mode <= FAIL_MUTE; mode++) {
        for (unsigned at = 1u; at <= ops; at++) {
            sim_reset();
            g_fail_mode = mode;
            g_fail_at = at;
            const int rc = load(NULL);
            assert(g_hit);
            if (rc == 0 && !g_hit_lax) {
                fprintf(stderr, "operation %u of %u failed (%d), and the load went on\n", at, ops, mode);
                abort();
            }
            went_on += rc == 0;
        }
    }
    assert(went_on > 0u);
}

static void test_files(void) {
    static uint8_t big[2u << 20];
    for (size_t i = 0; i < 6u; i++) {
        sim_reset();
        assert(remove(k_files[i].path) == 0);
        assert(load(NULL) < 0);
        sim_reset();
        put_file(k_files[i].path, "", 0u);
        assert(load(NULL) < 0);
        sim_reset();
        put_file(k_files[i].path, big, sizeof big);
        assert(load(NULL) < 0);
    }
}

static void test_refusals(void) {
    for (unsigned k = 1u; k <= 3u; k++) {
        sim_reset();
        g_rom_refuses = k;
        assert(load(NULL) < 0 && g_flash_n == 0u);
    }
    for (size_t i = 0; i < 6u; i++) {
        sim_reset();
        g_refuse_part = k_files[i].part;
        assert(load(NULL) < 0 && g_l1c_set == 0u);
    }
}

static void test_wrong_memory(void) {
    for (uint32_t w = 0u; w < 8u; w += 4u) { /* either of the first two words */
        sim_reset();
        g_corrupt = (uint32_t)TG_S2DSP_L1C_ITCM_GLOBAL + w;
        assert(load(NULL) < 0 && g_l1c_set == 0u);
        sim_reset();
        g_corrupt = (uint32_t)TG_S2DSP_AP_STANDALONE_BASE + w;
        assert(load(NULL) < 0);
        sim_reset(); /* the CP is not started then, and the rest works without */
        g_corrupt = (uint32_t)TG_S2DSP_CP_ITCM_GLOBAL + w;
        assert(load(NULL) == 0 && g_cp_set == 0u);
    }
}

static void test_cores(void) {
    sim_reset();
    g_l1c_frozen = 1;
    assert(load(NULL) < 0);
    sim_reset();
    g_l1c_magic ^= 1u;
    assert(load(NULL) < 0);
    sim_reset();
    g_l1c_ver = FPVOS_L1C_VERSION + 1u;
    assert(load(NULL) < 0);
    sim_reset();
    g_cp_frozen = 1;
    assert(load(NULL) == 0);
}

static void test_agent_and_stop(void) {
    sim_reset(); /* DJI's agent still has the radio: it is not reset */
    g_agent_stuck = 1;
    assert(load(NULL) < 0 && g_dev == DEV_STOCK && g_ops == 0u);
    sim_reset();
    g_prop_fails = 1;
    assert(load(NULL) < 0 && g_dev == DEV_STOCK && g_ops == 0u);
    sim_reset();
    const volatile int stop = 1;
    assert(load(&stop) < 0 && g_flash_n == 0u);
}

static void test_stock(void) {
    for (int from = DEV_ROM; from <= DEV_STOCK; from++) {
        for (int wait = 0; wait < 2; wait++) {
            sim_reset();
            set_dev(from);
            g_agent = from == DEV_STOCK;
            assert(s2_radio_stock(wait) == 0);
            assert(g_dev == DEV_STOCK && g_agent && g_open_fds == 0);
        }
    }
    sim_reset(); /* the reset line, each way: opening it, 0, 1 */
    assert(s2_radio_stock(0) == 0 && g_ops == 3u);
    for (int mode = FAIL_ERROR; mode <= FAIL_MUTE; mode++) {
        for (unsigned at = 1u; at <= 3u; at++) {
            sim_reset();
            g_fail_mode = mode;
            g_fail_at = at;
            assert(s2_radio_stock(1) < 0 && g_open_fds == 0);
        }
    }
    sim_reset(); /* the agent cannot be started */
    g_agent = 0;
    g_agent_stuck = 1;
    assert(s2_radio_stock(1) < 0 && g_open_fds == 0);
    sim_reset();
    g_prop_fails = 1;
    assert(s2_radio_stock(1) < 0 && g_open_fds == 0);
}

static void on_alarm(int sig) { (void)sig; _exit(124); }

int main(void) {
    signal(SIGALRM, on_alarm);
    alarm(150);
    char root[] = "/tmp/s2_loader_load_XXXXXX";
    assert(mkdtemp(root) && chdir(root) == 0);
    static const char *const dirs[] = { "sys", "sys/radio", "fw", "fwset", "cali" };
    for (size_t i = 0; i < sizeof dirs / sizeof dirs[0]; i++) assert(mkdir(dirs[i], 0755) == 0);
    put_file("sys/radio/busnum", "1\n", 2u);
    put_file("sys/radio/devnum", "2\n", 2u);
    pattern(g_ap, sizeof g_ap, 1u);
    pattern(g_l1c, sizeof g_l1c, 2u);
    pattern(g_cp, sizeof g_cp, 3u);
    pattern(g_pwr, sizeof g_pwr, 4u);
    memset(g_pwr + 0x160 + 8192, 0x77, 100u); /* so that the two blocks differ */
    memcpy(g_pwr, "SDRH", 4u);

    const unsigned ops = test_clean();
    test_region_block();
    test_sizes();
    test_short_writes();
    test_every_fault(ops);
    test_files();
    test_refusals();
    test_wrong_memory();
    test_cores();
    test_agent_and_stop();
    test_stock();

    char cmd[96];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", root);
    assert(chdir("/") == 0 && system(cmd) == 0);
    printf("s2_loader_load_test: OK (%u operations)\n", ops);
    return 0;
}
