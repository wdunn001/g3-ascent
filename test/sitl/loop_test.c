/*
 * loop_test.c: the loop closed. Each scenario begins with an air unit and goggles that have never met, or have only just been paired, and
 * runs in a process of its own: loop_test <scenario>. Without one: their names.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "air/radio.h"
#include "air/unit.h"
#include "ar8030_osd.h"
#include "chan.h"
#include "fpvos_osd_link.h"
#include "gog/gog.h"
#include "gog/host.h"
#include "posix.h"

/* ---- what is seen ---- */

static struct {
    uint32_t shown, same, holes, other, unknown, missing, back, keys, last;
    sim_t    at, worst;                 /* the last picture came then; the longest time between two */
    int      w, h;
} g_pic;
static struct { uint32_t screens, right, torn, armed_msgs, said[64]; uint32_t draw; int armed, full; } g_ui;
static int g_failed, g_osd_rows, g_osd_cols;
static char *g_log;
static size_t g_log_n;

static void picture(const uint8_t *au, size_t n, uint64_t captured) {
    uint32_t k = 0;
    (void)captured;
    const air_picture *p = air_picture_number(au, n, &k) ? NULL : air_unit_picture(k);
    g_pic.shown++;
    if (g_pic.at && sim_now() - g_pic.at > g_pic.worst) g_pic.worst = sim_now() - g_pic.at;
    g_pic.at = sim_now();
    if (!p) { g_pic.unknown++; return; }
    if (p->hash == air_picture_hash(au, n)) g_pic.same++;
    else {
        /* A picture that lost slices for good is shown without them, by intent: the refresh fills in the rest. Nothing else may differ */
        const int lacks = air_picture_lacks(p, au, n);
        if (lacks > 0) g_pic.holes++; else g_pic.other++;
        printf("%9.3f      picture %u: %zu bytes of %u, %d of %d slices are not there\n", (double)sim_now() / 1e12, k, n, p->bytes, lacks, p->slices);
    }
    if (g_pic.last) {
        if (k <= g_pic.last) g_pic.back++;
        else g_pic.missing += k - g_pic.last - 1u;
    }
    g_pic.last = k, g_pic.keys += (uint32_t)p->key, g_pic.w = p->w, g_pic.h = p->h;
}
static void pictures_from_here(void) { const uint32_t last = g_pic.last; memset(&g_pic, 0, sizeof g_pic); g_pic.last = last, g_pic.at = sim_now(); }

static int ui(const void *msg, size_t n) {
    static fpvos_osd_msg m;
    memset(&m, 0, sizeof m);
    memcpy(&m, msg, n < sizeof m ? n : sizeof m);
    if (m.magic != FPVOS_OSD_MAGIC) { g_ui.torn++; return 1; }
    if (m.type == FPVOS_OSD_SAY && m.kbps >= 0 && m.kbps < 64) g_ui.said[m.kbps]++;
    if (m.type == FPVOS_OSD_ARMED) g_ui.armed_msgs++, g_ui.armed = m.kbps;
    if (m.type != FPVOS_OSD_SCREEN || !g_osd_rows) return 1;
    g_ui.screens++;
    /* which draw was it? */
    const uint32_t now = air_unit_look()->draws;
    for (uint32_t d = now; d && d + 60u > now; d--) {
        int right = 1;
        for (int r = 0; right && r < AR8030_OSD_ROWS; r++) {
            char want[AR8030_OSD_COLS + 1] = "";
            if (r < g_osd_rows) air_osd_text(d, r, g_osd_cols, want);
            for (int c = 0; right && c < AR8030_OSD_COLS; c++) {
                const uint8_t is = m.cell[r][c], should = r < g_osd_rows && c < g_osd_cols ? (uint8_t)want[c] : 0;
                right = should ? is == should : is == 0 || is == ' ';
            }
        }
        if (right) { g_ui.right++, g_ui.draw = d; return 1; }
    }
    g_ui.torn++;
    return 1;
}
static void line(sim_side side, const char *text) {
    const size_t n = strlen(text);
    if (side == SIM_WORLD || side == SIM_AIR_RADIO) return;
    if (!(g_log = realloc(g_log, g_log_n + n + 32))) abort();
    g_log_n += (size_t)sprintf(g_log + g_log_n, "%.6f %c %s\n", (double)sim_now() / 1e12, side == SIM_AIR_HOST ? 'A' : 'G', text);
}
static size_t mark(void) { return g_log_n; }
static int said(size_t from, const char *text) {
    int n = 0;
    if (g_log) for (const char *p = g_log + from; (p = strstr(p, text)); p++) n++;
    return n;
}

static void ok(int yes, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void ok(int yes, const char *fmt, ...) {
    va_list ap;
    printf("%9.3f %s ", (double)sim_now() / 1e12, yes ? "ok  " : "FAIL");
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    putchar('\n');
    if (!yes) g_failed++;
}
static void status(void) {
    const air_radio_state *a = air_radio_look();
    const gog_state *g = gog_look();
    const air_unit_state *u = air_unit_look();
    printf("%9.3f      air %s %d MHz MCS %d %d dBm, bursts %u, again %u, replies %u bad %u none %u, %.1f us %.0f Hz | goggles %s rate %d fires %u, steps down %u %u %u %u, power %u %u %u %u | encoder %dx%d@%d %d kbps, %u out, %u left out, asked %u | shown %u: %u same, %u with holes, %u other, %u unknown, %u missing, longest pause %.0f ms\n",
           (double)sim_now() / 1e12, a->connected ? "linked" : a->up ? "alone" : "off", a->mhz, a->mcs, a->dbm, a->bursts, a->resent, a->replies, a->replies_bad, a->no_reply, a->reply_at_us, a->reply_hz, g->running ? "run" : "off",
           g->rate, g->fires, g->step[0], g->step[1], g->step[2], g->step[3], g->power[0], g->power[1], g->power[2], g->power[3], u->w, u->h, u->fps, u->kbps, u->encoded, u->full, u->keys_asked, g_pic.shown, g_pic.same, g_pic.holes, g_pic.other, g_pic.unknown, g_pic.missing, (double)g_pic.worst / 1e9);
    fflush(stdout);
}
static void run(double seconds) {
    const sim_t end = sim_now() + (sim_t)(seconds * 1e12);
    while (sim_now() < end) {
        sim_sleep(end - sim_now() < SIM_S ? end - sim_now() : SIM_S);
        status();
    }
}
/* Until it is so, at most so long; how long it took, s, or -1 */
#define UNTIL(what, seconds) __extension__ ({ \
        const sim_t from_ = sim_now(), end_ = from_ + (sim_t)((seconds) * 1e12); \
        sim_t next_ = from_ + SIM_S; \
        while (!(what) && sim_now() < end_) { sim_sleep(5 * SIM_MS); if (sim_now() >= next_) status(), next_ += SIM_S; } \
        (what) ? (double)(sim_now() - from_) / 1e12 : -1.0; })
static int linked(void) { return air_radio_look()->connected; }
static int mhz(void) { return air_radio_look()->mhz; }
static int mcs(void) { return air_radio_look()->mcs; }

static gog_session g_with = { .channel = 15, .most_mhz = 20, .video = "1280x720@60" };

static void press(double seconds) { air_unit_key(1); sim_sleep((sim_t)(seconds * 1e12)); air_unit_key(0); }
/* The way everything begins: both are switched on, the key is pressed */
static void pair(void) {
    air_unit_on();
    sim_sleep(AIR_BOOT + SIM_S);
    g_with.pair = 1;
    gog_session_start(&g_with);
    sim_sleep(SIM_S);
    press(0.3);
    const double t = UNTIL(linked(), 12);
    ok(t >= 0, "paired and linked from nothing, %.2f s after the key", t);
    const double v = UNTIL(g_pic.same >= 10, 5);
    ok(v >= 0, "pictures %.2f s later", v);
    ok(UNTIL(said(0, "board: paired"), 5) >= 0, "the air unit's program says so too");
    g_with.pair = 0;
}
static void whole(const char *what) {
    ok(!g_pic.other && !g_pic.unknown && !g_pic.back, "%s: every picture shown is one that was encoded, byte for byte, in order: %u of %u, %u without a slice that was lost", what, g_pic.same, g_pic.shown, g_pic.holes);
}
/* After it all: does it still work? */
static void well(double seconds) {
    pictures_from_here();
    const uint32_t from = air_unit_look()->encoded;
    run(seconds);
    const uint32_t out = air_unit_look()->encoded - from;
    ok(out > 40u * seconds && g_pic.same + 6u >= out && g_pic.missing <= 2u, "all is well: %u encoded, %u shown, %u missing, longest pause %.0f ms", out, g_pic.same, g_pic.missing, (double)g_pic.worst / 1e9);
    whole("then");
}

/* ---- scenarios ---- */

static void s_pair(void) {
    char mine[100] = "", theirs[4096] = "";
    pair();
    well(3);
    const int a = gog_host_file("/data/tinkerglass/data/fpvos/pair", mine, sizeof mine), b = air_unit_file("/factory/user_cfg.json", theirs, sizeof theirs);
    ok(a > 0 && b > 0 && strstr(theirs, "bb_mac_addr_0"), "both have written the other one down: \"%.40s\"", mine);
    /* both off, and on again: no key */
    gog_session_stop();
    (void)UNTIL(!gog_session_look()->runs, 8);
    ok(!gog_session_look()->runs && gog_session_look()->code == 0, "the session ends when it is told to: %d", gog_session_look()->code);
    air_unit_off();
    sim_sleep(SIM_S);
    air_unit_on();
    sim_sleep(AIR_BOOT);
    gog_session_start(&g_with);
    const double t = UNTIL(linked(), 15);
    ok(t >= 0, "both switched on again: linked without a key %.2f s later", t);
    ok(UNTIL(g_pic.at > sim_now() - 100 * SIM_MS && g_pic.same, 5) >= 0, "and pictures");
    well(2);
}
/* A second air unit of another pilot, linked to its ground, is left alone: here only its beacon, by the pairing that is not asked for */
static void s_unpaired(void) {
    air_unit_on();
    sim_sleep(AIR_BOOT + SIM_S);
    gog_session_start(&g_with);
    run(6);
    ok(!linked() && !g_pic.shown, "without pairing there is no link");
    ok(gog_look()->spoke == 0, "and nothing was sent to it: %u transmissions, all but %u of them silence", gog_look()->fires, gog_look()->spoke);
}
static void s_wide(void) {
    g_with.most_mhz = 40;
    g_with.video = "1920x1080@60";
    pair();
    const double t = UNTIL(mhz() == 40, 12);
    ok(t >= 0, "40 MHz %.1f s after the link", t);
    ok(UNTIL(mcs() >= 8, 5) >= 0, "MCS %d there", mcs());
    whole("on the way up");
    well(4);
    ok(g_pic.w == 1920 && g_pic.h == 1080, "the mode asked for: %dx%d", g_pic.w, g_pic.h);
}
static void s_ten(void) {
    g_with.most_mhz = 10;
    pair();
    ok(UNTIL(mhz() == 10, 12) >= 0, "10 MHz, the most allowed");
    well(3);
}
/* Every air unit has its own settings (fpvos_unit.h). Pairing with one whose width is another program of the DSP's ends the receiver right after it
 * was taken; the next one must not wait for an air unit in pairing mode */
static void s_newcomer(void) {
    air_unit_on();
    sim_sleep(AIR_BOOT + SIM_S);
    g_with.pair = 1;
    gog_session_start(&g_with);
    sim_sleep(SIM_S);
    press(0.3);
    ok(UNTIL(linked(), 12) >= 0, "paired and linked");
    sim_sleep(1500 * SIM_MS);
    gog_session_width(10);
    const double again = UNTIL(gog_session_look()->starts == 2, 8);
    ok(again >= 0, "its settings come: the receiver begins anew, %d", gog_session_look()->code);
    const uint32_t was = g_pic.same;
    const double t = UNTIL(linked() && g_pic.same > was + 5u, 20);
    ok(t >= 0, "pictures again %.2f s later, without a key", t);
    ok(UNTIL(mhz() == 10, 12) >= 0, "10 MHz");
    well(2);
}
static void s_rates(void) {
    pair();
    ok(UNTIL(mhz() == 20 && mcs() >= 8, 12) >= 0, "20 MHz, MCS %d", mcs());
    /* flown away, 1.5 dB a second, and back */
    pictures_from_here();
    int least = 99, narrow = 99;
    const uint32_t lost = air_unit_look()->bus_lost;
    chan.loss_db = 88;
    sim_sleep(SIM_S);
    for (; chan.loss_db < 125; chan.loss_db += 0.15) {
        sim_sleep(100 * SIM_MS);
        if (linked() && mcs() < least) least = mcs();
        if (linked() && mhz() < narrow) narrow = mhz();
        if ((int)(chan.loss_db * 100) % 300 < 15) printf("%9.3f      loss %.1f dB\n", (double)sim_now() / 1e12, chan.loss_db), status();
        if (!linked()) break;
    }
    ok(least <= 0, "the rate went down to MCS %d and the width to %d MHz before %.1f dB of loss", least, narrow, chan.loss_db);
    whole("on the way out");
    status();
    while (chan.loss_db > 80) { sim_sleep(100 * SIM_MS); chan.loss_db -= 0.5; }
    ok(UNTIL(linked() && mhz() == 20 && mcs() >= 6, 40) >= 0, "back: %d MHz MCS %d", mhz(), mcs());
    ok(air_unit_look()->bus_lost == lost, "the air unit's radio always answered its program");
    whole("on the way back");
    chan.loss_db = 70;
    sim_sleep(2 * SIM_S);
    well(3);
}
/* The level on the air for so many seconds: its least and its most */
static void levels(double secs, int *least, int *most) {
    *least = 99, *most = -99;
    for (int i = 0; i < secs * 100.0; i++) {
        sim_sleep(10 * SIM_MS);
        const int is = air_radio_look()->dbm;
        if (is < *least) *least = is;
        if (is > *most) *most = is;
    }
}
/* What the goggles ask of the air unit's power. An Ascent Lite's highest level is 19 dBm (kestrel-air's power_levels.h) */
static void s_power(void) {
    int least, most, top = -99;
    gog_session_power(501); /* as set for another air unit that has it */
    pair();
    levels(3, &least, &most);
    ok(least == 13 && most == 13, "not armed: low power, %d to %d dBm", least, most);
    air_around.armed = 1;
    const double up = UNTIL(air_radio_look()->dbm > 13, 5);
    ok(up >= 0, "armed: %d dBm %.2f s later", air_radio_look()->dbm, up);
    levels(12, &least, &most), top = most > top ? most : top;
    ok(least >= 16 && least < 19, "a strong signal: down to %d dBm", least);
    chan.loss_db = 100;
    const double t = UNTIL(air_radio_look()->dbm == 19, 5);
    ok(t >= 0 && t < 1, "a weak one: all of its 19 dBm %.2f s later", t);
    levels(5, &least, &most), top = most > top ? most : top;
    ok(least == 19, "and it stays there: %d dBm", least);
    chan.up_lose = 0.5; /* requests get lost */
    for (int i = 0; i < 6; i++) chan.loss_db = i & 1 ? 100 : 70, levels(5, &least, &most), top = most > top ? most : top;
    chan.up_lose = 0, chan.loss_db = 70;
    ok(linked(), "with every other reply lost the link stays");
    air_around.armed = 0;
    const double down = UNTIL(air_radio_look()->dbm == 13, 5);
    ok(down >= 0, "landed: %d dBm %.2f s later", air_radio_look()->dbm, down);
    ok(top <= 19, "never more than its 19 dBm: %d", top);
    whole("all in all");
}
static void s_noise(void) { /* noise for a while, as from another transmitter: 20 dB more */
    pair();
    ok(UNTIL(mhz() == 20 && mcs() >= 8, 12) >= 0, "20 MHz, MCS %d", mcs());
    for (int i = 0; i < 4; i++) {
        chan.noise_db += 22;
        sim_sleep(300 * SIM_MS);
        chan.noise_db -= 22;
        run(1.7);
    }
    whole("with four bursts of noise");
    const double t = UNTIL(mhz() == 20 && mcs() >= 8, 20);
    ok(t >= 0, "20 MHz and MCS 8 again after %.1f s", t);
    well(3);
}
static void s_osd(void) {
    static const struct { int rows, cols, hz; } k[] = { { 2, 10, 10 }, { 4, 30, 8 }, { 16, 30, 5 }, { 20, 53, 4 } };
    pair();
    ok(UNTIL(mhz() == 20, 12) >= 0, "20 MHz");
    for (unsigned i = 0; i < sizeof k / sizeof *k; i++) {
        g_osd_rows = 0;
        air_around.osd_rows = k[i].rows, air_around.osd_cols = k[i].cols, air_around.osd_hz = k[i].hz;
        sim_sleep(600 * SIM_MS);
        memset(&g_ui, 0, sizeof g_ui);
        g_osd_rows = k[i].rows, g_osd_cols = k[i].cols;
        const uint32_t from = air_unit_look()->draws;
        run(3);
        const uint32_t drawn = air_unit_look()->draws - from;
        ok(g_ui.right + 2u >= drawn && drawn > 5u && !g_ui.torn, "a screen of %d x %d: %u drawn, %u arrived whole, %u wrong", k[i].rows, k[i].cols, drawn, g_ui.right, g_ui.torn);
        ok(air_unit_look()->draws - g_ui.draw <= 2u, "the last one is %u draws old", air_unit_look()->draws - g_ui.draw);
    }
    air_around.armed = 1;
    ok(UNTIL(g_ui.armed == 1 && said(0, "fc: flying"), 3) >= 0, "armed is told to the UI");
    well(2);
}
static void s_heat(void) {
    pair();
    ok(UNTIL(mhz() == 20 && mcs() >= 6, 12) >= 0, "20 MHz, MCS %d", mcs());
    run(2);
    const size_t from = mark();
    air_around.temp_c = 96;
    ok(UNTIL(!air_unit_look()->camera, 5) >= 0, "96 C, not armed: the air unit switches its camera off");
    sim_sleep(SIM_S);
    const uint32_t asked = air_unit_look()->keys_asked;
    run(12);
    ok(linked(), "the link stays");
    ok(said(from, "having it start the camera anew") == 0, "the goggles do not ask for the camera to start anew");
    ok(gog_session_look()->starts == 1, "nor begin anew themselves");
    ok(said(from, "camera off to cool") > 0, "and they say why there is no picture");
    ok(air_unit_look()->keys_asked - asked <= 13u, "%u keyframes asked for meanwhile, no more than one a second", air_unit_look()->keys_asked - asked);
    air_around.temp_c = 80;
    ok(UNTIL(air_unit_look()->camera, 4) >= 0, "80 C: it is on again");
    const uint32_t was = g_pic.same;
    const double t = UNTIL(g_pic.same > was + 5u, 6);
    ok(t >= 0, "pictures %.2f s later", t);
    well(3);
    /* the same while armed: it has to stay */
    air_around.armed = 1;
    sim_sleep(SIM_S);
    air_around.temp_c = 97;
    run(4);
    ok(air_unit_look()->camera, "97 C, armed: the camera stays on");
    air_around.temp_c = 80;
}
static void s_replies(void) {
    pair();
    ok(UNTIL(mhz() == 20 && mcs() >= 6, 12) >= 0, "20 MHz, MCS %d", mcs());
    pictures_from_here();
    chan.up_lose = 0.3;
    run(6);
    ok(linked(), "3 of 10 replies are lost: the link stays (%u sent again)", air_radio_look()->resent);
    whole("then");
    ok(g_pic.worst < 300 * SIM_MS, "the longest pause was %.0f ms", (double)g_pic.worst / 1e9);
    chan.up_lose = 0;
    static const int k_ms[] = { 100, 500, 1500, 3000 };
    for (int i = 0; i < 4; i++) {
        const uint32_t start = gog_session_look()->starts;
        chan.up_off = 1;
        sim_sleep(k_ms[i] * SIM_MS);
        chan.up_off = 0;
        const uint32_t was = g_pic.same;
        const double t = UNTIL(linked() && g_pic.same > was + 5u, 12);
        ok(t >= 0, "no reply for %d ms: pictures again %.2f s after that, %d new starts", k_ms[i], t, gog_session_look()->starts - (int)start);
        run(1);
    }
    ok(UNTIL(mhz() == 20 && mcs() >= 6, 15) >= 0, "20 MHz, MCS %d again", mcs());
    whole("all in all");
    well(3);
}
static void s_fades(void) { /* nothing at all from the air unit for a while */
    pair();
    ok(UNTIL(mhz() == 20 && mcs() >= 6, 12) >= 0, "20 MHz, MCS %d", mcs());
    static const int k_ms[] = { 50, 200, 1000, 3000, 8000 };
    for (int i = 0; i < 5; i++) {
        chan.down_off = chan.up_off = 1;
        sim_sleep(k_ms[i] * SIM_MS);
        chan.down_off = chan.up_off = 0;
        const uint32_t was = g_pic.same;
        const double t = UNTIL(linked() && g_pic.same > was + 5u, 20);
        ok(t >= 0, "nothing either way for %d ms: pictures again %.2f s after that", k_ms[i], t);
        run(1);
    }
    whole("all in all");
    chan.down_lose = 0.1;
    run(4);
    ok(linked(), "one burst in ten is lost: the link stays, %u pictures of %u", g_pic.same, air_unit_look()->encoded);
    chan.down_lose = 0;
    ok(UNTIL(mhz() == 20 && mcs() >= 6, 15) >= 0, "20 MHz, MCS %d again", mcs());
    well(3);
}
static void s_blackout(void) { /* one of those, ARG ms long: how soon is there a picture again without the receiver beginning anew? */
    const int ms = atoi(getenv("ARG") ? getenv("ARG") : "1000");
    pair();
    ok(UNTIL(mhz() == 20 && mcs() >= 6, 12) >= 0, "20 MHz, MCS %d", mcs());
    run(1);
    chan.down_off = chan.up_off = 1;
    sim_sleep(ms * SIM_MS);
    chan.down_off = chan.up_off = 0;
    const uint32_t was = g_pic.same;
    const double t = UNTIL(linked() && g_pic.same > was + 5u, 20);
    ok(t >= 0 && t < 3, "nothing either way for %d ms: pictures again %.2f s after that", ms, t);
    ok(gog_session_look()->starts == 1, "%d starts of the receiver", gog_session_look()->starts);
}
static void s_reboot(void) {
    pair();
    ok(UNTIL(mhz() == 20 && mcs() >= 6, 12) >= 0, "20 MHz, MCS %d", mcs());
    for (int i = 0; i < 3; i++) {
        static const double k_off[] = { 0.2, 4, 12 };
        air_unit_off();
        sim_sleep((sim_t)(k_off[i] * 1e12));
        air_unit_on();
        const uint32_t was = g_pic.same;
        const double t = UNTIL(linked() && g_pic.same > was + 5u, 25);
        ok(t >= 0, "the air unit was off for %.1f s: pictures %.2f s after it is on, %d starts of the receiver so far", k_off[i], t, gog_session_look()->starts);
        run(1);
    }
    ok(UNTIL(mhz() == 20 && mcs() >= 6, 15) >= 0, "20 MHz, MCS %d again", mcs());
    well(3);
}
static void s_restart(void) {
    pair();
    ok(UNTIL(mhz() == 20 && mcs() >= 6, 12) >= 0, "20 MHz, MCS %d", mcs());
    for (int i = 0; i < 3; i++) {
        static const double k_off[] = { 0.1, 2, 8 };
        if (i & 1) { gog_session_stop(); (void)UNTIL(!gog_session_look()->runs, 8); }
        else gog_session_cut();
        sim_sleep((sim_t)(k_off[i] * 1e12));
        const size_t from = mark();
        gog_session_start(&g_with);
        const uint32_t was = g_pic.same;
        const double t = UNTIL(linked() && g_pic.same > was + 5u, 25);
        ok(t >= 0, "the goggles %s, %.1f s: pictures %.2f s after they begin", i & 1 ? "stopped" : "cut off", k_off[i], t);
        run(3);
        ok(said(from, "G join: air unit: it is a Ascent Lite") > 0, "they hear from the air unit what it is");
    }
    ok(UNTIL(mhz() == 20 && mcs() >= 6, 15) >= 0, "20 MHz, MCS %d again", mcs());
    well(3);
}
static void s_crystal(void) { /* how far off may the air unit's crystal be? ARG: ppm */
    const double ppm = atof(getenv("ARG") ? getenv("ARG") : "0");
    chan.ppm = ppm, air_radio_ppm = ppm;
    pair();
    const double t = UNTIL(mhz() == 20 && mcs() >= 6, 12);
    ok(t >= 0, "its crystal %+.1f ppm off: 20 MHz, MCS %d", ppm, mcs());
    well(3);
    /* as an air unit that is known, by the modem's own search; and after a fade */
    gog_session_cut();
    sim_sleep(SIM_S);
    gog_session_start(&g_with);
    uint32_t was = g_pic.same;
    const double again = UNTIL(linked() && g_pic.same > was + 5u, 25);
    ok(again >= 0, "the goggles begin anew: pictures %.2f s later", again);
    ok(UNTIL(mhz() == 20 && mcs() >= 6, 15) >= 0, "20 MHz, MCS %d", mcs());
    chan.down_off = chan.up_off = 1;
    sim_sleep(SIM_S);
    chan.down_off = chan.up_off = 0;
    was = g_pic.same;
    const double fade = UNTIL(linked() && g_pic.same > was + 5u, 20);
    ok(fade >= 0 && fade < 3, "nothing either way for 1 s: pictures again %.2f s after that", fade);
}
static void s_echo(void) {
    chan.echo_db = -6, chan.echo_us = 0.35;
    pair();
    ok(UNTIL(mhz() == 20 && mcs() >= 3, 15) >= 0, "a reflection 6 dB down, 0.35 us late: %d MHz, MCS %d", mhz(), mcs());
    well(4);
    chan.echo_db = -3, chan.echo_us = 1.2;
    run(3);
    ok(linked(), "3 dB down, 1.2 us late: %d MHz, MCS %d", mhz(), mcs());
    whole("then");
}

static const struct { const char *name; void (*fn)(void); const char *what; } k_all[] = {
    { "pair", s_pair, "pairing from unbound, and the link without a key afterwards" },
    { "unpaired", s_unpaired, "no pairing asked for: nothing is sent" },
    { "wide", s_wide, "up to 40 MHz, 1080p60, byte for byte" },
    { "ten", s_ten, "up to 10 MHz" },
    { "newcomer", s_newcomer, "the settings change right after pairing" },
    { "rates", s_rates, "the signal fades to nothing and comes back" },
    { "power", s_power, "the air unit's power, asked for by the goggles" },
    { "noise", s_noise, "bursts of noise" },
    { "osd", s_osd, "screens from 2 x 10 to 20 x 53, and armed" },
    { "heat", s_heat, "the camera off for heat, and back" },
    { "replies", s_replies, "replies lost" },
    { "fades", s_fades, "nothing either way for a while; bursts lost" },
    { "blackout", s_blackout, "nothing either way for ARG ms" },
    { "reboot", s_reboot, "the air unit restarts" },
    { "restart", s_restart, "the goggles restart" },
    { "crystal", s_crystal, "ARG ppm of crystal" },
    { "echo", s_echo, "reflections" },
};
static void (*g_run)(void);
static int g_over;
static void *script(void *unused) {
    (void)unused;
    g_run();
    status();
    g_over = 1;
    sim_stop();
    return NULL;
}
int main(int argc, char **argv) {
    char root[300];
    const char *tmp = getenv("SITL_TMP") ? getenv("SITL_TMP") : "/tmp";
    for (unsigned i = 0; i < sizeof k_all / sizeof *k_all; i++) {
        if (argc < 2) printf("%-10s %s\n", k_all[i].name, k_all[i].what);
        else if (!strcmp(argv[1], k_all[i].name)) g_run = k_all[i].fn;
    }
    if (!g_run) return argc < 2 ? 0 : 2;
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (getenv("MOST")) g_with.most_mhz = atoi(getenv("MOST"));
    if (getenv("MORE")) g_with.more = getenv("MORE");
    snprintf(root, sizeof root, "%s/%s-goggles", tmp, argv[1]);
    gog_host_files(root);
    snprintf(root, sizeof root, "%s/%s-air", tmp, argv[1]);
    air_unit_files(root);
    chan_usual();
    air_radio_send = chan_down, air_radio_hear = chan_hear;
    gog_on_picture = picture, gog_on_ui = ui, sim_on_line = line;
    sim_spawn(SIM_WORLD, "script", script, NULL);
    sim_run(600 * SIM_S);
    printf("%s: %s\n", argv[1], g_failed || !g_over ? "FAILED" : "ok");
    if (getenv("LOG_TO") && g_log) { FILE *f = fopen(getenv("LOG_TO"), "w"); if (f) { fwrite(g_log, 1, g_log_n, f); fclose(f); } }
    return g_failed || !g_over;
}
