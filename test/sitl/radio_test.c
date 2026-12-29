/*
 * radio_test.c: the air unit's radio alone, Open8030 over its register model, against a ground made of fpvos_link.h: it boots, is on the
 * air, takes a login, moves its symbol 0 to its own, and sends again what no reply confirmed.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#undef NDEBUG
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "air/radio.h"
#include "fpvos_link.h"

static fpvos_link g_ground;
static air_burst g_last;
static uint32_t g_beacons, g_packets, g_bad;
static int g_mute, g_done;

static void heard(const air_burst *b) {
    g_last = *b;
    for (int h = 0; h < 2; h++) {
        uint8_t raw[SITL_BLOCK_MOST];
        const int size = sitl_dl_bytes(b->mhz, b->mcs), len = b->block[h][0] << 8 | b->block[h][1];
        assert(len <= size - 7);
        memcpy(raw, b->block[h] + 5, (size_t)size - 7u);
        open8030_mac_packet p;
        if (open8030_mac_parse(raw, (size_t)len, &p) != 0) { g_bad++; continue; }
        g_packets++;
        if (p.outband_len > 12 && !p.payload_count) g_beacons++;
        fpvos_link_heard(&g_ground, &p);
    }
}

static void hear(sim_t from, uint32_t khz, int n, ar8030_cf *x) {
    (void)from;
    static ar8030_ci16 wave[FPVOS_REPLY_OUT_SAMPLES];
    uint8_t mac[FPVOS_REPLY_PACKET_MAX], ctl[7], bits[FPVOS_REPLY_SYMBOLS * FPVOS_REPLY_TONES];
    assert(khz >= 4900000);
    uint8_t seq;
    const size_t len = g_mute ? 0u : fpvos_link_next(&g_ground, &seq, mac, ctl);
    if (!len) return;
    assert(fpvos_reply_bits(seq, ctl, mac, len, bits) == 0);
    fpvos_reply_wave(fpvos_reply_identity(g_ground.air), bits, 700.0, 300.0f, wave, FPVOS_REPLY_OUT_SAMPLES);
    for (int i = 0; i < (int)FPVOS_REPLY_OUT_SAMPLES && i + 1000 < n; i++) x[i + 1000] = (ar8030_cf){ wave[i].i, wave[i].q };
}

static void *script(void *unused) {
    (void)unused;
    const uint8_t me[4] = { 0x31, 0x41, 0x59, 0x26 };
    fpvos_link_init(&g_ground, me, 15, 0, 1);
    air_radio_start();
    sim_sleep(2 * SIM_S);
    const air_radio_state *s = air_radio_look();
    printf("idle: %u bursts, %d MHz MCS %d, %u kHz, %d dBm, id %02x, %u beacons, %u bad packets\n", s->bursts, s->mhz, s->mcs, s->khz, s->dbm, g_last.id, g_beacons, g_bad);
    assert(s->bursts > 300 && s->mhz == 5 && s->mcs == 0 && g_last.id == 0 && g_beacons > 500 && g_bad == 0);
    /* SET 4: the host lets this ground in */
    uint8_t f[18 + 402 + 1] = { 0xaa, 402 & 255, 402 >> 8, 0, 0, 2, 0, 0, 4, 0, 0, 0, 1 }, sum = 0xff;
    f[18 + 1] = 1;
    memcpy(f + 20, me, 4);
    for (int i = 0; i < 17; i++) sum ^= f[i];
    f[17] = sum, f[18 + 402] = 0xbb;
    air_radio_write(f, sizeof f);
    sim_sleep(2 * SIM_S);
    static uint8_t in[11000];
    for (size_t n; (n = air_radio_read(in, sizeof in)) > 0;) printf("bus: request %02x%02x%02x%02x, status %02x%02x%02x%02x, %zu bytes\n", in[5], in[6], in[7], in[8], in[13], in[14], in[15], in[16], n);
    s = air_radio_look();
    printf("linked %d: %u replies (%u bad, %u none), at %.0f us, %.0f Hz; ground: login %d, %u links; id %02x; resent %u\n", s->connected, s->replies, s->replies_bad, s->no_reply, s->reply_at_us, s->reply_hz,
           g_ground.login, g_ground.links, g_last.id, s->resent);
    assert(s->connected && g_last.id == fpvos_reply_identity(g_ground.air) && g_last.id && s->replies > 200);
    const uint32_t was = s->resent;
    g_mute = 1;
    sim_sleep(200 * SIM_MS);
    printf("mute: resent %u, retransmission off %u times\n", s->resent - was, air_radio_look()->retx_off);
    assert(s->resent > was);
    g_mute = 0;
    sim_sleep(SIM_S);
    assert(air_radio_look()->connected);
    /* The ground asks for 20 MHz: the air unit announces it, then does it */
    fpvos_link_ask_width(&g_ground, 4);
    sim_sleep(SIM_S);
    s = air_radio_look();
    printf("asked for 20 MHz: %d MHz MCS %d, linked %d\n", s->mhz, s->mcs, s->connected);
    assert(s->mhz == 20 && s->connected);
    fpvos_link_ask_rate(&g_ground, 6, 12);
    sim_sleep(SIM_S);
    s = air_radio_look();
    printf("asked for MCS 6: %d MHz MCS %d, %d dBm\n", s->mhz, s->mcs, s->dbm);
    assert(s->mcs == 6 && s->dbm <= 19);
    air_radio_off();
    g_done = 1;
    sim_stop();
    return NULL;
}

int main(void) {
    air_radio_send = heard;
    air_radio_hear = hear;
    sim_spawn(SIM_WORLD, "script", script, NULL);
    sim_run(20 * SIM_S);
    assert(g_done);
    printf("radio: ok\n");
    return 0;
}
