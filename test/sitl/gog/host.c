/* host.c: see host.h.
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#include "host.h"

#include <dirent.h>
#include <errno.h>
#include <linux/usbdevice_fs.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../posix.h"
#include "ar8030_burst.h"
#include "fpvos_session.h"
#include "gog.h"
#include "s2_loader.h"
#include "tg_contract.h"
#include "tg_fpvos_contract.h"
#include "usb.h"
#include "video_out.h"

#define RUN "/data/tinkerglass/run"
#define DATA "/data/tinkerglass/data/fpvos"
#define ASSETS TG_PATH_CURRENT "/mods/fpvos/assets/"
static char g_root[400];

/* ---- the radio's USB ---- */

typedef struct node { usb_urb u; struct usbdevfs_urb *of; int fd; struct node *next; } node;
static node *g_nodes;

static int device(const char *path) {
    if (strncmp(path, TG_PATH_USB_NODES "/", sizeof TG_PATH_USB_NODES)) return 0;
    if (usb_there()) return 1;
    errno = ENODEV;
    return -1;
}
static node *ready(int fd) {
    for (node *n = g_nodes; n; n = n->next) if (n->fd == fd && n->u.finished) return n;
    return NULL;
}
static void forget(node *n) {
    for (node **p = &g_nodes; *p; p = &(*p)->next) if (*p == n) { *p = n->next; break; }
    free(n);
}
static int reap(int fd, void **out) {
    node *n = ready(fd);
    if (!n) return 0;
    n->of->actual_length = (int)n->u.done;
    n->of->status = n->u.done < n->u.len && !n->u.in ? -ENOENT : 0;
    *out = n->of;
    forget(n);
    return 1;
}
static int io(int fd, unsigned long what, void *arg) {
    if (what != USBDEVFS_REAPURBNDELAY && what != USBDEVFS_REAPURB && what != USBDEVFS_DISCARDURB && !usb_there()) { errno = ENODEV; return -1; }
    switch (what) {
    case USBDEVFS_CLAIMINTERFACE: case USBDEVFS_RELEASEINTERFACE: return 0;
    case USBDEVFS_BULK: {
        const struct usbdevfs_bulktransfer *b = arg;
        usb_urb u = { .data = b->data, .len = b->len, .in = b->ep >> 7 & 1 };
        const sim_t until = b->timeout ? sim_now() + (sim_t)b->timeout * SIM_MS : -1;
        usb_post(&u);
        while (!u.finished && usb_there() && (until < 0 || sim_now() < until)) (void)sim_wait(&usb_told, until);
        if (u.finished) return (int)u.done;
        usb_take_back(&u);
        errno = usb_there() ? ETIMEDOUT : ENODEV;
        return -1;
    }
    case USBDEVFS_SUBMITURB: {
        struct usbdevfs_urb *r = arg;
        node *n = calloc(1, sizeof *n);
        n->of = r, n->fd = fd;
        n->u.data = r->buffer, n->u.len = (uint32_t)r->buffer_length, n->u.in = r->endpoint >> 7, n->u.zlp = !!(r->flags & USBDEVFS_URB_ZERO_PACKET);
        node **p = &g_nodes;
        while (*p) p = &(*p)->next;
        *p = n;
        usb_post(&n->u);
        return 0;
    }
    case USBDEVFS_REAPURBNDELAY:
        if (reap(fd, arg)) return 0;
        errno = usb_there() ? EAGAIN : ENODEV;
        return -1;
    case USBDEVFS_REAPURB:
        while (!reap(fd, arg)) {
            int any = 0;
            for (const node *n = g_nodes; n; n = n->next) any |= n->fd == fd;
            if (!any || !usb_there()) { errno = ENODEV; return -1; }
            (void)sim_wait(&usb_told, -1);
        }
        return 0;
    case USBDEVFS_DISCARDURB:
        for (node *n = g_nodes; n; n = n->next) if (n->of == arg && n->fd == fd && !n->u.finished) {
            usb_take_back(&n->u);
            sim_wake(&usb_told);
            return 0;
        }
        errno = EINVAL;
        return -1;
    default:
        sim_log("host: ioctl %lx", what);
        errno = ENOTTY;
        return -1;
    }
}
static int look(int fd, short events, sim_t until) {
    (void)events;
    for (;;) {
        if (ready(fd)) return 1;
        if (!usb_there()) return -1;
        if (until >= 0 && sim_now() >= until) return 0;
        (void)sim_wait(&usb_told, until);
    }
}
static void closed(int fd) {
    for (node *n = g_nodes, *next; n; n = next) {
        next = n->next;
        if (n->fd != fd) continue;
        if (!n->u.finished) usb_take_back(&n->u);
        forget(n);
    }
}

/* ---- instead of flashing the radio's memory: s2_loader.c does that over its boot loader ---- */

int s2_radio_load_volatile(const s2_load_plan *plan, const volatile int *stop) {
    (void)stop;
    if (!plan || !plan->ap || !plan->l1c) return -1;
    gog_radio_off();
    sim_sleep(1500 * SIM_MS);
    gog_radio_start();
    sim_sleep(30 * SIM_MS);
    return 0;
}
int s2_radio_stock(int wait) {
    gog_radio_off();
    if (wait) sim_sleep(3 * SIM_S);
    return 0;
}

/* ---- instead of the decoder and the panel ---- */

struct fpvos_video_out { int strips; uint64_t pts[8], captured[8]; unsigned at; };
static gog_screen g_screen;
static uint8_t g_strips_done[FPVOS_STRIPS_MAX];
void (*gog_on_picture)(const uint8_t *au, size_t n, uint64_t captured_us);
const gog_screen *gog_host_screen(void) { return &g_screen; }

fpvos_video_out *fpvos_video_open(int codec, int w, int h, int hide, int strips) {
    (void)codec, (void)w, (void)h, (void)hide;
    fpvos_video_out *v = calloc(1, sizeof *v);
    v->strips = strips;
    g_screen.opened++;
    return v;
}
void fpvos_video_show_ui(fpvos_video_out *v, int show) { (void)v; g_screen.ui = (uint32_t)show; }
static uint64_t when(const fpvos_video_out *v, uint64_t pts) {
    for (unsigned i = 0; i < 8; i++) if (v->pts[i] == pts) return v->captured[i];
    return 0;
}
int fpvos_video_submit_au(fpvos_video_out *v, const uint8_t *au, size_t n, uint64_t pts) {
    g_screen.pictures++, g_screen.bytes += n;
    if (gog_on_picture) gog_on_picture(au, n, when(v, pts));
    return 0;
}
int fpvos_video_submit_strip(fpvos_video_out *v, unsigned k, unsigned overlap, const uint8_t *au, size_t n, uint64_t pts) {
    (void)v, (void)overlap, (void)au, (void)pts;
    g_screen.strips++, g_screen.bytes += n;
    if (k < FPVOS_STRIPS_MAX) g_strips_done[k] = 1;
    return 0;
}
int fpvos_video_strips_failed(const fpvos_video_out *v) { (void)v; return 0; }
uint32_t fpvos_video_strips_joined(const fpvos_video_out *v) { return v->strips > 1 ? g_screen.strips / (uint32_t)v->strips : 0; }
void fpvos_video_close(fpvos_video_out *v) { free(v); }
void fpvos_video_stats(const fpvos_video_out *v, uint32_t *decoded, uint32_t *pushed, uint32_t *skipped, uint32_t *errors) {
    (void)v;
    if (decoded) *decoded = g_screen.pictures;
    if (pushed) *pushed = g_screen.pictures;
    if (skipped) *skipped = 0;
    if (errors) *errors = 0;
}
int fpvos_video_follow(fpvos_video_out *v, unsigned fps) { (void)v, (void)fps; return 0; }
void fpvos_video_lead_camera(fpvos_video_out *v, double hz) { (void)v, (void)hz; }
uint32_t fpvos_video_lead(fpvos_video_out *v, uint32_t *period, uint32_t *anchor) { (void)v; *period = *anchor = 0; return 0; }
void fpvos_video_captured(fpvos_video_out *v, uint64_t pts, uint64_t us) { v->pts[v->at % 8] = pts, v->captured[v->at++ % 8] = us; }
int fpvos_video_panel_reset(void) { return 0; }
int fpvos_video_timing(fpvos_video_out *v, uint64_t *pts, uint32_t *decoder, uint32_t *panel) { (void)v, (void)pts, (void)decoder, (void)panel; return 0; }
int panel_out_guard_main(int (*reset)(void)) { (void)reset; return 0; }

/* ---- the process ---- */

/* In place of the DSP's images (dsp/ceva/ builds them, with the vendor's assembler): the one part of them that dsp.c reads, symbol 0's two rows,
 * laid out as in build_fpvos_burst.py, and which width it is for */
static void images(void) {
    static uint32_t im[16 + 2 * AR8030_BURST_TONES];
    static const uint8_t any[1024] = { 1 };
    for (int m = 1; m <= 4; m *= 2) {
        char name[200];
        memset(im, 0, sizeof im);
        const int n = ar8030_burst_sym0_row(m, FPVOS_BURST_ID_BUILT, im + 8);
        (void)ar8030_burst_sym0_row(m, 0, im + 8 + n);
        im[0] = 2u, im[1] = 8u * (uint32_t)n, im[2] = FPVOS_BURST_AT_SYM0, im[3] = (uint32_t)m;
        snprintf(name, sizeof name, ASSETS "fpvos_burst%d.bin", m);
        sh_file(g_root, name, im, 4u * (8u + 2u * (size_t)n + 8u));
    }
    static const char *const k[] = { "fpvos_ap.bin", "fpvos_l1c_standalone.bin", "fpvos_dsp_boot.bin", "fpvos_dsp.bin", "fpvos_burst_boot.bin" };
    for (unsigned i = 0; i < sizeof k / sizeof *k; i++) {
        char name[200];
        snprintf(name, sizeof name, ASSETS "%s", k[i]);
        sh_file(g_root, name, any, sizeof any);
    }
}
void gog_host_files(const char *root) {
    static const char *const k_dev[4][2] = { { "idVendor", "1209\n" }, { "idProduct", "5332\n" }, { "busnum", "1\n" }, { "devnum", "7\n" } };
    snprintf(g_root, sizeof g_root, "%s", root);
    for (int i = 0; i < 4; i++) {
        char p[200];
        snprintf(p, sizeof p, TG_PATH_USB_SYSFS "/1-1/%s", k_dev[i][0]);
        sh_file(g_root, p, k_dev[i][1], strlen(k_dev[i][1]));
    }
    images();
    sh_file(g_root, "/proc/cmdline", "console=none chip_sn=SITL0123456789 ro\n", 39);
    sh_file(g_root, "/proc/sys/kernel/random/boot_id", "00000000-0000-4000-8000-000000000001\n", 37);
    uint8_t r[4096];
    for (unsigned i = 0; i < sizeof r; i++) r[i] = (uint8_t)sim_rand();
    sh_file(g_root, "/dev/urandom", r, sizeof r);
    sh_file(g_root, RUN "/.keep", "", 0);
    sh_file(g_root, DATA "/.keep", "", 0);
    sh_file(g_root, TG_PATH_CONFIG "/.keep", "", 0);
    sh_setenv(SIM_GOGGLE_HOST, "FPVOS_NO_CP_MRC", "1"); /* that core is not there: radio.c */
}

int fpvos_view_main(int argc, char **argv);
int fpvos_radio_claim(const char **why);
extern volatile sig_atomic_t gog_g_stop;
extern FILE *sh_goggle_out;
static int begin(int argc, char **argv) {
    const char *why = NULL;
    if (fpvos_radio_claim(&why) != 0) { fprintf(sh_goggle_out, "sitl: the radio is not free: %s\n", why ? why : ""); return 1; }
    return fpvos_view_main(argc, argv);
}
int (*gog_on_ui)(const void *msg, size_t n);
static long sent(const char *path, const void *data, size_t n) {
    (void)path;
    if (gog_on_ui && gog_on_ui(data, n)) return (long)n;
    errno = ENOENT;
    return -1;
}
void gog_host_start(int channel, int most, int pair, const char *more) {
    static const sh_process k = { .root = g_root, .ioctl = io, .poll = look, .device = device, .closed = closed, .sent = sent };
    char a[2][32], rest[400] = "", *argv[23] = { "fpvos_view", "join", "--session", "--assets=" DATA, a[0], "--live-tx", a[1], "--quad", "--no-tx-cal" };
    int argc = 9;
    sh_kill(SIM_GOGGLE_HOST);
    SIM_FRESH(gog_host);
    snprintf(a[0], sizeof a[0], "--channel=%d", channel);
    snprintf(a[1], sizeof a[1], "--width=auto:%d", most);
    if (pair) argv[argc++] = "--bind";
    if (more) snprintf(rest, sizeof rest, "%s", more);
    for (char *s = strtok(rest, " "); s && argc < 22; s = strtok(NULL, " ")) argv[argc++] = s;
    sh_start(SIM_GOGGLE_HOST, &k, "fpvos_view", begin, argc, argv);
}
void gog_host_stop(void) { gog_g_stop = 1; }

/* ---- the session ---- */

static gog_session g_s;
static gog_session_state g_ss = { .code = -1 };
static uint32_t g_life;
const gog_session_state *gog_session_look(void) { return &g_ss; }
void gog_session_width(int most_mhz) {
    char line[60];
    g_s.most_mhz = most_mhz;
    const int n = snprintf(line, sizeof line, TG_FPVOS_WIDTH_KEY "=%d MHz\n", most_mhz);
    sh_file(g_root, TG_PATH_CONFIG "/" TG_FPVOS_SETTINGS_FILE, line, (size_t)n);
}
void gog_session_power(int power) {
    char line[16];
    const int n = snprintf(line, sizeof line, "%d\n", power);
    sh_file(g_root, DATA "/" TG_FPVOS_POWER_FILE, line, (size_t)n);
}
static void *session(void *mine) {
    const uint32_t me = (uint32_t)(uintptr_t)mine;
    fpvos_session_place place = { g_s.channel, g_s.channel, -1 };
    fpvos_session_policy policy = { 0 };
    int pair = g_s.pair, video = 1;
    for (int again = 1; again && g_life == me;) {
        char more[300];
        snprintf(more, sizeof more, "%s%s %s", video && g_s.video ? "--video=" : "", video && g_s.video ? g_s.video : "", g_s.more ? g_s.more : "");
        const sim_t t0 = sim_now();
        char data[600];
        const uint64_t known = fpvos_session_pair_mark(sh_path(g_root, DATA, data, sizeof data));
        gog_host_start(place.now, g_s.most_mhz, pair, more);
        g_ss.starts++;
        while (g_life == me && sh_running(SIM_GOGGLE_HOST)) sim_sleep(100 * SIM_MS);
        if (g_life != me) return NULL;
        const int code = g_ss.code = sh_status(SIM_GOGGLE_HOST);
        again = fpvos_session_again(&policy, code, (sim_now() - t0) / SIM_MS);
        if (code == FPVOS_END_LOST || code == FPVOS_END_NO_MODE || code == FPVOS_END_MOVED) pair = 0;
        if (fpvos_session_pair_mark(data) != known) pair = 0;
        if (code == FPVOS_END_NO_MODE) video = 0;
        fpvos_session_channel(&place, code == FPVOS_END_MOVED ? FPVOS_END_LOST : code, -1);
        sim_log("session: the receiver ended with %d%s", code, again ? ", again" : "");
    }
    g_ss.runs = 0;
    return NULL;
}
void gog_session_start(const gog_session *s) {
    gog_session_width(s->most_mhz);
    g_s = *s, g_ss = (gog_session_state){ .runs = 1, .code = -1 };
    sim_spawn(SIM_WORLD, "session", session, (void *)(uintptr_t)++g_life);
}
void gog_session_stop(void) { gog_host_stop(); }
void gog_session_cut(void) {
    g_life++, g_ss.runs = 0;
    sh_kill(SIM_GOGGLE_HOST);
    gog_radio_off();
}
int gog_host_file(const char *path, char *out, size_t cap) {
    char p[600];
    FILE *f = fopen(sh_path(g_root, path, p, sizeof p), "rb");
    if (!f) return -1;
    const size_t n = fread(out, 1, cap - 1, f);
    fclose(f);
    out[n] = 0;
    return (int)n;
}
