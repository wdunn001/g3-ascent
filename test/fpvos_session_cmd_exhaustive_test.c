/*
 * fpvos_session_cmd_exhaustive_test.c — cmd_session() exit paths, restarts, and stock restore.
 *
 * Receiver letters (TEST_STEPS): R radio, T stream, N none, P pairing, L lost, E screen, G setting,
 * V no mode, M moved, B moved to a channel there is not, X moved without saying where, H no temperatures,
 * C crash after load, S until stopped, K until stopped and then killed before it puts DJI's firmware back.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#define _GNU_SOURCE
#undef NDEBUG
#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "fpvos_channels.h"
#include "fpvos_session.h"
#include "fpvos_view_internal.h"
#include "tg_contract.h"
#include "tg_fpvos_contract.h"

volatile sig_atomic_t g_stop;
static void on_signal(int s) { (void)s; g_stop = 1; }

static void on_alarm(int s) {
    (void)s;
    fputs("fpvos_session_cmd_exhaustive_test: timed out\n", stderr);
    _exit(124);
}

const char *fpvos_run_root(void) { return getenv("TG_RUN_ROOT"); }

static void note(char c) {
    char p[240];
    snprintf(p, sizeof p, "%s/events", fpvos_run_root());
    const int fd = open(p, O_WRONLY | O_CREAT | O_APPEND, 0644);
    assert(fd >= 0 && write(fd, &c, 1) == 1);
    close(fd);
}

static const char *events(void) {
    static char b[512];
    char p[240];
    snprintf(p, sizeof p, "%s/events", fpvos_run_root());
    const int fd = open(p, O_RDONLY);
    const ssize_t n = fd >= 0 ? read(fd, b, sizeof b - 1) : 0;
    if (fd >= 0) close(fd);
    b[n > 0 ? n : 0] = 0;
    return b;
}

static int g_stock_rc;

int s2_radio_load_volatile(const s2_load_plan *p, const volatile int *stop) {
    (void)p;
    (void)stop;
    note('l');
    return 0;
}

int s2_radio_stock(int wait) {
    (void)wait;
    if (getenv("TEST_STOCK_FAIL")) return -1;
    note('s');
    return g_stock_rc;
}

static int receiver_exit(char step) {
    switch (step) {
    case 'R': return FPVOS_END_RADIO;
    case 'T': return FPVOS_END_STREAM;
    case 'N': return FPVOS_END_NO_AIR_UNIT;
    case 'P': return FPVOS_END_PAIRING;
    case 'L': return FPVOS_END_LOST;
    case 'E': return FPVOS_END_SCREEN;
    case 'G': return FPVOS_END_SETTING;
    case 'V': return FPVOS_END_NO_MODE;
    case 'H': return FPVOS_END_NO_TEMPS;
    case 'X': return FPVOS_END_MOVED;
    case 'M': {
        char to[240];
        assert(fpvos_run_file(to, sizeof to, TG_FPVOS_MOVE_FILE) == 0);
        FILE *f = fopen(to, "w");
        assert(f && fputs("24\n", f) >= 0 && fclose(f) == 0);
        return FPVOS_END_MOVED;
    }
    case 'B': {
        char to[240];
        assert(fpvos_run_file(to, sizeof to, TG_FPVOS_MOVE_FILE) == 0);
        FILE *f = fopen(to, "w");
        assert(f && fputs("999\n", f) >= 0 && fclose(f) == 0);
        return FPVOS_END_MOVED;
    }
    default: return FPVOS_END_STOPPED;
    }
}

static int receiver(void) {
    const char *steps = getenv("TEST_STEPS");
    size_t n = 0;
    for (const char *e = events(); *e; e++) n += *e == 'l';
    const char step = n < strlen(steps) ? steps[n] : 'S';
    note(getenv("TEST_BIND") ? 'b' : 'j');
    if (step == 'R') return FPVOS_END_RADIO;
    assert(fpvos_radio_load(NULL, &g_stop) == 0);
    if (step == 'C') {
        signal(SIGSEGV, SIG_DFL);
        raise(SIGSEGV);
    }
    while ((step == 'S' || step == 'K') && !g_stop) usleep(1000);
    if (step == 'K') raise(SIGKILL);
    if (step != 'C') assert(fpvos_radio_stock() == 0);
    return receiver_exit(step);
}

static int has(const char *name) {
    char p[240];
    return fpvos_run_file(p, sizeof p, name) == 0 && access(p, F_OK) == 0;
}

static int locked(void) {
    char p[240];
    return fpvos_run_file(p, sizeof p, TG_FPVOS_LOCK_FILE) == 0 && fpvos_lock_held(p);
}

static int noted_channel(void) {
    char p[240];
    assert(fpvos_run_file(p, sizeof p, TG_FPVOS_CHANNEL_FILE) == 0);
    return fpvos_ch_file(p);
}

static pid_t start_session(const char *steps, int pair) {
    char p[240];
    snprintf(p, sizeof p, "%s/events", fpvos_run_root());
    unlink(p);
    setenv("TEST_STEPS", steps, 1);
    const pid_t pid = fork();
    if (pid == 0) {
        signal(SIGTERM, on_signal);
        alarm(100); /* not inherited; and it ends with a parent that failed */
        (void)prctl(PR_SET_PDEATHSIG, SIGTERM);
        char *av[] = { (char *)"fpvos_view", (char *)"session", pair ? (char *)"--pair" : NULL, NULL };
        const int argc = pair ? 3 : 2;
        if (!pair) av[2] = NULL;
        _exit(cmd_session(argc, av));
    }
    return pid;
}

static void until_events(const char *want) {
    for (int i = 0; i < 800 && strcmp(events(), want); i++) usleep(10000);
    if (strcmp(events(), want)) {
        fprintf(stderr, "events %s, not %s\n", events(), want);
        abort();
    }
}

/* Receiver may finish stock shortly after the supervisor exits. */
static void wait_radio_clear(void) {
    for (int i = 0; i < 500 && has(TG_FPVOS_RADIO_FILE); i++) usleep(10000);
    assert(!has(TG_FPVOS_RADIO_FILE));
}

static int session_exit(pid_t pid) {
    int st;
    assert(waitpid(pid, &st, 0) == pid && WIFEXITED(st));
    return WEXITSTATUS(st);
}

static void status_has(const char *needle) {
    char p[240], buf[2048];
    assert(fpvos_run_file(p, sizeof p, TG_HOME_STATUS) == 0);
    FILE *f = fopen(p, "r");
    assert(f);
    const size_t n = fread(buf, 1, sizeof buf - 1, f);
    buf[n] = 0;
    fclose(f);
    assert(strstr(buf, needle) != NULL);
}

static void one_step_then_user_stop(char letter, int expect_exit) {
    char steps[3] = { letter, 'S', 0 };
    g_stop = 0;
    const pid_t pid = start_session(steps, 0);
    until_events("jlsjl");
    assert(noted_channel() == (letter == 'M' ? 24 : 15));
    kill(pid, SIGTERM);
    assert(session_exit(pid) == expect_exit);
    assert(!strcmp(events(), "jlsjls")); /* the second receiver's load is undone too */
    assert(!has(TG_FPVOS_RADIO_FILE));
    assert(!has(TG_FPVOS_MOVE_FILE) && !has(TG_FPVOS_CHANNEL_FILE));
    assert(!locked());
}

static void every_restart_exit_stocks_on_clean_child(void) {
    one_step_then_user_stop('T', 0);
    one_step_then_user_stop('N', 0);
    one_step_then_user_stop('P', 0);
    one_step_then_user_stop('L', 0);
    one_step_then_user_stop('G', 0);
    one_step_then_user_stop('V', 0);
    one_step_then_user_stop('M', 0);
    g_stop = 0;
    assert(session_exit(start_session("E", 0)) == 1);
    assert(!strcmp(events(), "jls"));
    assert(!has(TG_FPVOS_RADIO_FILE));
    status_has("The screen is in use");

    /* no temperatures, no transmitter: not started again */
    assert(session_exit(start_session("H", 0)) == 1);
    assert(!strcmp(events(), "jls"));
    assert(!has(TG_FPVOS_RADIO_FILE) && !locked());
    status_has("temperature");
}

/* The receiver dies while it is being stopped, its firmware still on the radio: the supervisor puts DJI's back */
static void killed_while_stopping_supervisor_stocks(void) {
    g_stop = 0;
    pid_t pid = start_session("K", 0);
    until_events("jl");
    kill(pid, SIGTERM);
    assert(session_exit(pid) == 0);
    assert(!strcmp(events(), "jls"));
    assert(!has(TG_FPVOS_RADIO_FILE) && !has(TG_HOME_STATUS) && !locked());

    /* and says so when it cannot, also after a stop the user asked for */
    setenv("TEST_STOCK_FAIL", "1", 1);
    pid = start_session("K", 0);
    until_events("jl");
    kill(pid, SIGTERM);
    assert(session_exit(pid) == 1);
    unsetenv("TEST_STOCK_FAIL");
    assert(!strcmp(events(), "jl"));
    assert(has(TG_FPVOS_RADIO_FILE) && !locked()); /* what the preload looks for */
    status_has("Radio not restored");
    char radio[240];
    assert(fpvos_run_file(radio, sizeof radio, TG_FPVOS_RADIO_FILE) == 0 && unlink(radio) == 0);
}

static void crash_restart_then_clean_stop(void) {
    g_stop = 0;
    const pid_t pid = start_session("CS", 0);
    until_events("jljl"); /* one crash, one clean restart through load */
    kill(pid, SIGTERM);
    assert(session_exit(pid) == 0);
    assert(!strcmp(events(), "jljls")); /* by the second receiver */
    assert(!has(TG_FPVOS_RADIO_FILE));
    assert(!locked());
}

static void four_failures_give_up_and_stock(void) {
    unsetenv("TEST_STOCK_FAIL");
    g_stop = 0;
    assert(session_exit(start_session("TTTT", 0)) == 1);
    assert(!strcmp(events(), "jlsjlsjlsjls"));
    assert(!has(TG_FPVOS_RADIO_FILE));
    assert(has(TG_HOME_STATUS));
    status_has("Failed");

    g_stop = 0;
    assert(session_exit(start_session("CCCC", 0)) == 1);
    assert(!strcmp(events(), "jljljljls"));
    assert(!has(TG_FPVOS_RADIO_FILE));
}

static void radio_never_loaded_no_supervisor_stock(void) {
    g_stop = 0;
    assert(session_exit(start_session("RRRR", 0)) == 1);
    assert(!strcmp(events(), "jjjj"));
    assert(strchr(events(), 's') == NULL);
}

static void stock_restore_failure_surfaces(void) {
    setenv("TEST_STOCK_FAIL", "1", 1);
    g_stop = 0;
    assert(session_exit(start_session("CCCC", 0)) == 1);
    assert(has(TG_FPVOS_RADIO_FILE));
    status_has("Radio not restored");
    unsetenv("TEST_STOCK_FAIL");
}

static void refused_start_surfaces_status(void) {
    char root[] = "/tmp/fpvos_refused_XXXXXX", conf[280], open_ofdm[240], lock[240];
    char saved_run[280] = "", saved_data[280] = "";
    const char *old_run = getenv("TG_RUN_ROOT");
    const char *old_data = getenv("TG_DATA_DIR");
    if (old_run) snprintf(saved_run, sizeof saved_run, "%s", old_run);
    if (old_data) snprintf(saved_data, sizeof saved_data, "%s", old_data);
    assert(mkdtemp(root));
    setenv("TG_RUN_ROOT", root, 1);
    setenv("TG_DATA_DIR", root, 1);
    snprintf(conf, sizeof conf, "%s/" TG_FPVOS_CONF_FILE, root);
    FILE *cf = fopen(conf, "w");
    assert(cf && fputs("channel=15\n", cf) >= 0 && fclose(cf) == 0);

    snprintf(open_ofdm, sizeof open_ofdm, "%s/open_ofdm", root);
    assert(mkdir(open_ofdm, 0755) == 0);
    snprintf(lock, sizeof lock, "%s/%s", root, TG_FPVOS_OPEN_OFDM_LOCK);
    const int fd = open(lock, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    assert(fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) == 0);
    g_stop = 0;
    assert(session_exit(start_session("S", 0)) == 1);
    status_has("Refused");
    assert(strchr(events(), 'l') == NULL);
    close(fd);

    if (old_run) setenv("TG_RUN_ROOT", saved_run, 1);
    else unsetenv("TG_RUN_ROOT");
    if (old_data) setenv("TG_DATA_DIR", saved_data, 1);
    else unsetenv("TG_DATA_DIR");

    snprintf(conf, sizeof conf, "rm -rf '%s'", root);
    assert(system(conf) == 0);
}

static void claim_while_running_refused(void) {
    g_stop = 0;
    const pid_t pid = start_session("S", 0);
    until_events("jl");
    const pid_t other = fork();
    if (other == 0) {
        const char *why = "";
        _exit(fpvos_radio_claim(&why) == 0 ? 2 : (strcmp(why, "fpvOS already runs") ? 3 : 0));
    }
    int st;
    assert(waitpid(other, &st, 0) == other && WIFEXITED(st) && WEXITSTATUS(st) == 0);
    kill(pid, SIGTERM);
    assert(session_exit(pid) == 0);
}

static void leave_file_ends_session(void) {
    g_stop = 0;
    char leave[240];
    assert(fpvos_run_file(leave, sizeof leave, TG_FPVOS_LEAVE_FILE) == 0);
    close(open(leave, O_WRONLY | O_CREAT, 0644));
    const pid_t pid = start_session("S", 0);
    until_events("jl");
    /* The old file was for an earlier session: several polls later this one still runs */
    usleep(1000000);
    assert(!strcmp(events(), "jl"));
    assert(!has(TG_FPVOS_LEAVE_FILE));
    assert(waitpid(pid, NULL, WNOHANG) == 0);
    close(open(leave, O_WRONLY | O_CREAT, 0644));
    until_events("jls");
    assert(session_exit(pid) == 0);
    assert(!has(TG_FPVOS_LEAVE_FILE));
}

static void malformed_move_treated_as_lost(void) {
    g_stop = 0;
    const pid_t pid = start_session("B", 0);
    until_events("jlsjl");
    assert(noted_channel() == 15);
    kill(pid, SIGTERM);
    assert(session_exit(pid) == 0);
}

/* A move file of an earlier session, and a receiver that says it moved without writing one */
static void stale_move_not_followed(void) {
    char move[240];
    assert(fpvos_run_file(move, sizeof move, TG_FPVOS_MOVE_FILE) == 0);
    FILE *f = fopen(move, "w");
    assert(f && fputs("24\n", f) >= 0 && fclose(f) == 0);
    g_stop = 0;
    const pid_t pid = start_session("X", 0);
    until_events("jlsjl");
    assert(noted_channel() == 15);
    kill(pid, SIGTERM);
    assert(session_exit(pid) == 0);
    assert(!strcmp(events(), "jlsjls"));
    assert(!has(TG_FPVOS_MOVE_FILE));
}

static void pair_mode_uses_bind_once(void) {
    g_stop = 0;
    const pid_t pid = start_session("LS", 1);
    until_events("blsjl");
    kill(pid, SIGTERM);
    assert(session_exit(pid) == 0);
    assert(!strcmp(events(), "blsjls"));
    assert(!has(TG_FPVOS_RADIO_FILE));
    assert(!locked());
}

static void supervisor_sigkill_stocks_radio(void) {
    g_stop = 0;
    const pid_t pid = start_session("S", 0);
    until_events("jl");
    kill(pid, SIGKILL);
    int st;
    assert(waitpid(pid, &st, 0) == pid && WIFSIGNALED(st));
    until_events("jls");
    for (int i = 0; i < 500 && locked(); i++) usleep(10000);
    assert(!locked());
    wait_radio_clear();
}

static void clean_stop_clears_home_status(void) {
    char status[240];
    assert(fpvos_run_file(status, sizeof status, TG_HOME_STATUS) == 0);
    close(open(status, O_WRONLY | O_CREAT, 0644));
    g_stop = 0;
    const pid_t pid = start_session("S", 0);
    until_events("jl");
    kill(pid, SIGTERM);
    assert(session_exit(pid) == 0);
    assert(access(status, F_OK) != 0);
}

int main(int argc, char **argv) {
    signal(SIGALRM, on_alarm);
    alarm(170);
    signal(SIGTERM, on_signal);
    if (argc > 1 && !strcmp(argv[1], "join")) {
        assert(!strcmp(argv[2], "--session"));
        unsetenv("TEST_BIND");
        for (int i = 3; argv[i]; i++)
            if (!strcmp(argv[i], "--bind")) setenv("TEST_BIND", "1", 1);
        return receiver();
    }

    char root[] = "/tmp/fpvos_cmd_XXXXXX", conf[280];
    assert(mkdtemp(root));
    setenv("TG_RUN_ROOT", root, 1);
    setenv("TG_DATA_DIR", root, 1);
    snprintf(conf, sizeof conf, "%s/" TG_FPVOS_CONF_FILE, root);
    FILE *cf = fopen(conf, "w");
    assert(cf && fputs("channel=15\n", cf) >= 0 && fclose(cf) == 0);

    g_stock_rc = 0;
    every_restart_exit_stocks_on_clean_child();
    crash_restart_then_clean_stop();
    killed_while_stopping_supervisor_stocks();
    four_failures_give_up_and_stock();
    radio_never_loaded_no_supervisor_stock();
    stock_restore_failure_surfaces();
    refused_start_surfaces_status();
    claim_while_running_refused();
    leave_file_ends_session();
    malformed_move_treated_as_lost();
    stale_move_not_followed();
    pair_mode_uses_bind_once();
    supervisor_sigkill_stocks_radio();
    clean_stop_clears_home_status();

    snprintf(conf, sizeof conf, "rm -rf '%s'", root);
    assert(system(conf) == 0);
    puts("fpvos_session_cmd_exhaustive_test: OK");
    return 0;
}