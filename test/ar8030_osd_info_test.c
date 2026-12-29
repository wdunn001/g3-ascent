/*
 * ar8030_osd_info_test.c — FE A5 type 0x50 info reassembly, CRC gate, and key=value parsing.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "ar8030_osd.h"
#include "ar8030_osd_util.h"
#include "fpvos_video.h"

static void test_info_cam_and_flags(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    static const char body[] =
        "cam_ctrl=rotate,scene,ev,wb,wb_lock,sat,contrast,sharpness,3dnr,focus\n"
        "maxexp=1\nantiflicker=1\npwr400=1\n"
        "run=9a0fe001\n"
        "model=Test\x01Unit\n"
        "radiofw=stock\n"
        "modes=1280x720@60\n"
        "4x3=960x720@60\n"
        "720p90=1\n1080p120=1\n";
    uint8_t frame[512];
    const size_t blen = sizeof body - 1u;
    const size_t all = test_info_frame_build(frame, sizeof frame, body, blen);
    assert(all > 0u);
    assert(ar8030_osd_push(&p, frame, all) == 0);
    assert(p.air.models == 1u && p.air.infos == 1u);
    assert(p.air.run == 0x9a0fe001u);
    assert(!strcmp(p.air.model, "Test?Unit"));
    assert(p.air.has == (AR8030_CAM_ROTATE | AR8030_CAM_SCENE | AR8030_CAM_EV | AR8030_CAM_WB | AR8030_CAM_WB_LOCK |
                         AR8030_CAM_SAT | AR8030_CAM_CONTRAST | AR8030_CAM_SHARPNESS | AR8030_CAM_3DNR | AR8030_CAM_FOCUS |
                         AR8030_AIR_MAXEXP | AR8030_AIR_FLICKER | AR8030_AIR_PWR400 | AR8030_AIR_STOCK_RADIO));
    assert(p.air.videos_listed == 1);
    static const char k_wide[] = "1280x720@60";
    static const char k_narrow[] = "960x720@60";
    const uint32_t wide = fpvos_video_list(k_wide, k_wide + sizeof k_wide - 1u);
    const uint32_t narrow = fpvos_video_list(k_narrow, k_narrow + sizeof k_narrow - 1u);
    assert(p.air.videos == (wide | narrow));
}

static void test_info_unlisted_and_keys(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    static const char body[] = "model=Ascent Lite\n50fps=1\n";
    uint8_t frame[256];
    const size_t all = test_info_frame_build(frame, sizeof frame, body, sizeof body - 1u);
    assert(ar8030_osd_push(&p, frame, all) == 0);
    assert((p.air.has & AR8030_CAM_UNLISTED) == AR8030_CAM_UNLISTED);
    assert(p.air.videos_listed == 0);
    assert(p.air.videos == fpvos_video_need(FPVOS_VIDEO_50));
    static const char body2[] = "model=BETAFPV P1 Air\n";
    const size_t all2 = test_info_frame_build(frame, sizeof frame, body2, sizeof body2 - 1u);
    assert(all2 > 0u);
    assert(ar8030_osd_push(&p, frame, all2) == 0);
    assert(!(p.air.has & AR8030_CAM_UNLISTED));
}

static void test_info_strips_camlock(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    static const char body[] = "strips=3/7\ncamlock=12.5\nmodel=x\n";
    uint8_t frame[256];
    const size_t all = test_info_frame_build(frame, sizeof frame, body, sizeof body - 1u);
    assert(ar8030_osd_push(&p, frame, all) == 0);
    assert(p.air.strips_now == 3u && p.air.strips == 7u);
    assert(p.air.camlock > 12.4f && p.air.camlock < 12.6f);
    static const char bad[] = "strips=0/4\nstrips=9/1\nstrips=12/34\nmodel=x\n";
    const size_t all_bad = test_info_frame_build(frame, sizeof frame, bad, sizeof bad - 1u);
    assert(all_bad > 0u);
    ar8030_osd_init(&p);
    assert(ar8030_osd_push(&p, frame, all_bad) == 0);
    assert(p.air.strips_now == 0u && p.air.strips == 0u);
}

static void test_info_fragments_and_crc(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    static const char body[] = "model=Frag\nrun=deadbeef\n";
    uint8_t frame[256];
    const size_t all = test_info_frame_build(frame, sizeof frame, body, sizeof body - 1u);
    for (size_t chunk = 1u; chunk <= 37u; chunk += 3u) {
        ar8030_osd_init(&p);
        for (size_t at = 0u; at < all; at += chunk) {
            const size_t take = all - at < chunk ? all - at : chunk;
            assert(ar8030_osd_push(&p, frame + at, take) == 0);
        }
        assert(p.air.models == 1u && !strcmp(p.air.model, "Frag") && p.air.run == 0xdeadbeefu);
    }
    ar8030_osd_init(&p);
    assert(test_info_frame_build(frame, sizeof frame, body, sizeof body - 1u) > 0u);
    frame[20] ^= 1u;
    assert(ar8030_osd_push(&p, frame, all) == 0);
    assert(p.air.models == 0u); /* bad CRC ignored */
}

/* The air unit's radio fills its packets from a byte stream: the next message's header is cut anywhere, behind other bytes. */
static void test_info_header_split(void) {
    static const char body[] = "model=Split\n";
    static const uint8_t junk[9] = { 0x11, 0xfe, 0x22, 0xfe, 0xa5, 0x33, 0x44, 0xfe, 0x00 };
    uint8_t frame[128], first[sizeof junk + sizeof frame];
    const size_t all = test_info_frame_build(frame, sizeof frame, body, sizeof body - 1u);
    assert(all > 0u);
    for (size_t before = 0u; before <= 9u; before += 9u) {
        for (size_t cut = 1u; cut < all; cut++) {
            ar8030_osd_parser p;
            ar8030_osd_init(&p);
            memcpy(first, junk, before);
            memcpy(first + before, frame, cut);
            assert(ar8030_osd_push(&p, first, before + cut) == 0);
            assert(ar8030_osd_push(&p, frame + cut, all - cut) == 0);
            assert(p.air.models == 1u && !strcmp(p.air.model, "Split"));
        }
    }
}

static void test_info_oversize_and_reset(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    uint8_t frame[AR8030_INFO_MAX + 64];
    memset(frame, 'a', sizeof frame);
    const size_t plen = AR8030_INFO_MAX + 1u; /* reassembled frame is plen+11 bytes (> INFO_MAX) */
    test_fe_a5_hdr(frame, 1u, plen, 0x50u);
    frame[2] = (uint8_t)(frame[3] + frame[4] + frame[5]);
    assert(ar8030_osd_push(&p, frame, plen + 11u) == 0);
    assert(p.air.models == 0u && p.info_len == 0u);
    static const char body_ok[] = "model=ok\n";
    const size_t all = test_info_frame_build(frame, sizeof frame, body_ok, sizeof body_ok - 1u);
    assert(all > 1u);
    assert(ar8030_osd_push(&p, frame, all - 1u) == 0);
    assert(p.air.models == 0u && p.info_len > 0u);
    /* New FE A5 header at start of next chunk abandons partial buffer. */
    uint8_t restart[64];
    memcpy(restart, frame, all);
    assert(ar8030_osd_push(&p, restart, all) == 0);
    assert(p.air.models == 1u && !strcmp(p.air.model, "ok"));
}

/* The longest one it takes, and one a byte longer: that one is dropped, and what comes behind it still counts. */
static void test_info_exact_limit(void) {
    static const char k_model[] = "model=Max\n";
    static char body[AR8030_INFO_MAX];
    static uint8_t frame[AR8030_INFO_MAX + 128];
    memset(body, 'x', sizeof body);
    memcpy(body, k_model, sizeof k_model - 1u);
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    size_t all = test_info_frame_build(frame, sizeof frame, body, AR8030_INFO_MAX - 12u);
    assert(all == AR8030_INFO_MAX);
    assert(ar8030_osd_push(&p, frame, all) == 0);
    assert(p.air.models == 1u && !strcmp(p.air.model, "Max"));

    ar8030_osd_init(&p);
    all = test_info_frame_build(frame, sizeof frame, body, AR8030_INFO_MAX - 11u);
    assert(all == AR8030_INFO_MAX + 1u);
    const size_t more = test_info_frame_build(frame + all, sizeof frame - all, "model=Next\n", 11u);
    assert(more > 0u);
    assert(ar8030_osd_push(&p, frame, all + more) == 0);
    assert(p.air.models == 1u && !strcmp(p.air.model, "Next"));
}

/* An oversize header that is cut anywhere takes nothing of the message right behind it. */
static void test_info_oversize_header_split(void) {
    uint8_t wire[7 + 64];
    test_fe_a5_hdr(wire, 1u, AR8030_INFO_MAX, 0x50u);
    const size_t all = 7u + test_info_frame_build(wire + 7, sizeof wire - 7u, "model=Behind\n", 13u);
    assert(all > 7u);
    for (size_t cut = 1u; cut < all; cut++) {
        ar8030_osd_parser p;
        ar8030_osd_init(&p);
        assert(ar8030_osd_push(&p, wire, cut) == 0);
        assert(ar8030_osd_push(&p, wire + cut, all - cut) == 0);
        assert(p.air.models == 1u && !strcmp(p.air.model, "Behind"));
    }
}

static void test_info_model_bound(void) {
    ar8030_osd_parser p;
    ar8030_osd_init(&p);
    char line[80];
    memset(line, 'M', sizeof line - 2u);
    line[sizeof line - 2u] = '\n';
    line[sizeof line - 1u] = 0;
    memcpy(line, "model=", 6u);
    uint8_t frame[256];
    const size_t all = test_info_frame_build(frame, sizeof frame, line, strlen(line));
    assert(ar8030_osd_push(&p, frame, all) == 0);
    assert(strlen(p.air.model) == 31u);
    for (size_t i = 0u; i < 31u; i++) assert(p.air.model[i] == 'M');
    assert(p.air.model[31] == 0);
}

int main(void) {
    test_info_cam_and_flags();
    test_info_unlisted_and_keys();
    test_info_strips_camlock();
    test_info_fragments_and_crc();
    test_info_header_split();
    test_info_oversize_and_reset();
    test_info_exact_limit();
    test_info_oversize_header_split();
    test_info_model_bound();
    printf("ar8030_osd_info_test: OK\n");
    return 0;
}
