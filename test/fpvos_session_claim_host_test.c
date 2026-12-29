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

static int g_load_rc = -1, g_load_calls, g_stock_rc, g_stock_wait = -1, g_stock_calls;

int s2_radio_load_volatile(const s2_load_plan *plan, const volatile int *stop) {
    (void)plan;
    (void)stop;
    g_load_calls++;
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

static void text_of(const char *path, char *out, size_t cap) {
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    assert(fd >= 0);
    const ssize_t n = read(fd, out, cap - 1);
    assert(n >= 0);
    out[n] = 0;
    close(fd);
}

/* fpvos_radio_claim() in a child; NULL if it claimed and still runs. */
static const char *claim_holder(pid_t *holder) {
    static char why[120];
    int p[2];
    assert(pipe(p) == 0);
    const pid_t pid = fork();
    if (pid == 0) {
        alarm(30); /* not inherited: it must not outlive a parent that failed */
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

    /* the last size that fits, with its end, and the first that does not */
    char want[320];
    const int n = snprintf(want, sizeof want, "%s/fpvos/%s", g_root, TG_FPVOS_LOCK_FILE);
    assert(n > 0 && (size_t)n < sizeof want);
    assert(fpvos_run_file(buf, (size_t)n + 1u, TG_FPVOS_LOCK_FILE) == 0 && !strcmp(buf, want));
    assert(fpvos_run_file(buf, (size_t)n, TG_FPVOS_LOCK_FILE) == -1);
    assert(fpvos_run_file(buf, 0, TG_FPVOS_LOCK_FILE) == -1);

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

/* Something that is not a file is where the lock belongs */
static void claim_without_lock_file(void) {
    char dir[400], lock[400];
    path_of(dir, sizeof dir, "");
    path_of(lock, sizeof lock, TG_FPVOS_LOCK_FILE);
    assert(mkdir(dir, 0755) == 0 && mkdir(lock, 0755) == 0);
    const char *w = claim_once();
    assert(w && !strcmp(w, "cannot create the lock file"));
    assert(rmdir(lock) == 0);
    assert(!claim_once());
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
    fprintf(stderr, "fpvos_session_claim_host_test: not tested: Analog lock path %s\n", analog);
    fprintf(stderr, "fpvos_session_claim_host_test: not tested: Raven standalone lock path %s\n",
            TG_FPVOS_RAVEN_STANDALONE_LOCK);
}

static void radio_load_stock_contract(void) {
    char radio[400];
    path_of(radio, sizeof radio, TG_FPVOS_RADIO_FILE);
    g_stock_rc = 0;
    g_stock_calls = 0;

    /* Without the claim: refused although the loader itself would succeed, and nothing noted */
    g_load_rc = 0;
    g_load_calls = 0;
    assert(!fpvos_radio_claimed());
    assert(fpvos_radio_load(NULL, &g_stop) == -1);
    assert(g_load_calls == 0);
    assert(access(radio, F_OK) != 0);

    const char *w = "";
    assert(fpvos_radio_claim(&w) == 0);
    assert(fpvos_radio_claimed());

    /* The note cannot be written: the preload could not recover the radio, so it is not loaded */
    assert(mkdir(radio, 0755) == 0);
    assert(fpvos_radio_load(NULL, &g_stop) == -1);
    assert(g_load_calls == 0);
    assert(rmdir(radio) == 0);

    g_load_rc = -1;
    assert(fpvos_radio_load(NULL, &g_stop) != 0);
    assert(g_load_calls == 1);
    assert(access(radio, F_OK) == 0); /* volatile load failed: marker stays until stock restore */

    /* It holds the boot id, by which the preload knows a note from before a restart */
    char mark[80], boot[80];
    text_of("/proc/sys/kernel/random/boot_id", boot, sizeof boot);
    text_of(radio, mark, sizeof mark);
    assert(*boot && !strcmp(mark, boot));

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

/* Nothing before fpvos_session_status_on(); signal bars 0..4, -1: none */
static void status_file(void) {
    char status[400], text[1024], big[600];
    path_of(status, sizeof status, TG_HOME_STATUS);
    fpvos_session_status("green", "early", "y", "z", 2);
    assert(access(status, F_OK) != 0);

    fpvos_session_status_on();
    fpvos_session_status("green", "Linked", "CH 15", "On", 0);
    text_of(status, text, sizeof text);
    assert(strstr(text, "tone=green\n") && strstr(text, "value=Linked\n") && strstr(text, "detail=CH 15\n"));
    assert(strstr(text, "short=On\n") && strstr(text, "level=0\n"));
    fpvos_session_status("amber", "Linked", "CH 15", "On", 4);
    text_of(status, text, sizeof text);
    assert(strstr(text, "tone=amber\n") && strstr(text, "level=4\n"));
    fpvos_session_status("red", "Off", "CH 15", "Off", -1);
    text_of(status, text, sizeof text);
    assert(strstr(text, "tone=red\n") && !strstr(text, "level="));

    /* one that does not fit is not stored in part */
    memset(big, 'z', sizeof big - 1);
    big[sizeof big - 1] = 0;
    fpvos_session_status("green", "Linked", big, "On", 1);
    text_of(status, text, sizeof text);
    assert(strstr(text, "tone=red\n") && !strstr(text, "zzz"));
}

static off_t size_after_cap(off_t size) {
    struct stat st;
    assert(ftruncate(STDOUT_FILENO, size) == 0);
    fpvos_session_log_cap();
    assert(fstat(STDOUT_FILENO, &st) == 0);
    return st.st_size;
}

/* After status_file(): the cap is for a session, which has its status on */
static void log_cap_truncates(void) {
    const off_t max = TG_FPVOS_LOG_MAX_BYTES;
    char tmpl[] = "/tmp/fpvos_logcap_XXXXXX";
    const int tfd = mkstemp(tmpl);
    assert(tfd >= 0);
    fflush(stdout);
    const int out = dup(STDOUT_FILENO);
    assert(out >= 0 && dup2(tfd, STDOUT_FILENO) >= 0);
    close(tfd);

    assert(size_after_cap(0) == 0);
    assert(size_after_cap(1) == 1);
    assert(size_after_cap(max - 1) == max - 1);
    assert(size_after_cap(max) == max);
    assert(size_after_cap(max + 1) == 0);
    assert(size_after_cap(2 * max) == 0);

    assert(dup2(out, STDOUT_FILENO) >= 0);
    close(out);
    unlink(tmpl);
}

int main(void) {
    signal(SIGALRM, on_alarm);
    alarm(110);
    assert(mkdtemp(g_root));
    g_load_rc = g_stock_rc = 0;
    run_file_bounds();
    claim_without_lock_file();
    peer_locks();
    claim_contention_and_release();
    radio_load_stock_contract();
    status_file();
    log_cap_truncates();
    char cmd[96];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", g_root);
    assert(system(cmd) == 0);
    puts("fpvos_session_claim_host_test: OK");
    return 0;
}