/*
 * fpvos_session_claim_host_test.c — fpvos_run_file(), claim/release, fpvos_radio_load/stock().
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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "fpvos_session.h"
#include "fpvos_view_internal.h"
#include "s2_loader.h"
#include "tg_contract.h"
#include "tg_fpvos_contract.h"

volatile sig_atomic_t g_stop;
static char g_root[] = "/tmp/fpvos_claim_XXXXXX";

const char *fpvos_run_root(void) { return g_root; }

static void on_alarm(int s) {
    (void)s;
    fputs("fpvos_session_claim_host_test: timed out\n", stderr);
    _exit(124);
}

static int g_load_rc = -1, g_stock_rc, g_stock_wait = -1, g_stock_calls;

int s2_radio_load_volatile(const s2_load_plan *plan, const volatile int *stop) {
    (void)plan;
    (void)stop;
    return g_load_rc;
}

int s2_radio_stock(int wait) {
    g_stock_calls++;
    g_stock_wait = wait;
    return g_stock_rc;
}

static void path_of(char *out, size_t cap, const char *name) {
    assert(fpvos_run_file(out, cap, name) == 0);
}

/* fpvos_radio_claim() in a child; NULL if it claimed and still runs. */
static const char *claim_holder(pid_t *holder) {
    static char why[120];
    int p[2];
    assert(pipe(p) == 0);
    const pid_t pid = fork();
    if (pid == 0) {
        close(p[0]);
        const char *w = "";
        const int r = fpvos_radio_claim(&w);
        if (r != 0) {
            (void)!write(p[1], w, strlen(w));
            close(p[1]);
            _exit(1);
        }
        close(p[1]); /* parent read() must not wait on pause() */
        pause();
        _exit(0);
    }
    close(p[1]);
    const ssize_t n = read(p[0], why, sizeof why - 1);
    close(p[0]);
    why[n > 0 ? n : 0] = 0;
    *holder = pid;
    return n > 0 ? why : NULL;
}

static void run_file_bounds(void) {
    char buf[320];
    assert(fpvos_run_file(buf, sizeof buf, TG_FPVOS_LOCK_FILE) == 0);
    assert(strstr(buf, "/" TG_FPVOS_LOCK_FILE) != NULL);
    assert(fpvos_run_file(buf, 12, TG_FPVOS_LOCK_FILE) == -1);
    assert(fpvos_run_file(buf, sizeof buf, "") == 0);
    assert(buf[strlen(buf) - 1] == '/');

    char longname[300];
    memset(longname, 'z', sizeof longname - 1);
    longname[sizeof longname - 1] = 0;
    assert(fpvos_run_file(buf, sizeof buf, longname) == -1);
}

static const char *claim_once(void) {
    static char why[120];
    int p[2];
    assert(pipe(p) == 0);
    const pid_t pid = fork();
    if (pid == 0) {
        const char *w = "";
        const int r = fpvos_radio_claim(&w);
        if (r != 0) (void)!write(p[1], w, strlen(w));
        _exit(r != 0);
    }
    close(p[1]);
    const ssize_t n = read(p[0], why, sizeof why - 1);
    close(p[0]);
    why[n > 0 ? n : 0] = 0;
    int st;
    assert(waitpid(pid, &st, 0) == pid && WIFEXITED(st));
    return WEXITSTATUS(st) ? why : NULL;
}

static void claim_contention_and_release(void) {
    char f[400];
    const char *w;
    pid_t holder = 0;
    assert(!claim_holder(&holder));
    w = "";
    assert(fpvos_radio_claim(&w) == -1 && !strcmp(w, "fpvOS already runs"));
    kill(holder, SIGTERM);
    int st;
    assert(waitpid(holder, &st, 0) == holder);
    for (int i = 0; i < 100 && claim_once(); i++) usleep(10000);
    assert(!claim_once());

    path_of(f, sizeof f, TG_FPVOS_FLYING_FILE);
    assert(close(open(f, O_RDWR | O_CREAT, 0644)) == 0);
    w = claim_once();
    assert(w && !strcmp(w, "An O4 aircraft is armed"));
    assert(unlink(f) == 0);
    assert(!claim_once());
}

static void peer_locks(void) {
    char f[400];

    snprintf(f, sizeof f, "%s/open_ofdm", g_root);
    assert(mkdir(f, 0755) == 0);
    snprintf(f, sizeof f, "%s/%s", g_root, TG_FPVOS_OPEN_OFDM_LOCK);
    const int ofdm = open(f, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    assert(ofdm >= 0 && flock(ofdm, LOCK_EX | LOCK_NB) == 0);
    {
        const char *why = claim_once();
        assert(why && !strcmp(why, "OpenOFDM has the radio"));
    }
    close(ofdm);

    snprintf(f, sizeof f, "%s/twotoz_analog", g_root);
    assert(mkdir(f, 0755) == 0);
    snprintf(f, sizeof f, "%s/%s", g_root, TG_FPVOS_RAVEN_LOCK);
    const int rav = open(f, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    assert(rav >= 0 && flock(rav, LOCK_EX | LOCK_NB) == 0);
    {
        const char *why = claim_once();
        assert(why && !strcmp(why, "Raven has the radio"));
    }
    close(rav);

    char analog[sizeof(TG_PATH_ANALOG_DIR) + 32];
    snprintf(analog, sizeof analog, "%s/%s", TG_PATH_ANALOG_DIR, TG_FPVOS_ANALOG_LOCK);
    if (mkdir(TG_PATH_ANALOG_DIR, 0755) == 0 || errno == EEXIST) {
        const int an = open(analog, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
        if (an >= 0 && flock(an, LOCK_EX | LOCK_NB) == 0) {
            const char *why = claim_once();
            assert(why && !strcmp(why, "Analog has the radio"));
            close(an);
            unlink(analog);
        }
    }

    if (mkdir("/data/raven/run", 0755) == 0 || errno == EEXIST) {
        const int rs = open(TG_FPVOS_RAVEN_STANDALONE_LOCK, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
        if (rs >= 0 && flock(rs, LOCK_EX | LOCK_NB) == 0) {
            const char *why = claim_once();
            assert(why && !strcmp(why, "Raven has the radio"));
            close(rs);
            unlink(TG_FPVOS_RAVEN_STANDALONE_LOCK);
        }
    }
}

static void radio_load_stock_contract(void) {
    char radio[400];
    g_load_rc = -1;
    g_stock_rc = 0;
    g_stock_calls = 0;
    assert(fpvos_radio_load(NULL, &g_stop) != 0);

    const char *w = "";
    assert(fpvos_radio_claim(&w) == 0);
    assert(fpvos_radio_claimed());

    assert(fpvos_radio_load(NULL, &g_stop) != 0);
    path_of(radio, sizeof radio, TG_FPVOS_RADIO_FILE);
    assert(access(radio, F_OK) != 0); /* volatile load failed: marker must not remain */

    g_load_rc = 0;
    assert(fpvos_radio_load(NULL, &g_stop) == 0);
    assert(access(radio, F_OK) == 0);
    assert(fpvos_radio_claimed());

    g_stock_rc = 0;
    g_stock_calls = 0;
    assert(fpvos_radio_stock() == 0);
    assert(g_stock_calls == 1 && g_stock_wait == 1);
    assert(access(radio, F_OK) != 0);

    g_load_rc = 0;
    assert(fpvos_radio_load(NULL, &g_stop) == 0);
    g_stock_rc = -1;
    assert(fpvos_radio_stock() != 0);
    assert(access(radio, F_OK) == 0); /* restore failed: marker stays for the guard */

    g_stock_rc = 0;
    assert(fpvos_radio_stock() == 0);
    assert(access(radio, F_OK) != 0);
}

static void log_cap_truncates(void) {
    char logpath[400], tmpl[] = "/tmp/fpvos_logcap_XXXXXX";
    const int tfd = mkstemp(tmpl);
    assert(tfd >= 0);
    assert(lseek(tfd, (off_t)TG_FPVOS_LOG_MAX_BYTES + 4096, SEEK_SET) == (off_t)TG_FPVOS_LOG_MAX_BYTES + 4096);
    assert(write(tfd, "x", 1) == 1);
    assert(dup2(tfd, STDOUT_FILENO) >= 0);
    close(tfd);

    fpvos_session_status_on();
    path_of(logpath, sizeof logpath, TG_HOME_STATUS);
    fpvos_session_status("green", "x", "y", "z", 2);
    struct stat st;
    assert(fstat(STDOUT_FILENO, &st) == 0 && (off_t)st.st_size > (off_t)TG_FPVOS_LOG_MAX_BYTES);
    fpvos_session_log_cap();
    assert(fstat(STDOUT_FILENO, &st) == 0 && st.st_size == 0);
    unlink(tmpl);
}

int main(void) {
    signal(SIGALRM, on_alarm);
    alarm(110);
    assert(mkdtemp(g_root));
    g_load_rc = g_stock_rc = 0;
    run_file_bounds();
    peer_locks();
    claim_contention_and_release();
    radio_load_stock_contract();
    log_cap_truncates();
    char cmd[96];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_root);
    assert(system(cmd) == 0);
    puts("fpvos_session_claim_host_test: OK");
    return 0;
}