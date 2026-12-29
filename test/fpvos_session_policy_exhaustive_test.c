/*
 * fpvos_session_policy_exhaustive_test.c — fpvos_session_again() and fpvos_session_channel()
 * expectations from fpvos_session.h and docs/architecture.md (no golden vectors from session.c).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#undef NDEBUG
#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "fpvos_session.h"

static void on_alarm(int s) {
    (void)s;
    fputs("fpvos_session_policy_exhaustive_test: timed out\n", stderr);
    _exit(124);
}

static int again_expect(int fails_before, int code, int64_t ran_ms, int expect_again, int expect_fails_after) {
    fpvos_session_policy p = { .fails = fails_before };
    const int got = fpvos_session_again(&p, code, ran_ms);
    return got == expect_again && p.fails == expect_fails_after;
}

static void again_terminal(void) {
    assert(again_expect(0, FPVOS_END_STOPPED, 0, 0, 0));
    assert(again_expect(0, FPVOS_END_SCREEN, 1, 0, 0));
    assert(again_expect(3, FPVOS_END_STOPPED, 99999, 0, 3));
    /* nobody measures the temperatures: the transmitter stays off, however long the receiver ran */
    assert(again_expect(0, FPVOS_END_NO_TEMPS, 0, 0, 0));
    assert(again_expect(0, FPVOS_END_NO_TEMPS, FPVOS_SESSION_STEADY_MS, 0, 0));
}

static void again_air_paths_reset_fails(void) {
    static const int codes[] = { FPVOS_END_NO_AIR_UNIT, FPVOS_END_PAIRING, FPVOS_END_LOST,
                                 FPVOS_END_SETTING, FPVOS_END_NO_MODE, FPVOS_END_MOVED };
    for (size_t i = 0; i < sizeof codes / sizeof codes[0]; i++) {
        assert(again_expect(FPVOS_SESSION_FAILS, codes[i], 0, 1, 0));
        assert(again_expect(2, codes[i], FPVOS_SESSION_STEADY_MS - 1, 1, 0));
    }
}

static void again_failure_budget(void) {
    /* Default branch: transient radio/receiver faults count toward FPVOS_SESSION_FAILS. */
    assert(again_expect(0, FPVOS_END_RADIO, 0, 1, 1));
    assert(again_expect(1, -SIGSEGV, 1000, 1, 2));
    assert(again_expect(2, FPVOS_END_STREAM, 5000, 1, 3));
    assert(again_expect(3, FPVOS_END_RADIO, 0, 0, 4));

    assert(again_expect(0, 19, 0, 1, 1));       /* below FPVOS_END_RADIO */
    assert(again_expect(0, FPVOS_END_NO_TEMPS + 1, 0, 1, 1)); /* above known ends */
    assert(again_expect(0, -1, 0, 1, 1));       /* waitpid error from supervisor */
}

static void again_steady_clears_fail_counter(void) {
    fpvos_session_policy p = { .fails = FPVOS_SESSION_FAILS - 1 };
    assert(fpvos_session_again(&p, FPVOS_END_STREAM, FPVOS_SESSION_STEADY_MS));
    assert(p.fails == 0);
    assert(fpvos_session_again(&p, FPVOS_END_STREAM, FPVOS_SESSION_STEADY_MS - 1));
    assert(p.fails == 1);

    p.fails = FPVOS_SESSION_FAILS - 1;
    assert(fpvos_session_again(&p, -SIGKILL, FPVOS_SESSION_STEADY_MS));
    assert(p.fails == 0);
}

static void channel_move_and_hunt(void) {
    fpvos_session_place p = { 15, 15, -1 };

    fpvos_session_channel(&p, FPVOS_END_LOST, -1);
    assert(p.now == 15 && p.away == -1);

    fpvos_session_channel(&p, FPVOS_END_MOVED, 24);
    assert(p.now == 24 && p.away == 24);

    fpvos_session_channel(&p, FPVOS_END_RADIO, -1);
    assert(p.now == 24 && p.away == 24);

    fpvos_session_channel(&p, FPVOS_END_NO_AIR_UNIT, -1);
    assert(p.now == 15 && p.away == 24);

    fpvos_session_channel(&p, FPVOS_END_NO_AIR_UNIT, -1);
    assert(p.now == 24);

    fpvos_session_channel(&p, FPVOS_END_MOVED, 15);
    assert(p.now == 15 && p.away == -1);

    fpvos_session_channel(&p, FPVOS_END_NO_AIR_UNIT, -1);
    assert(p.now == 15);

    fpvos_session_channel(&p, FPVOS_END_MOVED, 23);
    assert(p.now == 23 && p.away == 23);
    fpvos_session_channel(&p, FPVOS_END_NO_AIR_UNIT, -1);
    assert(p.now == 15);
}

static void channel_no_hunt_without_away(void) {
    fpvos_session_place p = { 15, 15, -1 };
    for (int i = 0; i < 10; i++) {
        fpvos_session_channel(&p, FPVOS_END_NO_AIR_UNIT, -1);
        assert(p.now == 15 && p.away == -1);
    }
    fpvos_session_channel(&p, FPVOS_END_PAIRING, -1);
    assert(p.now == 15);
}

static void lock_held_semantics(void) {
    char dir[] = "/tmp/fpvos_pol_XXXXXX", path[320], cmd[384];
    assert(mkdtemp(dir));
    snprintf(path, sizeof path, "%s/x.lock", dir);
    const int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    assert(fd >= 0);
    assert(!fpvos_lock_held(path));
    assert(flock(fd, LOCK_EX | LOCK_NB) == 0);
    assert(fpvos_lock_held(path));
    close(fd);
    assert(!fpvos_lock_held(path));
    assert(!fpvos_lock_held("/tmp/definitely_missing_lock_fpvos_session_policy"));
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
    assert(system(cmd) == 0);
}

int main(void) {
    signal(SIGALRM, on_alarm);
    alarm(110);
    again_terminal();
    again_air_paths_reset_fails();
    again_failure_budget();
    again_steady_clears_fail_counter();
    channel_move_and_hunt();
    channel_no_hunt_without_away();
    lock_held_semantics();
    puts("fpvos_session_policy_exhaustive_test: OK");
    return 0;
}