/*
 * service_leak_test.c — selected service helper error paths with injected failures:
 * no leaked file descriptors, no orphaned temp files, and no invalid OSD-link mutex use.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#undef NDEBUG
#include <assert.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include "fpvos_enlarge.h"
#include "fpvos_osd_link.h"
#include "fpvos_session.h"
#include "fpvos_unit.h"
#include "fpvos_view_internal.h"
#include "panel_out.h"
#include "tg_fpvos_contract.h"

volatile sig_atomic_t g_stop;

/* ---- --wrap=socket / --wrap=fork / --wrap=fsync / --wrap=rename ---- */
volatile int g_fail_socket;
volatile int g_fail_fork;
volatile int g_fail_fsync;
volatile int g_fail_rename;

int __real_socket(int domain, int type, int protocol);
int __wrap_socket(int domain, int type, int protocol) {
    if (g_fail_socket) {
        errno = EMFILE;
        return -1;
    }
    return __real_socket(domain, type, protocol);
}

pid_t __real_fork(void);
pid_t __wrap_fork(void) {
    if (g_fail_fork) {
        errno = EAGAIN;
        return -1;
    }
    return __real_fork();
}

int __real_fsync(int fd);
int __wrap_fsync(int fd) {
    if (g_fail_fsync) {
        g_fail_fsync--;
        errno = EIO;
        return -1;
    }
    return __real_fsync(fd);
}

int __real_rename(const char *oldpath, const char *newpath);
int __wrap_rename(const char *oldpath, const char *newpath) {
    if (g_fail_rename) {
        g_fail_rename--;
        errno = EIO;
        return -1;
    }
    return __real_rename(oldpath, newpath);
}

/* ---- watch one mutex while the real pthread implementation runs ---- */
static pthread_mutex_t *g_watch_mu;
static int g_watch_mu_live;
static unsigned g_watch_mu_destroy;
static unsigned g_watch_mu_bad_lock;

int __real_pthread_mutex_init(pthread_mutex_t *mutex, const pthread_mutexattr_t *attr);
int __wrap_pthread_mutex_init(pthread_mutex_t *mutex, const pthread_mutexattr_t *attr) {
    const int rc = __real_pthread_mutex_init(mutex, attr);
    if (rc == 0 && mutex == g_watch_mu) g_watch_mu_live = 1;
    return rc;
}

int __real_pthread_mutex_destroy(pthread_mutex_t *mutex);
int __wrap_pthread_mutex_destroy(pthread_mutex_t *mutex) {
    if (mutex == g_watch_mu) g_watch_mu_destroy++;
    const int rc = __real_pthread_mutex_destroy(mutex);
    if (rc == 0 && mutex == g_watch_mu) g_watch_mu_live = 0;
    return rc;
}

int __real_pthread_mutex_lock(pthread_mutex_t *mutex);
int __wrap_pthread_mutex_lock(pthread_mutex_t *mutex) {
    if (mutex == g_watch_mu && !g_watch_mu_live) g_watch_mu_bad_lock++;
    return __real_pthread_mutex_lock(mutex);
}

static int count_fds(void) {
    DIR *d = opendir("/proc/self/fd");
    assert(d);
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL)
        if (e->d_name[0] != '.') n++;
    closedir(d);
    return n;
}

static void expect_fds(int baseline) {
    const int now = count_fds();
    if (now != baseline) {
        fprintf(stderr, "service_leak_test: fd leak: had %d, now %d\n", baseline, now);
        abort();
    }
}

static void watch_mutex(pthread_mutex_t *mu) {
    g_watch_mu = mu;
    g_watch_mu_live = 0;
    g_watch_mu_destroy = 0u;
    g_watch_mu_bad_lock = 0u;
}

static void expect_missing(const char *path) {
    errno = 0;
    assert(access(path, F_OK) == -1);
    assert(errno == ENOENT);
}

/* ---- fpvos_enlarge HAL stand-in (like fpvos_enlarge_test.c) ---- */
static uint32_t g_2d_width = 1920u;
static int g_2d_dev, g_2d_create_fail;
static unsigned g_2d_close;

int duss_hal_2d_device_open(void *cfg, void **dev);
int duss_hal_2d_create_instance(void *dev, const uint8_t *cfg, void **inst);
int duss_hal_2d_device_close(void *dev);
int duss_hal_2d_draw(void *inst, void *param);

int duss_hal_2d_device_open(void *cfg, void **dev) {
    (void)cfg;
    *dev = &g_2d_dev;
    return 0;
}
int duss_hal_2d_create_instance(void *dev, const uint8_t *cfg, void **inst) {
    assert(dev == &g_2d_dev && cfg[0] == 0u && cfg[1] == 1u && cfg[2] == 1u);
    if (g_2d_create_fail) return -1;
    *inst = &g_2d_width;
    return 0;
}
int duss_hal_2d_device_close(void *dev) {
    assert(dev == &g_2d_dev);
    g_2d_close++;
    return 0;
}
int duss_hal_2d_draw(void *inst, void *param) {
    (void)inst;
    (void)param;
    return 0;
}

static void test_enlarge_create_fail(void) {
    void *self = dlopen(NULL, RTLD_NOW);
    assert(self);
    const int base = count_fds();
    g_2d_create_fail = 1;
    g_2d_close = 0;
    fpvos_enlarge e;
    assert(fpvos_enlarge_open(&e, self, 1920) == -1);
    assert(g_2d_close == 1u);
    expect_fds(base);
    g_2d_create_fail = 0;
    g_2d_close = 0u;
    assert(fpvos_enlarge_open(&e, self, 1920) == 0);
    fpvos_enlarge_close(&e);
    assert(g_2d_close == 1u);
    expect_fds(base);
    dlclose(self);
}

/* ---- panel_out HAL stand-in (100 Hz stock timing) ---- */
/* 100 Hz stock: 237600 kHz / (2200 x 1080) */
static const uint32_t k_panel_timing[] = { 237600, 1920, 2040, 2084, 2200, 0, 1080, 0, 0, 1080, 0, 0, 0 };
static void *g_panel_disp;

int duss_hal_display_timing_detail_get(void *disp, uint32_t *w);
int duss_hal_display_timing_detail_set(void *disp, const uint32_t *w);
int duss_hal_display_timing_set(void *disp, const uint32_t *w);
int duss_hal_display_output_ctrl(void *disp, int on);
int duss_hal_display_wait_sync_signal(void *disp);

int duss_hal_display_timing_detail_get(void *disp, uint32_t *w) {
    assert(disp == g_panel_disp);
    memcpy(w, k_panel_timing, sizeof k_panel_timing);
    return 0;
}
int duss_hal_display_timing_detail_set(void *disp, const uint32_t *w) {
    (void)disp;
    (void)w;
    return 0;
}
int duss_hal_display_timing_set(void *disp, const uint32_t *w) {
    (void)disp;
    (void)w;
    return 0;
}
int duss_hal_display_output_ctrl(void *disp, int on) {
    (void)disp;
    (void)on;
    return 0;
}
int duss_hal_display_wait_sync_signal(void *disp) {
    (void)disp;
    return 0;
}

static void test_panel_guard_fork_fail(void) {
    void *hal = dlopen(NULL, RTLD_NOW);
    assert(hal);
    g_panel_disp = (void *)0x44;
    panel_out p;
    assert(panel_out_open(&p, hal, g_panel_disp) == 0);
    const int base = count_fds();
    g_fail_fork = 1;
    assert(panel_out_align(&p, 1080, 1080, 1e9, &(double){ 0 }) == -1);
    g_fail_fork = 0;
    expect_fds(base);
}

/* ---- OSD link ---- */
static void test_osd_link_failures(void) {
    char root[] = "/tmp/svc_leak_osd_XXXXXX";
    assert(mkdtemp(root));
    const int base = count_fds();
    fpvos_osd_link l;
    ar8030_osd_screen s;
    memset(&s, 0, sizeof s);

    watch_mutex(&l.mu);
    g_fail_socket = 1;
    assert(fpvos_osd_link_open(&l, root) == -1);
    g_fail_socket = 0;
    fpvos_osd_link_screen(&l, &s);
    assert(fpvos_osd_link_tick(&l, 0, 0) == 0);
    assert(fpvos_osd_link_say(&l, 1, 2) == 0);
    assert(fpvos_osd_link_armed(&l, 1) == 0);
    fpvos_osd_link_close(&l);
    assert(g_watch_mu_bad_lock == 0u);
    assert(g_watch_mu_destroy == 1u);
    expect_fds(base);

    /* path too long for sun_path: socket() must not run, and the mutex stays valid until close(). */
    char long_root[sizeof(((struct sockaddr_un *)0)->sun_path) + 64];
    memset(long_root, 'a', sizeof long_root - 1u);
    long_root[sizeof long_root - 1u] = 0;
    watch_mutex(&l.mu);
    assert(fpvos_osd_link_open(&l, long_root) == -1);
    assert(fpvos_osd_link_say(&l, 2, 3) == 0);
    fpvos_osd_link_close(&l);
    assert(g_watch_mu_bad_lock == 0u);
    assert(g_watch_mu_destroy == 1u);
    expect_fds(base);

    watch_mutex(&l.mu);
    assert(fpvos_osd_link_open(&l, root) == 0);
    fpvos_osd_link_close(&l);
    assert(g_watch_mu_bad_lock == 0u);
    assert(g_watch_mu_destroy == 1u);
    expect_fds(base);
    assert(rmdir(root) == 0);
}

/* ---- session: data_put and radio claim error paths ---- */
static char g_sess_root[] = "/tmp/svc_leak_sess_XXXXXX";

const char *fpvos_run_root(void) { return g_sess_root; }

static void test_session_data_put_fail(void) {
    char data[] = "/tmp/svc_leak_data_XXXXXX";
    assert(mkdtemp(data));
    assert(setenv("TG_DATA_DIR", data, 1) == 0);
    const int base = count_fds();
    static const uint8_t air[4] = { 1, 2, 3, 4 };
    char unit[512], part[520];
    assert(snprintf(unit, sizeof unit, "%s/%s", data, TG_FPVOS_UNIT_FILE) > 0);
    assert(snprintf(part, sizeof part, "%s.new", unit) > 0);

    g_fail_fsync = 1;
    assert(fpvos_unit_done(air) == -1);
    expect_missing(unit);
    expect_missing(part);
    expect_fds(base);

    g_fail_rename = 1;
    assert(fpvos_unit_done(air) == -1);
    expect_missing(unit);
    expect_missing(part);
    expect_fds(base);

    assert(fpvos_unit_done(air) == 0);
    assert(access(unit, F_OK) == 0);
    expect_missing(part);
    expect_fds(base);
    assert(unsetenv("TG_DATA_DIR") == 0);
    assert(unlink(unit) == 0);
    assert(rmdir(data) == 0);
}

static void test_session_radio_claim_busy(void) {
    char fpvos_dir[512], lock[512];
    assert(snprintf(fpvos_dir, sizeof fpvos_dir, "%s/fpvos", g_sess_root) > 0);
    assert(mkdir(fpvos_dir, 0771) == 0 || errno == EEXIST);
    assert(snprintf(lock, sizeof lock, "%s/%s", fpvos_dir, TG_FPVOS_LOCK_FILE) > 0);
    const int hold = open(lock, O_RDWR | O_CREAT, 0644);
    assert(hold >= 0);
    assert(flock(hold, LOCK_EX | LOCK_NB) == 0);
    const int base = count_fds();
    const char *why = NULL;
    assert(fpvos_radio_claim(&why) == -1 && why && !strcmp(why, "fpvOS already runs")); /* reached the lock, not an earlier exit */
    expect_fds(base);
    close(hold);
    unlink(lock);
}

int main(void) {
    assert(mkdtemp(g_sess_root));
    test_enlarge_create_fail();
    test_panel_guard_fork_fail();
    test_osd_link_failures();
    test_session_data_put_fail();
    test_session_radio_claim_busy();
    printf("service_leak_test: ok\n");
    return 0;
}
