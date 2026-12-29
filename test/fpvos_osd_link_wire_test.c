/*
 * fpvos_osd_link_wire_test.c — on-wire layout and datagram-shape rules (osd_feed.c:54-55).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#undef NDEBUG
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "fpvos_osd_link_harness.h"

static void test_layout(void) {
    _Static_assert(sizeof(fpvos_osd_msg) == FPVOS_OSD_HEADER + AR8030_OSD_ROWS * AR8030_OSD_COLS * 2u, "screen payload size");
    assert(offsetof(fpvos_osd_msg, magic) == 0u);
    assert(offsetof(fpvos_osd_msg, type) == 4u);
    assert(offsetof(fpvos_osd_msg, kbps) == 8u);
    assert(offsetof(fpvos_osd_msg, quality) == 12u);
    assert(offsetof(fpvos_osd_msg, cell) == FPVOS_OSD_HEADER);
    assert(FPVOS_OSD_MAGIC == 0x32534f46u);
    assert(FPVOS_OSD_LOST_MS == 3000);
}

static void test_open_target_path(void) {
    osd_link_fixture f;
    osd_fixture_root(&f);
    const size_t max = osd_max_run_root_bytes();
    char root[160];
    memset(root, 'r', max);
    root[max] = '\0';
    assert(fpvos_osd_link_open(&f.link, root) == 0);
    const size_t rlen = strlen(root);
    assert(rlen + strlen(OSD_LINK_SUFFIX) < OSD_SUN_PATH_MAX);
    assert(strncmp(f.link.to.sun_path, root, rlen) == 0);
    assert(strcmp(f.link.to.sun_path + rlen, OSD_LINK_SUFFIX) == 0);
    fpvos_osd_link_close(&f.link);
    osd_fixture_cleanup(&f);
}

static void test_attr_page_mask(void) {
    osd_link_fixture f;
    osd_fixture_root(&f);
    osd_fixture_listen(&f);
    assert(fpvos_osd_link_open(&f.link, f.root) == 0);

    ar8030_osd_screen s;
    osd_make_screen(&s, 7);
    fpvos_osd_link_screen(&f.link, &s);
    fpvos_osd_msg got;
    ssize_t n = osd_fixture_recv(&f, &got);
    osd_assert_screen_datagram(n, &got);
    for (int r = 0; r < AR8030_OSD_ROWS; r++)
        for (int c = 0; c < AR8030_OSD_COLS; c++) {
            assert(got.cell[r][c] == s.cell[r][c]);
            assert(got.page[r][c] == (s.attr[r][c] & 3u));
        }
    fpvos_osd_link_close(&f.link);
    osd_fixture_cleanup(&f);
}

static void test_short_message_fields(void) {
    osd_link_fixture f;
    osd_fixture_root(&f);
    osd_fixture_listen(&f);
    assert(fpvos_osd_link_open(&f.link, f.root) == 0);

    assert(fpvos_osd_link_say(&f.link, -7, 2000000000) == 1);
    assert(fpvos_osd_link_armed(&f.link, 1) == 1);
    assert(fpvos_osd_link_say(&f.link, 4, -900) == 1);

    fpvos_osd_msg m;
    ssize_t n = osd_fixture_recv(&f, &m);
    osd_assert_short_datagram(n, &m, m.type);
    assert(m.type == FPVOS_OSD_SAY && m.kbps == -7 && m.quality == 2000000000);

    n = osd_fixture_recv(&f, &m);
    osd_assert_short_datagram(n, &m, m.type);
    assert(m.type == FPVOS_OSD_ARMED && m.kbps == 1 && m.quality == 0);

    n = osd_fixture_recv(&f, &m);
    osd_assert_short_datagram(n, &m, m.type);
    assert(m.type == FPVOS_OSD_SAY && m.kbps == 4 && m.quality == -900);

    fpvos_osd_link_close(&f.link);
    osd_fixture_cleanup(&f);
}

static void test_alive_after_screen(void) {
    osd_link_fixture f;
    osd_fixture_root(&f);
    osd_fixture_listen(&f);
    assert(fpvos_osd_link_open(&f.link, f.root) == 0);
    ar8030_osd_screen s;
    osd_make_screen(&s, 1);

    assert(fpvos_osd_link_tick(&f.link, 5000, 99) == 0);
    assert(osd_fixture_recv(&f, &(fpvos_osd_msg){0}) < 0);

    fpvos_osd_link_screen(&f.link, &s);
    fpvos_osd_msg m;
    ssize_t n = osd_fixture_recv(&f, &m);
    osd_assert_screen_datagram(n, &m);

    assert(fpvos_osd_link_tick(&f.link, -123456, 0) == 1);
    n = osd_fixture_recv(&f, &m);
    osd_assert_short_datagram(n, &m, m.type);
    assert(m.type == FPVOS_OSD_ALIVE && m.kbps == -123456 && m.quality == 0);
    assert(n == (ssize_t)FPVOS_OSD_HEADER);

    fpvos_osd_link_close(&f.link);
    osd_fixture_cleanup(&f);
}

static void test_screen_dedup_and_resend(void) {
    osd_link_fixture f;
    osd_fixture_root(&f);
    osd_fixture_listen(&f);
    assert(fpvos_osd_link_open(&f.link, f.root) == 0);
    ar8030_osd_screen s;
    osd_make_screen(&s, 3);
    fpvos_osd_msg m;

    fpvos_osd_link_screen(&f.link, &s);
    assert(osd_fixture_recv(&f, &m) == (ssize_t)sizeof m);
    fpvos_osd_link_screen(&f.link, &s);
    assert(osd_fixture_recv(&f, &m) < 0);

    s.cell[0][0]++;
    fpvos_osd_link_screen(&f.link, &s);
    assert(osd_fixture_recv(&f, &m) == (ssize_t)sizeof m && m.cell[0][0] == s.cell[0][0]);

    struct timespec ts = { .tv_sec = 1, .tv_nsec = 100000000 };
    assert(nanosleep(&ts, NULL) == 0);
    fpvos_osd_link_screen(&f.link, &s);
    assert(osd_fixture_recv(&f, &m) == (ssize_t)sizeof m);

    fpvos_osd_link_close(&f.link);
    osd_fixture_cleanup(&f);
}

/* Preload ignores datagrams shorter than FPVOS_OSD_HEADER or with a bad magic. */
static void test_malformed_datagram_rules(void) {
    osd_link_fixture f;
    osd_fixture_root(&f);
    osd_fixture_listen(&f);

    int junk = socket(AF_UNIX, SOCK_DGRAM, 0);
    assert(junk >= 0);
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    memcpy(a.sun_path, f.path, strlen(f.path) + 1u);

    uint8_t short_pkt[3] = { 0x11, 0x22, 0x33 };
    assert(sendto(junk, short_pkt, sizeof short_pkt, 0, (struct sockaddr *)&a, sizeof a) > 0);

    uint8_t bad_magic[FPVOS_OSD_HEADER];
    memset(bad_magic, 0, sizeof bad_magic);
    memcpy(bad_magic, "BAD!", 4);
    bad_magic[4] = (uint8_t)FPVOS_OSD_SCREEN;
    assert(sendto(junk, bad_magic, sizeof bad_magic, 0, (struct sockaddr *)&a, sizeof a) > 0);
    close(junk);

    assert(fpvos_osd_link_open(&f.link, f.root) == 0);
    ar8030_osd_screen s;
    osd_make_screen(&s, 20);
    fpvos_osd_link_screen(&f.link, &s);

    uint8_t raw[sizeof(fpvos_osd_msg)];
    ssize_t n = recv(f.in, raw, sizeof raw, MSG_DONTWAIT);
    assert(n == 3);

    n = recv(f.in, raw, sizeof raw, MSG_DONTWAIT);
    assert(n == (ssize_t)FPVOS_OSD_HEADER);
    assert(((const fpvos_osd_msg *)raw)->magic != FPVOS_OSD_MAGIC);

    fpvos_osd_msg got;
    n = osd_fixture_recv(&f, &got);
    osd_assert_screen_datagram(n, &got);

    fpvos_osd_link_close(&f.link);
    osd_fixture_cleanup(&f);
}

static void test_wire_sizes_on_socket(void) {
    osd_link_fixture f;
    osd_fixture_root(&f);
    osd_fixture_listen(&f);
    assert(fpvos_osd_link_open(&f.link, f.root) == 0);
    ar8030_osd_screen s;
    osd_make_screen(&s, 11);
    fpvos_osd_link_screen(&f.link, &s);

    uint8_t raw[sizeof(fpvos_osd_msg) + 64];
    ssize_t n = recv(f.in, raw, sizeof raw, MSG_DONTWAIT);
    assert(n == (ssize_t)sizeof(fpvos_osd_msg));

    assert(fpvos_osd_link_tick(&f.link, 1, 2) == 1);
    n = recv(f.in, raw, sizeof raw, MSG_DONTWAIT);
    assert(n == (ssize_t)FPVOS_OSD_HEADER);

    fpvos_osd_link_close(&f.link);
    n = recv(f.in, raw, sizeof raw, MSG_DONTWAIT);
    assert(n == (ssize_t)FPVOS_OSD_HEADER);
    fpvos_osd_msg *bye = (fpvos_osd_msg *)raw;
    assert(bye->type == FPVOS_OSD_BYE && bye->magic == FPVOS_OSD_MAGIC);

    osd_fixture_cleanup(&f);
}

int main(void) {
    osd_test_arm_deadline();
    test_layout();
    test_open_target_path();
    test_attr_page_mask();
    test_short_message_fields();
    test_alive_after_screen();
    test_screen_dedup_and_resend();
    test_malformed_datagram_rules();
    test_wire_sizes_on_socket();
    printf("fpvos_osd_link_wire_test: ok\n");
    return 0;
}