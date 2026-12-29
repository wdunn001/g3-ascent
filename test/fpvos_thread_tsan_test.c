/*
 * fpvos_thread_tsan_test.c — reader vs session (control) threads and the session supervisor under TSan or stress.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#define _GNU_SOURCE
#undef NDEBUG
#include <assert.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "fpvos_join_reader.h"
#include "fpvos_session.h"
#include "fpvos_view_internal.h"
#include "tg_fpvos_contract.h"

volatile sig_atomic_t g_stop;
const char *fpvos_run_root(void) { return getenv("TG_RUN_ROOT"); }

static void on_signal(int s) { (void)s; g_stop = 1; }

int s2_radio_load_volatile(const s2_load_plan *p, const volatile int *stop) { (void)p; (void)stop; return 0; }
int s2_radio_stock(int wait) { (void)wait; return 0; }

static _Atomic unsigned g_sup_stop;

static void *leave_hammer(void *unused) {
    (void)unused;
    char p[256];
    assert(fpvos_run_file(p, sizeof p, TG_FPVOS_LEAVE_FILE) == 0);
    while (!__atomic_load_n(&g_sup_stop, __ATOMIC_RELAXED)) {
        const int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) close(fd);
        usleep(400);
    }
    return NULL;
}

static void *status_hammer(void *unused) {
    (void)unused;
    while (!__atomic_load_n(&g_sup_stop, __ATOMIC_RELAXED)) {
        fpvos_session_status("green", "CH 15", "supervisor stress", "CH 15", 3);
        usleep(350);
    }
    return NULL;
}

static int supervisor_child(unsigned ms) {
    signal(SIGTERM, on_signal);
    fpvos_session_status_on();
    __atomic_store_n(&g_sup_stop, 0u, __ATOMIC_RELEASE);
    pthread_t t0, t1;
    assert(pthread_create(&t0, NULL, leave_hammer, NULL) == 0);
    assert(pthread_create(&t1, NULL, status_hammer, NULL) == 0);
    char *av[] = { (char *)"x", (char *)"session", NULL };
    const int code = cmd_session(2, av);
    __atomic_store_n(&g_sup_stop, 1u, __ATOMIC_RELEASE);
    pthread_join(t0, NULL);
    pthread_join(t1, NULL);
    (void)ms;
    return code;
}

static void test_supervisor(unsigned ms) {
    char root[] = "/tmp/fpvos_tsan_sup_XXXXXX";
    assert(mkdtemp(root));
    setenv("TG_RUN_ROOT", root, 1);
    setenv("TG_DATA_DIR", root, 1);

    const pid_t sup = fork();
    assert(sup >= 0);
    if (sup == 0) _exit(supervisor_child(ms));

    usleep((useconds_t)ms * 1000u);
    /* leave_hammer in the child should stop cmd_session; allow time before SIGTERM. */
    usleep(2000000u);
    int st = 0;
    if (waitpid(sup, &st, WNOHANG) != sup) {
        kill(sup, SIGTERM);
        assert(waitpid(sup, &st, 0) == sup);
    }
    assert(WIFEXITED(st) ? WEXITSTATUS(st) == 0 : WIFSIGNALED(st) && WTERMSIG(st) == SIGTERM);
    char cmd[300];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", root);
    assert(system(cmd) == 0);
}

int main(int argc, char **argv) {
    signal(SIGTERM, on_signal);
    if (argc > 1 && !strcmp(argv[1], "join")) {
        assert(argc > 2 && !strcmp(argv[2], "--session"));
        assert(fpvos_radio_load(NULL, &g_stop) == 0);
        while (!g_stop) usleep(1000);
        assert(fpvos_radio_stock() == 0);
        return FPVOS_END_STOPPED;
    }

    char root[] = "/tmp/fpvos_tsan_XXXXXX";
    assert(mkdtemp(root));
    setenv("TG_RUN_ROOT", root, 1);
    setenv("TG_DATA_DIR", root, 1);

    const unsigned ms = getenv("FPVOS_TSAN_MS") ? (unsigned)atoi(getenv("FPVOS_TSAN_MS")) : 3000u;
    const unsigned stress = getenv("FPVOS_TSAN_STRESS") ? (unsigned)atoi(getenv("FPVOS_TSAN_STRESS")) : 1u;

    for (unsigned r = 0; r < stress; r++) {
        assert(fpvos_join_reader_thread_test(ms) == 0);
        assert(fpvos_session_thread_test(ms) == 0);
    }
    test_supervisor(ms);

    char cmd[280];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", root);
    assert(system(cmd) == 0);
    printf("fpvos_thread_tsan_test: OK\n");
    return 0;
}