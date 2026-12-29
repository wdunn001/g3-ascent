/*
 * open8030_dev_fsm_test.c — DEV FSM init, MAC/beacon inputs, link tick, state names.
 * The headers leave the choices marked "pinned" open: those checks record what the code does.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "ar8030_tx.h"
#include "open8030_dev.h"
#include "open8030_dev_test_util.h"

static const uint8_t k_local[4] = { 0x46, 0x50, 0x56, 0x03 };
static const uint8_t k_peer[4]  = { 0xaa, 0xbb, 0xcc, 0xdd };
static const uint8_t k_other[4] = { 0x11, 0x22, 0x33, 0x44 };

static void test_init_and_set_peer(void) {
    open8030_dev_fsm fsm;
    open8030_dev_init(NULL, k_local, 5u, 0); /* no crash */
    open8030_dev_init(&fsm, NULL, 99u, 0);
    assert(fsm.state == OPEN8030_DEV_SCANNING);
    assert(fsm.channel == 15u); /* pinned: invalid channel index clamps to 15 */
    assert(fsm.assigned_slot == OPEN8030_SLOT_UNASSIGNED);
    assert(fsm.want_pairing == 0);

    open8030_dev_init(&fsm, k_local, 41u, 1);
    assert(fsm.state == OPEN8030_DEV_PAIRING);
    assert(fsm.channel == 41u);
    open8030_dev_set_peer(NULL, k_peer);
    open8030_dev_set_peer(&fsm, NULL);
    open8030_dev_set_peer(&fsm, k_peer);
    assert(fsm.state == OPEN8030_DEV_ACQUIRING);
    assert(fsm.have_peer == 1);
    assert(fsm.want_pairing == 0);
    assert(memcmp(fsm.peer_id, k_peer, 4u) == 0);
}

static void test_beacon_tail_state_transitions(void) {
    open8030_dev_fsm fsm;
    uint8_t tail[40];
    memset(tail, 0, sizeof tail);
    tail[0] = 0x01u;

    open8030_dev_init(&fsm, k_local, 10u, 0);
    o8030_ap_ext_bytes(0x0cu, NULL, 0u, NULL, 0u, (const uint8_t(*)[4])&k_other, 1u, (const uint8_t[]){ 0x50u }, 1u,
                       tail + 16u, sizeof tail - 16u);
    open8030_dev_on_beacon_tail(&fsm, tail, sizeof tail, 1000u);
    assert(fsm.state == OPEN8030_DEV_SCANNING);
    assert(fsm.rx_beacons == 1u);

    /* want_pairing=1 normally starts in PAIRING; exercise SCANNING -> PAIRING (pinned). */
    open8030_dev_init(&fsm, k_local, 10u, 1);
    fsm.state = OPEN8030_DEV_SCANNING;
    open8030_dev_on_beacon_tail(&fsm, tail, sizeof tail, 2000u);
    assert(fsm.state == OPEN8030_DEV_PAIRING);

    memset(tail + 16u, 0, sizeof tail - 16u);
    o8030_ap_ext_bytes(0x04u, NULL, 0u, NULL, 0u, (const uint8_t(*)[4])&k_local, 1u, NULL, 0u,
                       tail + 16u, sizeof tail - 16u);
    open8030_dev_on_beacon_tail(&fsm, tail, sizeof tail, 3000u);
    assert(fsm.state == OPEN8030_DEV_ACQUIRING);
    assert(fsm.want_pairing == 0);

    open8030_dev_state st_before = fsm.state;
    uint64_t beacons_before = fsm.rx_beacons;
    uint64_t last_rx_before = fsm.last_rx_us;
    int want_pairing_before = fsm.want_pairing;
    open8030_dev_on_beacon_tail(NULL, tail, sizeof tail, 0u);
    open8030_dev_on_beacon_tail(&fsm, NULL, sizeof tail, 0u);
    open8030_dev_on_beacon_tail(&fsm, tail, 19u, 0u);
    assert(fsm.state == st_before);
    assert(fsm.rx_beacons == beacons_before);
    assert(fsm.last_rx_us == last_rx_before);
    assert(fsm.want_pairing == want_pairing_before);
}

/* The header wants a non-empty bitmap in an idle beacon. These blocks have no CRC: one of zeros is no sign of the AP. */
static void test_beacon_tail_of_zeros_is_none(void) {
    open8030_dev_fsm fsm;
    uint8_t tail[40];
    memset(tail, 0, sizeof tail);
    open8030_dev_init(&fsm, k_local, 10u, 1);
    fsm.state = OPEN8030_DEV_SCANNING;
    for (size_t n = 20u; n <= sizeof tail; n++) open8030_dev_on_beacon_tail(&fsm, tail, n, 1000u);
    assert(fsm.state == OPEN8030_DEV_SCANNING && fsm.rx_beacons == 0u && fsm.last_rx_us == 0u);

    open8030_dev_set_peer(&fsm, k_peer);
    fsm.state = OPEN8030_DEV_CONNECTED;
    const size_t ext = o8030_ap_ext_bytes(0x04u, NULL, 0u, NULL, 0u, (const uint8_t(*)[4])&k_local, 1u, NULL, 0u,
                                          tail + 16u, sizeof tail - 16u);
    open8030_dev_on_beacon_tail(&fsm, tail, 16u + ext, 1000000u);
    assert(fsm.last_rx_us == 1000000u && fsm.rx_beacons == 1u);
    memset(tail, 0, sizeof tail);
    open8030_dev_on_beacon_tail(&fsm, tail, sizeof tail, 2000000u);
    assert(fsm.last_rx_us == 1000000u && fsm.rx_beacons == 1u);
    open8030_dev_tick(&fsm, 2500001u);
    assert(fsm.state == OPEN8030_DEV_ACQUIRING);
}

static open8030_mac_packet mac_pkt(uint8_t *ob, size_t ob_len) {
    open8030_mac_packet pkt;
    memset(&pkt, 0, sizeof pkt);
    pkt.outband     = ob;
    pkt.outband_len = (uint8_t)ob_len;
    return pkt;
}

static void test_on_mac_full_pair_connect(void) {
    open8030_dev_fsm fsm;
    uint8_t ob[200];
    uint8_t mac[144];
    open8030_mac_packet ul;
    open8030_mac_packet dl;

    open8030_dev_init(&fsm, k_local, 15u, 1);
    size_t ob_len = o8030_ap_full_outband(1u, 20u, 0x00u, k_peer, k_local, 0u, ob);
    dl = mac_pkt(ob, ob_len);
    open8030_dev_on_mac(&fsm, &dl, 100u);
    assert(fsm.state == OPEN8030_DEV_ACQUIRING);
    assert(fsm.channel == 20u);

    ob_len = o8030_ap_full_outband(2u, 20u, 0x28u, k_peer, k_local, 0u, ob);
    dl = mac_pkt(ob, ob_len);
    open8030_dev_on_mac(&fsm, &dl, 200u);
    assert(fsm.state == OPEN8030_DEV_CONNECTED);
    assert(fsm.assigned_slot == 3u); /* lowest set bit in 0x28 */

    uint8_t pending = (uint8_t)(fsm.cmd_head - fsm.cmd_tail);
    assert(pending == 1u); /* START_VID */
    assert(open8030_dev_build_next_ul(&fsm, mac, sizeof mac, NULL) > 0);
    assert(open8030_mac_parse(mac, sizeof mac, &ul) == 0);
    assert(ul.payload_count == 1u);
    assert(ul.payloads[0].data[6] == AR8030_CMD_START_VID);

    ob_len = o8030_ap_full_outband(3u, 20u, 0x04u, k_peer, k_local, 0u, ob);
    dl = mac_pkt(ob, ob_len);
    open8030_dev_on_mac(&fsm, &dl, 300u);
    assert(fsm.state == OPEN8030_DEV_CONNECTED);
    assert(fsm.cmd_head - fsm.cmd_tail == 0u); /* no duplicate START_VID */
}

static void test_on_mac_peer_mismatch_and_compact(void) {
    open8030_dev_fsm fsm;
    uint8_t ob[200];
    open8030_mac_packet dl;
    open8030_dev_init(&fsm, k_local, 5u, 0);
    open8030_dev_set_peer(&fsm, k_peer);

    size_t ob_len = o8030_ap_full_outband(1u, 5u, 0x01u, k_other, NULL, 0u, ob);
    dl = mac_pkt(ob, ob_len);
    open8030_dev_on_mac(&fsm, &dl, 1000u);
    assert(fsm.state == OPEN8030_DEV_ACQUIRING);

    ob_len = o8030_ap_full_outband(2u, 5u, 0x02u, k_peer, NULL, 0u, ob);
    dl = mac_pkt(ob, ob_len);
    open8030_dev_on_mac(&fsm, &dl, 2000u);
    assert(fsm.state == OPEN8030_DEV_CONNECTED);
    assert(fsm.assigned_slot == 1u); /* pinned: lowest set bit in slot bitmap */

    open8030_dev_init(&fsm, k_local, 5u, 0);
    open8030_dev_set_peer(&fsm, k_peer);
    assert(fsm.state == OPEN8030_DEV_ACQUIRING);
    uint8_t compact[6];
    uint64_t beacons0 = fsm.rx_beacons;

    o8030_ap_compact(1u, 0u, 0u, compact);
    dl = mac_pkt(compact, sizeof compact);
    open8030_dev_on_mac(&fsm, &dl, 3000u);
    assert(fsm.state == OPEN8030_DEV_ACQUIRING);
    assert(fsm.rx_beacons == beacons0 + 1u);

    o8030_ap_compact(2u, 1u, 0u, compact);
    dl = mac_pkt(compact, sizeof compact);
    open8030_dev_on_mac(&fsm, &dl, 3100u);
    assert(fsm.state == OPEN8030_DEV_ACQUIRING);
    assert(fsm.assigned_slot == OPEN8030_SLOT_UNASSIGNED);

    fsm.assigned_slot = 6u;
    o8030_ap_compact(3u, 2u, 1u, compact);
    dl = mac_pkt(compact, sizeof compact);
    open8030_dev_on_mac(&fsm, &dl, 3200u);
    assert(fsm.state == OPEN8030_DEV_CONNECTED);
    assert(fsm.assigned_slot == 6u);

    o8030_ap_compact(4u, 3u, 0u, compact);
    dl = mac_pkt(compact, sizeof compact);
    open8030_dev_on_mac(&fsm, &dl, 3300u);
    assert(fsm.state == OPEN8030_DEV_CONNECTED);

    open8030_dev_init(&fsm, k_local, 5u, 0);
    assert(!fsm.have_peer);
    o8030_ap_compact(5u, 3u, 1u, compact);
    dl = mac_pkt(compact, sizeof compact);
    open8030_dev_on_mac(&fsm, &dl, 3400u);
    assert(fsm.state == OPEN8030_DEV_SCANNING);

    o8030_ap_compact(6u, 2u, 0u, compact);
    compact[0] ^= 0xffu; /* bad CRC */
    dl = mac_pkt(compact, sizeof compact);
    beacons0 = fsm.rx_beacons;
    open8030_dev_on_mac(&fsm, &dl, 3500u);
    assert(fsm.rx_beacons == beacons0);
    assert(fsm.state == OPEN8030_DEV_SCANNING);

    uint64_t rx_mac_before = fsm.rx_mac_pkts;
    uint64_t rx_beacons_before = fsm.rx_beacons;
    uint64_t last_rx_before = fsm.last_rx_us;
    open8030_dev_on_mac(&fsm, NULL, 0u);
    assert(fsm.rx_mac_pkts == rx_mac_before);
    assert(fsm.rx_beacons == rx_beacons_before);
    assert(fsm.last_rx_us == last_rx_before);
    open8030_mac_packet empty = { 0 };
    open8030_dev_on_mac(&fsm, &empty, 5000u);
    assert(fsm.rx_mac_pkts == rx_mac_before + 1u);
    assert(fsm.rx_beacons == rx_beacons_before);
    assert(fsm.last_rx_us == last_rx_before);
}

static void test_tick_invalid_mac_does_not_refresh_link(void) {
    open8030_dev_fsm fsm;
    uint8_t garbage[6];
    open8030_dev_init(&fsm, k_local, 3u, 0);
    open8030_dev_set_peer(&fsm, k_peer);
    fsm.state         = OPEN8030_DEV_CONNECTED;
    fsm.assigned_slot = 2u;
    fsm.last_rx_us    = 1000000ull;

    memset(garbage, 0, sizeof garbage);
    garbage[0] = 0xffu; /* not a valid AP full or compact CRC */
    open8030_mac_packet dl = mac_pkt(garbage, sizeof garbage);
    const uint64_t refresh_us = fsm.last_rx_us + 2000000ull;
    open8030_dev_on_mac(&fsm, &dl, refresh_us);
    assert(fsm.last_rx_us == 1000000ull);
    open8030_dev_tick(&fsm, refresh_us);
    assert(fsm.state == OPEN8030_DEV_ACQUIRING);
    assert(fsm.assigned_slot == OPEN8030_SLOT_UNASSIGNED);
}

static void test_tick_link_timeout(void) {
    open8030_dev_fsm fsm;
    open8030_dev_init(&fsm, k_local, 3u, 0);
    open8030_dev_set_peer(&fsm, k_peer);
    fsm.state         = OPEN8030_DEV_CONNECTED;
    fsm.assigned_slot = 2u;
    fsm.last_rx_us    = 1000000ull;

    open8030_dev_tick(&fsm, fsm.last_rx_us);
    assert(fsm.state == OPEN8030_DEV_CONNECTED);
    open8030_dev_tick(&fsm, fsm.last_rx_us + 1500000ull);
    assert(fsm.state == OPEN8030_DEV_CONNECTED);
    open8030_dev_tick(&fsm, fsm.last_rx_us + 1500001ull);
    assert(fsm.state == OPEN8030_DEV_ACQUIRING);
    assert(fsm.assigned_slot == OPEN8030_SLOT_UNASSIGNED);

    open8030_dev_init(&fsm, k_local, 3u, 0);
    fsm.state      = OPEN8030_DEV_CONNECTED;
    fsm.have_peer  = 0;
    fsm.last_rx_us = 0ull;
    open8030_dev_tick(&fsm, 5000000ull);
    assert(fsm.state == OPEN8030_DEV_CONNECTED);

    fsm.last_rx_us = 100ull;
    open8030_dev_tick(&fsm, 2000000ull);
    assert(fsm.state == OPEN8030_DEV_SCANNING);

    fsm.state = OPEN8030_DEV_PAIRING;
    fsm.last_rx_us = 100ull;
    open8030_dev_tick(&fsm, 2000000ull);
    assert(fsm.state == OPEN8030_DEV_PAIRING);
}

/* Another AP's full control does not keep the link up, unless its list admits us: then it is ours at once. The compact
 * message carries no address, so any one keeps the link up. Another AP's full control still sets the channel and the list
 * kept; this test does not look at those. */
static void test_link_refresh_by_peer(void) {
    open8030_dev_fsm fsm;
    uint8_t ob[200];
    open8030_dev_init(&fsm, k_local, 5u, 0);
    open8030_dev_set_peer(&fsm, k_peer);

    size_t ob_len = o8030_ap_full_outband(1u, 5u, 0x01u, k_peer, NULL, 0u, ob);
    open8030_mac_packet dl = mac_pkt(ob, ob_len);
    open8030_dev_on_mac(&fsm, &dl, 1000u);
    assert(fsm.last_rx_us == 1000u);

    ob_len = o8030_ap_full_outband(2u, 5u, 0x01u, k_other, NULL, 0u, ob);
    dl = mac_pkt(ob, ob_len);
    open8030_dev_on_mac(&fsm, &dl, 2000u);
    assert(fsm.last_rx_us == 1000u);

    uint8_t compact[6];
    o8030_ap_compact(3u, 2u, 0u, compact);
    dl = mac_pkt(compact, sizeof compact);
    open8030_dev_on_mac(&fsm, &dl, 2500u);
    assert(fsm.last_rx_us == 2500u);

    open8030_dev_init(&fsm, k_local, 5u, 0);
    open8030_dev_set_peer(&fsm, k_peer);
    ob_len = o8030_ap_full_outband(4u, 5u, 0x04u, k_other, k_local, 0u, ob);
    dl = mac_pkt(ob, ob_len);
    open8030_dev_on_mac(&fsm, &dl, 3000u);
    assert(memcmp(fsm.peer_id, k_other, 4u) == 0);
    assert(fsm.state == OPEN8030_DEV_CONNECTED);
    assert(fsm.assigned_slot == 2u);
    assert(fsm.last_rx_us == 3000u);
}

/* Two APs that both admit us, in turn: each packet is from our peer, so the link stays up. */
static void test_two_admitting_aps(void) {
    open8030_dev_fsm fsm;
    uint8_t ob[200];
    open8030_dev_init(&fsm, k_local, 5u, 0);
    open8030_dev_set_peer(&fsm, k_peer);
    for (uint8_t i = 0u; i < 6u; i++) {
        const uint64_t now = 1000000u * (i + 1u);
        const size_t ob_len = o8030_ap_full_outband(i, 5u, 0x01u, i & 1u ? k_peer : k_other, k_local, 0u, ob);
        open8030_mac_packet dl = mac_pkt(ob, ob_len);
        open8030_dev_on_mac(&fsm, &dl, now);
        assert(fsm.state == OPEN8030_DEV_CONNECTED && fsm.last_rx_us == now);
        open8030_dev_tick(&fsm, now + 999999u);
        assert(fsm.state == OPEN8030_DEV_CONNECTED);
    }
}

/* The channel is an index into a table of OPEN8030_CHANNEL_COUNT: one behind it is not taken over. */
static void test_rx_channel_bounds(void) {
    open8030_dev_fsm fsm;
    uint8_t ob[200];
    static const uint8_t k_bad[] = { OPEN8030_CHANNEL_COUNT, 0xffu };
    open8030_dev_init(&fsm, k_local, 5u, 0);
    open8030_dev_set_peer(&fsm, k_peer);
    size_t ob_len = o8030_ap_full_outband(1u, OPEN8030_CHANNEL_COUNT - 1u, 0u, k_peer, NULL, 0u, ob);
    open8030_mac_packet dl = mac_pkt(ob, ob_len);
    open8030_dev_on_mac(&fsm, &dl, 1000u);
    assert(fsm.channel == OPEN8030_CHANNEL_COUNT - 1u);
    for (size_t i = 0u; i < sizeof k_bad; i++) {
        ob_len = o8030_ap_full_outband(2u, k_bad[i], 0u, k_peer, NULL, 0u, ob);
        dl = mac_pkt(ob, ob_len);
        open8030_dev_on_mac(&fsm, &dl, 2000u + i);
        assert(fsm.last_rx_us == 2000u + i && fsm.channel == OPEN8030_CHANNEL_COUNT - 1u);
    }
}

static void test_state_names(void) {
    assert(strcmp(open8030_dev_state_name(OPEN8030_DEV_SCANNING), "SCANNING") == 0);
    assert(strcmp(open8030_dev_state_name(OPEN8030_DEV_PAIRING), "PAIRING") == 0);
    assert(strcmp(open8030_dev_state_name(OPEN8030_DEV_ACQUIRING), "ACQUIRING") == 0);
    assert(strcmp(open8030_dev_state_name(OPEN8030_DEV_CONNECTED), "CONNECTED") == 0);
    assert(strcmp(open8030_dev_state_name((open8030_dev_state)99), "UNKNOWN") == 0);
}

int main(void) {
    test_init_and_set_peer();
    test_beacon_tail_state_transitions();
    test_beacon_tail_of_zeros_is_none();
    test_on_mac_full_pair_connect();
    test_on_mac_peer_mismatch_and_compact();
    test_tick_invalid_mac_does_not_refresh_link();
    test_tick_link_timeout();
    test_link_refresh_by_peer();
    test_two_admitting_aps();
    test_rx_channel_bounds();
    test_state_names();
    printf("open8030_dev_fsm_test: MAC/beacon/tick transitions OK\n");
    return 0;
}
