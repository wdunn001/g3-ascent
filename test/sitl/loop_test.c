/* loop_test.c: the loop closed. SPDX-License-Identifier: AGPL-3.0-or-later */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "air/radio.h"
#include "air/unit.h"
#include "chan.h"
#include "gog/gog.h"
#include "gog/host.h"
#include "posix.h"

static void show(const char *what) {
    const air_radio_state *a = air_radio_look();
    const gog_state *g = gog_look();
    printf("%8.3f %s: air %s %d MHz MCS %d, %u bursts, %u again, replies %u, bad %u, none %u, at %.1f us, %.0f Hz | goggles rate %d door2 %d fires %u at %u hdBm, jobs", (double)sim_now() / 1e12, what,
           a->connected ? "linked" : "alone", a->mhz, a->mcs, a->bursts, a->resent, a->replies, a->replies_bad, a->no_reply, a->reply_at_us, a->reply_hz, g->rate, g->door2, g->fires, g->tx_dbm2);
    for (int i = 0; i < 16; i++) printf(" %u", g->jobs[i]);
    printf(" power %u %u %u %u step %u %u %u %u\n", g->power[0], g->power[1], g->power[2], g->power[3], g->step[0], g->step[1], g->step[2], g->step[3]);
    fflush(stdout);
}
static uint32_t g_same, g_other, g_none;
static void picture(const uint8_t *au, size_t n, uint64_t captured) {
    uint32_t k = 0;
    (void)captured;
    const air_picture *p = air_picture_number(au, n, &k) ? NULL : air_unit_picture(k);
    if (!p) g_none++;
    else if (p->hash == air_picture_hash(au, n)) g_same++;
    else g_other++;
}
static void *script(void *unused) {
    (void)unused;
    chan_usual();
    gog_on_picture = picture;
    air_unit_on();
    sim_sleep(AIR_BOOT + SIM_S);
    gog_host_start(15, atoi(getenv("MOST") ? getenv("MOST") : "5"), 1, getenv("MORE"));
    air_unit_key(1);
    sim_sleep(500 * SIM_MS);
    air_unit_key(0);
    for (int i = 0; i < atoi(getenv("SECS") ? getenv("SECS") : "10"); i++) {
        sim_sleep(SIM_S);
        show("loop");
        const air_unit_state *u = air_unit_look();
        printf("         unit: encoded %u keys %u asked %u, %dx%d@%d %d kbps, full %u, lost %u, starts %u | same %u other %u none %u\n", u->encoded, u->keys, u->keys_asked, u->w, u->h, u->fps, u->kbps, u->full, u->bus_lost, u->starts, g_same, g_other, g_none);
    }
    gog_host_stop();
    sim_sleep(4 * SIM_S);
    printf("host %d, status %d\n", sh_running(SIM_GOGGLE_HOST), sh_status(SIM_GOGGLE_HOST));
    sim_stop();
    return NULL;
}
int main(void) {
    char root[300];
    setvbuf(stdout, NULL, _IOLBF, 0);
    snprintf(root, sizeof root, "%s/sitl-goggles", getenv("SITL_TMP") ? getenv("SITL_TMP") : "/tmp");
    gog_host_files(root);
    snprintf(root, sizeof root, "%s/sitl-air", getenv("SITL_TMP") ? getenv("SITL_TMP") : "/tmp");
    air_unit_files(root);
    air_radio_send = chan_down, air_radio_hear = chan_hear;
    sim_spawn(SIM_WORLD, "script", script, NULL);
    sim_run(100 * SIM_S);
    return 0;
}
