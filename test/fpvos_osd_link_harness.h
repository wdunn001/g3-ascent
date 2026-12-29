/*
 * fpvos_osd_link_harness.h — helpers for host tests of the UI socket (fpvos_osd_link.h).
 *
 * Acceptance rules match the preload thread in osd_feed.c: a datagram counts only
 * when it is at least FPVOS_OSD_HEADER bytes, carries FPVOS_OSD_MAGIC, and a full
 * screen is exactly sizeof(fpvos_osd_msg).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef FPVOS_OSD_LINK_HARNESS_H
#define FPVOS_OSD_LINK_HARNESS_H

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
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

typedef enum {
    OSD_PRELOAD_DROP_SHORT = 1,
    OSD_PRELOAD_DROP_MAGIC,
    OSD_PRELOAD_DROP_SCREEN_LEN,
    OSD_PRELOAD_DROP_TYPE,
    OSD_PRELOAD_ACCEPT_SHORT,
    OSD_PRELOAD_ACCEPT_SCREEN,
} osd_preload_verdict;

typedef struct {
    char     root[96];
    char     dir[112];
    char     path[OSD_SUN_PATH_MAX];
    int      in;
    fpvos_osd_link link;
} osd_link_fixture;

/* Rules copied from fpvos_osd_link.h and osd_feed.c, not from fpvos_osd_link.c. */
static inline osd_preload_verdict osd_preload_verdict_of(ssize_t n, const fpvos_osd_msg *m) {
    if (n < (ssize_t)FPVOS_OSD_HEADER)
        return OSD_PRELOAD_DROP_SHORT;
    if (m->magic != FPVOS_OSD_MAGIC)
        return OSD_PRELOAD_DROP_MAGIC;
    if (m->type == FPVOS_OSD_SCREEN) {
        if (n != (ssize_t)sizeof(fpvos_osd_msg))
            return OSD_PRELOAD_DROP_SCREEN_LEN;
        return OSD_PRELOAD_ACCEPT_SCREEN;
    }
    if (m->type == FPVOS_OSD_ALIVE || m->type == FPVOS_OSD_BYE || m->type == FPVOS_OSD_SAY || m->type == FPVOS_OSD_ARMED)
        return OSD_PRELOAD_ACCEPT_SHORT;
    return OSD_PRELOAD_DROP_TYPE;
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
    memset(&f->link, 0, sizeof f->link);
    f->link.fd = -1;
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

static inline size_t osd_max_run_root_bytes(void) {
    /* snprintf must fit in sun_path with a trailing NUL (struct sockaddr_un on Linux). */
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

static inline void osd_expect_preload_ok(ssize_t n, const fpvos_osd_msg *m, osd_preload_verdict want) {
    if (osd_preload_verdict_of(n, m) != want) {
        fprintf(stderr, "preload verdict mismatch: n=%zd type=%u magic=%#x\n", n, m->type, m->magic);
        _exit(1);
    }
}

#endif /* FPVOS_OSD_LINK_HARNESS_H */