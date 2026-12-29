/*
 * fpvos_osd_link_harness.h — helpers for host tests of the UI socket (fpvos_osd_link.h).
 *
 * Datagram checks on the wire follow fpvos_osd_link.h (what fpvos_view sends).
 * These tests cover the sender only; the receiver, preload/osd_feed.c, is not covered here.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef FPVOS_OSD_LINK_HARNESS_H
#define FPVOS_OSD_LINK_HARNESS_H

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <assert.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "fpvos_osd_link.h"
#include "tg_fpvos_contract.h"

#define OSD_LINK_SUFFIX "/fpvos/" TG_OSD_UI_SOCKET_FILE
#define OSD_SUN_PATH_MAX (sizeof((struct sockaddr_un){0}.sun_path))
#define OSD_TEST_DEADLINE_SEC 120u

typedef struct {
    char     root[96];
    char     dir[112];
    char     path[OSD_SUN_PATH_MAX];
    int      in;
    fpvos_osd_link link;
} osd_link_fixture;

static inline void osd_test_timeout_fire(int sig) {
    (void)sig;
    fprintf(stderr, "fpvos_osd_link test: deadline exceeded\n");
    _exit(2);
}

static inline void osd_test_arm_deadline(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = osd_test_timeout_fire;
    sigaction(SIGALRM, &sa, NULL);
    alarm(OSD_TEST_DEADLINE_SEC);
}

static inline void osd_assert_short_datagram(ssize_t n, const fpvos_osd_msg *m, uint32_t type) {
    assert(n == (ssize_t)FPVOS_OSD_HEADER);
    assert(m->magic == FPVOS_OSD_MAGIC);
    assert(m->type == type);
}

static inline void osd_assert_screen_datagram(ssize_t n, const fpvos_osd_msg *m) {
    assert(n == (ssize_t)sizeof(fpvos_osd_msg));
    assert(m->magic == FPVOS_OSD_MAGIC);
    assert(m->type == FPVOS_OSD_SCREEN);
}

static inline void osd_link_zero(fpvos_osd_link *l) {
    memset(l, 0, sizeof *l);
    l->fd = -1;
}

static inline void osd_fixture_root(osd_link_fixture *f) {
    snprintf(f->root, sizeof f->root, "/tmp/fpvos_lk_%d_XXXXXX", (int)getpid());
    if (!mkdtemp(f->root)) {
        perror("mkdtemp");
        _exit(1);
    }
    snprintf(f->dir, sizeof f->dir, "%s/fpvos", f->root);
    if (mkdir(f->dir, 0700) != 0) {
        perror("mkdir fpvos");
        _exit(1);
    }
    const size_t rlen = strlen(f->root);
    const size_t slen = strlen(OSD_LINK_SUFFIX);
    if (rlen + slen >= sizeof f->path) {
        fprintf(stderr, "osd fixture root too long\n");
        _exit(1);
    }
    memcpy(f->path, f->root, rlen);
    memcpy(f->path + rlen, OSD_LINK_SUFFIX, slen + 1u);
    f->in = -1;
    osd_link_zero(&f->link);
}

static inline void osd_fixture_listen(osd_link_fixture *f) {
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    const size_t plen = strlen(f->path);
    if (plen >= sizeof a.sun_path) {
        fprintf(stderr, "osd path too long for bind\n");
        _exit(1);
    }
    memcpy(a.sun_path, f->path, plen + 1u);
    f->in = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (f->in < 0 || bind(f->in, (struct sockaddr *)&a, sizeof a) != 0) {
        perror("bind osd.sock");
        _exit(1);
    }
}

static inline void osd_fixture_drop_listener(osd_link_fixture *f) {
    if (f->in >= 0) {
        close(f->in);
        f->in = -1;
    }
    (void)unlink(f->path);
}

static inline void osd_fixture_cleanup(osd_link_fixture *f) {
    osd_fixture_drop_listener(f);
    rmdir(f->dir);
    rmdir(f->root);
}

static inline ssize_t osd_fixture_recv(osd_link_fixture *f, fpvos_osd_msg *m) {
    return recv(f->in, m, sizeof *m, MSG_DONTWAIT);
}

static inline void osd_drain(osd_link_fixture *f) {
    fpvos_osd_msg junk;
    while (osd_fixture_recv(f, &junk) > 0)
        ;
}

/* After a close with no screen before: the header does not say whether a BYE comes then, and the preload ignores one */
static inline void osd_assert_only_bye(osd_link_fixture *f) {
    fpvos_osd_msg m;
    ssize_t n;
    while ((n = osd_fixture_recv(f, &m)) >= 0)
        osd_assert_short_datagram(n, &m, FPVOS_OSD_BYE);
}

static inline size_t osd_max_run_root_bytes(void) {
    const size_t cap = sizeof(((struct sockaddr_un *)0)->sun_path);
    const size_t suffix = strlen(OSD_LINK_SUFFIX);
    return suffix + 1u < cap ? cap - suffix - 1u : 0u;
}

static inline void osd_make_screen(ar8030_osd_screen *s, int tag) {
    memset(s, 0, sizeof *s);
    for (int r = 0; r < AR8030_OSD_ROWS; r++)
        for (int c = 0; c < AR8030_OSD_COLS; c++) {
            s->cell[r][c] = (uint8_t)('A' + (tag + r + c) % 26);
            s->attr[r][c] = (uint8_t)((tag + r * 3 + c * 5) & 255);
        }
}

#endif /* FPVOS_OSD_LINK_HARNESS_H */