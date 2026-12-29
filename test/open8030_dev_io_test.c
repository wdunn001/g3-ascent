/*
 * open8030_dev_io_test.c — air-command queue, UL build, video damage, pair persistence.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "ar8030_tx.h"
#include "open8030_dev.h"
#include "open8030_dev_test_util.h"

static const uint8_t k_local[4] = { 0x01, 0x02, 0x03, 0x04 };
static const uint8_t k_peer[4]  = { 0xaa, 0xbb, 0xcc, 0xdd };

static void connect_fsm(open8030_dev_fsm *fsm) {
    uint8_t ob[200];
    open8030_dev_init(fsm, k_local, 7u, 0);
    open8030_dev_set_peer(fsm, k_peer);
    size_t ob_len = o8030_ap_full_outband(1u, 7u, 0x01u, k_peer, k_local, 0u, ob);
    open8030_mac_packet dl = { .outband = ob, .outband_len = (uint8_t)ob_len };
    open8030_dev_on_mac(fsm, &dl, 1000u);
    assert(fsm->state == OPEN8030_DEV_CONNECTED);
    /* Consume auto-queued START_VID */
    uint8_t mac[144];
    assert(open8030_dev_build_next_ul(fsm, mac, sizeof mac, NULL) > 0);
}

static void test_queue_air_cmd(void) {
    open8030_dev_fsm fsm;
    open8030_mac_packet pkt;
    connect_fsm(&fsm);
    static const uint8_t pay1[1] = { 0x55u };
    assert(open8030_dev_queue_air_cmd(NULL, AR8030_CMD_POWER, NULL, 0u) == -1);
    assert(open8030_dev_queue_air_cmd(&fsm, AR8030_CMD_POWER, pay1, sizeof pay1) == 0);

    for (uint8_t i = 0u; i < (uint8_t)(OPEN8030_DEV_CMD_Q_LEN - 1u); i++) {
        assert(open8030_dev_queue_air_cmd(&fsm, AR8030_CMD_KEYFRAME, NULL, 0u) == 0);
    }
    assert(open8030_dev_queue_air_cmd(&fsm, AR8030_CMD_KEYFRAME, NULL, 0u) == -2);

    uint8_t max_payload[36];
    uint8_t over_payload[37];
    memset(max_payload, 0xee, sizeof max_payload);
    memset(over_payload, 0xee, sizeof over_payload);
    fsm.cmd_head = fsm.cmd_tail;
    assert(open8030_dev_queue_air_cmd(&fsm, AR8030_CMD_POWER, max_payload, sizeof max_payload) == 0);
    assert(open8030_dev_queue_air_cmd(&fsm, AR8030_CMD_POWER, over_payload, sizeof over_payload) == -3);

    uint8_t big[40];
    memset(big, 0xee, sizeof big);
    fsm.cmd_head = fsm.cmd_tail;
    assert(open8030_dev_queue_air_cmd(&fsm, AR8030_CMD_POWER, big, sizeof big) == -3);

    fsm.cmd_head = fsm.cmd_tail;
    fsm.tx_seq   = 253u;
    fsm.cmd_seq  = 254u;
    for (int r = 0; r < 4; r++) {
        assert(open8030_dev_queue_air_cmd(&fsm, AR8030_CMD_KEYFRAME, NULL, 0u) == 0);
    }
    for (int r = 0; r < 4; r++) {
        uint8_t mac[144];
        assert(open8030_dev_build_next_ul(&fsm, mac, sizeof mac, NULL) > 0);
        assert(open8030_mac_parse(mac, sizeof mac, &pkt) == 0);
        assert(pkt.payload_count == 1u);
        assert(pkt.payloads[0].data[3] == (uint8_t)(254u + (uint8_t)r));
        assert(pkt.seq == (uint8_t)(253u + (uint8_t)r));
    }

    fsm.cmd_head = 250u;
    fsm.cmd_tail = 250u;
    for (uint8_t i = 0u; i < OPEN8030_DEV_CMD_Q_LEN; i++) {
        assert(open8030_dev_queue_air_cmd(&fsm, AR8030_CMD_STRIPS, &i, 1u) == 0);
    }
    assert(open8030_dev_queue_air_cmd(&fsm, AR8030_CMD_KEYFRAME, NULL, 0u) == -2);
    for (uint8_t i = 0u; i < OPEN8030_DEV_CMD_Q_LEN; i++) {
        uint8_t mac[144];
        assert(open8030_dev_build_next_ul(&fsm, mac, sizeof mac, NULL) > 0);
        assert(open8030_mac_parse(mac, sizeof mac, &pkt) == 0 && pkt.payload_count == 1u);
        assert(pkt.payloads[0].data[6] == AR8030_CMD_STRIPS && pkt.payloads[0].data[7] == i); /* first in, first out */
    }
    assert(fsm.cmd_head == fsm.cmd_tail);
}

static void test_build_next_ul_syms_only(void) {
    open8030_dev_fsm fsm;
    static ar8030_cf syms[AR8030_UL_DATA_SYMBOLS * AR8030_UL_TONES];
    uint8_t raw[AR8030_LDPC_K / 8];
    open8030_mac_packet pkt;
    connect_fsm(&fsm);
    fsm.cmd_head = fsm.cmd_tail;
    assert(open8030_dev_queue_air_cmd(&fsm, AR8030_CMD_KEYFRAME, NULL, 0u) == 0);
    const uint8_t seq = fsm.tx_seq;
    const int n = open8030_dev_build_next_ul(&fsm, NULL, 0u, syms);
    assert(n > 0);
    assert(ar8030_ul_demod_dev_frame(syms, raw, &pkt, NULL) == 0);
    assert(pkt.wire_len == (size_t)n && pkt.seq == seq && fsm.tx_seq == (uint8_t)(seq + 1u));
    assert(pkt.payload_count == 1u && pkt.payloads[0].data[6] == AR8030_CMD_KEYFRAME);
    assert(fsm.cmd_head == fsm.cmd_tail);
}

static void test_build_next_ul_encode_failure_keeps_cmd(void) {
    open8030_dev_fsm fsm;
    uint8_t mac[144];
    connect_fsm(&fsm);
    fsm.cmd_head = fsm.cmd_tail;
    assert(open8030_dev_queue_air_cmd(&fsm, AR8030_CMD_KEYFRAME, NULL, 0u) == 0);
    uint8_t tx_before = fsm.tx_seq;
    assert(open8030_dev_build_next_ul(&fsm, mac, 4u, NULL) == -2);
    assert(fsm.cmd_head - fsm.cmd_tail == 1u);
    assert(fsm.tx_seq == tx_before);
    assert(fsm.tx_reports == 1u); /* prior connect_fsm drain; failed encode must not bump tx_reports */
    uint64_t rep_before = fsm.tx_reports;
    assert(open8030_dev_build_next_ul(&fsm, mac, 4u, NULL) == -2);
    assert(fsm.tx_reports == rep_before);
    assert(open8030_dev_build_next_ul(&fsm, mac, sizeof mac, NULL) > 0);
    assert(fsm.cmd_head == fsm.cmd_tail);
    open8030_mac_packet pkt;
    assert(open8030_mac_parse(mac, sizeof mac, &pkt) == 0);
    assert(pkt.payload_count == 1u);
    assert(pkt.payloads[0].data[6] == AR8030_CMD_KEYFRAME);
}

static void test_build_next_ul_syms_encode_failure_keeps_cmd(void) {
    open8030_dev_fsm fsm;
    static ar8030_cf syms[AR8030_UL_DATA_SYMBOLS * AR8030_UL_TONES];
    connect_fsm(&fsm);
    fsm.cmd_head = fsm.cmd_tail;
    assert(open8030_dev_queue_air_cmd(&fsm, AR8030_CMD_KEYFRAME, NULL, 0u) == 0);
    uint8_t idx = fsm.cmd_tail % OPEN8030_DEV_CMD_Q_LEN;
    fsm.cmd_q[idx].len = 200u; /* exceeds open8030_encode_dev_packet payload limit */
    uint8_t tx_before = fsm.tx_seq;
    assert(open8030_dev_build_next_ul(&fsm, NULL, 0u, syms) == -3);
    assert(fsm.cmd_head - fsm.cmd_tail == 1u);
    assert(fsm.tx_seq == tx_before);
}

static void test_build_next_ul_reports(void) {
    open8030_dev_fsm fsm;
    uint8_t mac[144];
    open8030_mac_packet pkt;

    open8030_dev_init(&fsm, k_local, 2u, 1);
    assert(open8030_dev_build_next_ul(NULL, mac, sizeof mac, NULL) == -1);
    assert(open8030_dev_build_next_ul(&fsm, NULL, 0u, NULL) == -2);
    assert(fsm.tx_reports == 0u);
    assert(fsm.tx_seq == 0u);

    open8030_dev_init(&fsm, k_local, 2u, 1);
    assert(open8030_dev_build_next_ul(&fsm, mac, 0u, NULL) == -2);
    assert(open8030_dev_build_next_ul(&fsm, mac, sizeof mac, NULL) > 0);
    assert(open8030_mac_parse(mac, sizeof mac, &pkt) == 0);
    assert((pkt.outband[4] & 0x40u) != 0u);

    open8030_dev_set_peer(&fsm, k_peer);
    assert(open8030_dev_build_next_ul(&fsm, mac, sizeof mac, NULL) > 0);
    assert(open8030_mac_parse(mac, sizeof mac, &pkt) == 0);
    assert((pkt.outband[4] & 0x03u) == 1u);
    assert((pkt.outband[4] & 0x3cu) == (uint8_t)(OPEN8030_SLOT_UNASSIGNED << 2));

    connect_fsm(&fsm);
    assert(open8030_dev_build_next_ul(&fsm, mac, sizeof mac, NULL) > 0);
    assert(open8030_mac_parse(mac, sizeof mac, &pkt) == 0);
    assert((pkt.outband[4] & 0x03u) == 3u);
    assert(pkt.payload_count == 0u);

    fsm.cmd_head = fsm.cmd_tail;
    assert(open8030_dev_queue_air_cmd(&fsm, AR8030_CMD_KEYFRAME, NULL, 0u) == 0);
    fsm.state = OPEN8030_DEV_ACQUIRING;
    assert(open8030_dev_build_next_ul(&fsm, mac, sizeof mac, NULL) > 0);
    assert(fsm.cmd_head != fsm.cmd_tail);
}

static void test_video_damage(void) {
    open8030_dev_fsm fsm;
    open8030_dev_init(&fsm, k_local, 0u, 0);
    open8030_dev_on_video_damage(&fsm, 100u);
    assert(fsm.keyframe_reqs == 0u);

    connect_fsm(&fsm);
    open8030_dev_on_video_damage(&fsm, 10000u);
    assert(fsm.keyframe_reqs == 1u);
    open8030_dev_on_video_damage(&fsm, 10000u + 149999u);
    assert(fsm.keyframe_reqs == 1u);
    open8030_dev_on_video_damage(&fsm, 10000u + 150000u);
    assert(fsm.keyframe_reqs == 2u);

    open8030_dev_on_video_damage(NULL, 0u);
}

static void test_save_load_pair(void) {
    static const char *path = "/tmp/fpvos_open8030_dev_io_pair.conf";
    open8030_dev_fsm fsm;
    connect_fsm(&fsm);

    assert(open8030_dev_save_pair(NULL, path) == -1);
    assert(open8030_dev_save_pair(&fsm, "") == -1);
    assert(open8030_dev_save_pair(&fsm, "/proc/version") == -2);
    assert(open8030_dev_save_pair(&fsm, path) == 0);

    open8030_dev_fsm loaded;
    const uint8_t z[4] = { 0 };
    open8030_dev_init(&loaded, z, 0u, 1);
    assert(open8030_dev_load_pair(NULL, path) == -1);
    assert(open8030_dev_load_pair(&loaded, "") == -1);
    assert(open8030_dev_load_pair(&loaded, "/nonexistent/fpvos_pair.conf") == -2);
    assert(open8030_dev_load_pair(&loaded, path) == 0);
    assert(memcmp(loaded.local_id, k_local, 4u) == 0);
    assert(loaded.have_peer && memcmp(loaded.peer_id, k_peer, 4u) == 0);
    assert(loaded.channel == 7u);
    assert(loaded.state == OPEN8030_DEV_ACQUIRING);

    FILE *f = fopen(path, "w");
    assert(f);
    fprintf(f, "local_id=01020304\n");
    fprintf(f, "have_peer=0\n");
    fprintf(f, "peer_id=aabbccdd\n");
    fprintf(f, "channel=99\n");
    fclose(f);
    open8030_dev_init(&loaded, z, 0u, 0);
    assert(open8030_dev_load_pair(&loaded, path) == 0);
    assert(loaded.channel == 0u);
    assert(loaded.have_peer == 0);
    assert(loaded.state == OPEN8030_DEV_SCANNING);

    static const char *bad = "/tmp/fpvos_open8030_dev_io_pair_bad.conf";
    f = fopen(bad, "w");
    assert(f);
    fprintf(f, "local_id=01020304\n");
    fprintf(f, "have_peer=1\n");
    fprintf(f, "channel=3\n");
    fclose(f);
    open8030_dev_init(&loaded, k_local, 5u, 0);
    open8030_dev_set_peer(&loaded, k_peer);
    open8030_dev_fsm before = loaded;
    assert(open8030_dev_load_pair(&loaded, bad) == -3);
    assert(memcmp(&loaded, &before, sizeof loaded) == 0);

    f = fopen(bad, "w");
    assert(f);
    fprintf(f, "local_id=12zzzzzz\n");
    fprintf(f, "have_peer=0\n");
    fprintf(f, "peer_id=aabbccdd\n");
    fprintf(f, "channel=3\n");
    fclose(f);
    open8030_dev_init(&loaded, k_local, 5u, 0);
    open8030_dev_set_peer(&loaded, k_peer);
    before = loaded;
    assert(open8030_dev_load_pair(&loaded, bad) == -3);
    assert(memcmp(&loaded, &before, sizeof loaded) == 0);

    f = fopen(bad, "w");
    assert(f);
    fprintf(f, "local_id=01020304\n");
    fprintf(f, "have_peer=0\n");
    fprintf(f, "peer_id=1234567\n");
    fprintf(f, "channel=3\n");
    fclose(f);
    open8030_dev_init(&loaded, k_local, 5u, 0);
    open8030_dev_set_peer(&loaded, k_peer);
    before = loaded;
    assert(open8030_dev_load_pair(&loaded, bad) == -3);
    assert(memcmp(&loaded, &before, sizeof loaded) == 0);

    f = fopen(bad, "w");
    assert(f);
    fprintf(f, "local_id=01020304\n");
    fprintf(f, "have_peer=1\n");
    fprintf(f, "peer_id=aabbccddee\n");
    fprintf(f, "channel=3\n");
    fclose(f);
    open8030_dev_init(&loaded, k_local, 5u, 0);
    open8030_dev_set_peer(&loaded, k_peer);
    before = loaded;
    assert(open8030_dev_load_pair(&loaded, bad) == -3);
    assert(memcmp(&loaded, &before, sizeof loaded) == 0);

    f = fopen(bad, "w");
    assert(f);
    fprintf(f, "local_id=01020304zz\n");
    fprintf(f, "have_peer=0\n");
    fprintf(f, "peer_id=aabbccdd\n");
    fprintf(f, "channel=3\n");
    fclose(f);
    open8030_dev_init(&loaded, k_local, 5u, 0);
    open8030_dev_set_peer(&loaded, k_peer);
    before = loaded;
    assert(open8030_dev_load_pair(&loaded, bad) == -3);
    assert(memcmp(&loaded, &before, sizeof loaded) == 0);
}

int main(void) {
    test_queue_air_cmd();
    test_build_next_ul_encode_failure_keeps_cmd();
    test_build_next_ul_syms_encode_failure_keeps_cmd();
    test_build_next_ul_syms_only();
    test_build_next_ul_reports();
    test_video_damage();
    test_save_load_pair();
    printf("open8030_dev_io_test: queue, UL, keyframe, persistence OK\n");
    return 0;
}
