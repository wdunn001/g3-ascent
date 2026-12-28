/*
 * camera.c: the camera of an Ascent Lite and its encoder, as kestrel-air calls them: no picture is taken, but coded pictures come out when a CV610's
 * would, as large as the bitrate says, in as many slices as asked for, each picture different and with its number in it.
 *
 * In place of camera/pipeline.c, camera/image.c and the vendor's libraries. SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "camera/image.h"
#include "camera/pipeline.h"
#include "sdk/cv610.h"

#include "camera.h"

/* ---- the camera ---- */

static struct { int up, w, h, fps, pauses; float rate; } g_cam;
int  camera_pipeline_create(char s, short w, short h, char fps, int n) { (void)s, (void)n; g_cam.up = 1, g_cam.w = w, g_cam.h = h, g_cam.fps = (unsigned char)fps, g_cam.rate = 0; cam_look.camera = 1; return 0; }
void camera_pipeline_destroy(void) { g_cam.up = 0, cam_look.camera = 0; }
void camera_system_deinit(void) { }
void camera_set_sensor_angle(int a) { (void)a; }
void camera_set_low_delay_lines(int n) { (void)n; }
const char *camera_sensor_name(void) { return "os02k10"; }
int  camera_sensor_60fps(void) { return 0; }
int  camera_sensor_type(void) { return 1; }
int  camera_sensor_angle_tuning(void) { return 0; }
void camera_capture_size(int *w, int *h) { *w = 1920, *h = 1080; }
int  camera_has_864p120(void) { return 1; }
int  camera_has_864p144(void) { return 0; }
int  camera_has_720p90(void) { return 0; }
int  camera_has_720p100(void) { return 0; }
int  camera_has_scaled_720p(void) { return 0; }
int  camera_has_1080p120(void) { return 0; } /* (without the calls of newer libraries: symbol() has none) */
int  camera_has_50fps(void) { return 1; }
const char *camera_modes_4x3(void) { return ""; }
int  camera_mode_fov(int w, int h, int fps) { (void)w, (void)h, (void)fps; return 100; }
int  camera_sensor_probe(void) { return 0; }
uint32_t camera_readout_us(void) { return 7800; }
int  camera_rate_settable(void) { return 1; }
int  camera_set_frame_rate(float r) { g_cam.rate = r; return 0; }
float camera_fastest_fps(void) { return (float)g_cam.fps * 1.004f; }

unsigned image_max_exposure_us;
int  image_start(int f, int a) { (void)f, (void)a; return 0; }
void image_pause(void) { }
void image_restart(int f, int a) { (void)f, (void)a; }
void image_get_info(image_isp_info *i) { *i = (image_isp_info){ .pq_index = 1, .exp_time_us = 5000, .iso = 2, .color_temp = 5200, .r_gain = 1.8f, .b_gain = 1.9f }; }
void image_apply_all(void) { }
void image_set_scene(int v) { (void)v; }
void image_set_ev(int v) { (void)v; }
void image_set_sat(int v) { (void)v; }
void image_set_sharpness(int v) { (void)v; }
void image_set_awb(int v) { (void)v; }
void image_set_contrast(int v) { (void)v; }
void image_set_3dnr(int v) { (void)v; }
void image_set_2dnr(int v) { (void)v; }
void image_low_power(int v) { (void)v; }
int  image_max_exposure_live(void) { return 1; }
int  image_set_max_exposure(unsigned us) { image_max_exposure_us = us; return 0; }
int  image_antiflicker_live(void) { return 1; }
int  image_set_antiflicker(int hz) { (void)hz; return 0; }
const char *image_settings(void) { return "rotate,scene,ev,wb,wb_lock,sat,contrast,sharpness,3dnr,focus"; }

/* ---- the encoder ---- */

enum { DEEP = 64, SIZE = 400000 };
typedef struct { uint32_t picture, len; int packs, last; uint32_t at[4], n[4], type[4]; uint64_t pts; uint8_t *bytes; } slice;
static struct {
    int made, on, bound, ask_key, begun, rows;
    ot_venc_chn_attr a;
    uint32_t head, tail, since;
    slice q[DEEP];
    ot_venc_roi_attr roi[8];
} g_enc;
static uint32_t g_random = 1;
static int g_fd = -1;

static uint8_t any(void) {
    g_random = g_random * 1664525u + 1013904223u;
    const uint8_t b = (uint8_t)(g_random >> 24);
    return b ? b : 0x5a; /* never a start code, nor one to escape */
}
static void nal(slice *s, uint32_t type, int first, uint32_t size) {
    static const uint8_t start[4] = { 0, 0, 0, 1 };
    uint8_t *p = s->bytes + s->len;
    const uint32_t k = (uint32_t)s->packs++, from = s->len;
    memcpy(p, start, 4), p += 4;
    *p++ = (uint8_t)(type << 1), *p++ = 1;
    if (type < 32u) {
        *p++ = first ? 0xc0 : 0x40;
        for (int i = 7; i >= 0; i--) *p++ = (uint8_t)(0x40u | (s->picture >> 4 * i & 15u));
    }
    while (p < s->bytes + from + size - 1u) *p++ = any();
    *p++ = 0x80;
    s->at[k] = from, s->n[k] = (uint32_t)(p - s->bytes) - from, s->type[k] = type;
    s->len = (uint32_t)(p - s->bytes);
}
static void *encode(void *unused) {
    (void)unused;
    uint64_t due = cam_us();
    double part = 0, over = 0;
    for (;;) {
        const double fps = !g_cam.up ? 100 : g_cam.rate > 1 ? (double)g_cam.rate : g_cam.fps;
        due += (uint64_t)(1e6 / fps + 0.5);
        cam_wait(due);
        if (!g_cam.up || !g_enc.made || !g_enc.on || !g_enc.bound) { part = 0; continue; }
        const ot_venc_h265_cbr r = g_enc.a.rc_attr.h265_cbr;
        part += r.dst_frame_rate < r.src_frame_rate ? (double)r.dst_frame_rate / r.src_frame_rate : 1;
        if (part < 0.999) continue;
        part -= 1;
        if (g_enc.tail - g_enc.head > DEEP - 10) { cam_look.full++; continue; }
        const uint64_t captured = due;
        const int key = g_enc.ask_key || !g_enc.begun, sweep = !(g_enc.since % (r.gop ? r.gop : 1u));
        g_enc.ask_key = 0, g_enc.begun = 1, g_enc.since = key ? 1u : g_enc.since + 1u;
        const double mean = r.bit_rate * 128.0 / (r.dst_frame_rate ? r.dst_frame_rate : 1u);
        double size = mean * (key ? 3 : 0.85 + any() / 850.0) - (key ? 0 : over * 0.2);
        if (size < mean * 0.3) size = mean * 0.3;
        over = over + size - mean;
        if (over < 0) over = 0;
        int n = g_enc.rows ? ((int)g_enc.a.venc_attr.pic_height + 31) / 32 : 1;
        n = g_enc.rows ? (n + g_enc.rows - 1) / g_enc.rows : 1;
        const uint32_t each = size / n < 40 ? 40u : size / n > SIZE - 200 ? SIZE - 200u : (uint32_t)(size / n), number = ++cam_look.encoded;
        cam_look.keys += (uint32_t)key;
        cam_look.w = (int)g_enc.a.venc_attr.pic_width, cam_look.h = (int)g_enc.a.venc_attr.pic_height, cam_look.fps = (int)r.dst_frame_rate, cam_look.kbps = (int)r.bit_rate;
        for (int i = 0; i < n; i++) {
            cam_wait(captured + 5000u + (uint64_t)(i + 1) * (uint64_t)(0.5e6 / fps / n));
            if (!g_enc.made) break;
            slice *s = &g_enc.q[g_enc.tail % DEEP];
            if (!s->bytes && !(s->bytes = malloc(SIZE))) abort();
            s->picture = number, s->len = 0, s->packs = 0, s->last = i == n - 1, s->pts = captured;
            if (!i && (key || sweep)) nal(s, 32, 0, 24), nal(s, 33, 0, 60), nal(s, 34, 0, 12);
            nal(s, key ? 19u : 1u, !i, each);
            cam_picture(number, s->bytes, s->len, i, key, cam_look.w, cam_look.h);
            cam_look.slices++;
            g_enc.tail++;
            cam_wake();
        }
    }
    return NULL;
}
int cam_ready(void) { return g_enc.made && g_enc.head != g_enc.tail; }

static void once(void) {
    static int t;
    pthread_t p;
    if (!t++) { g_random = cam_seed(); (void)pthread_create(&p, NULL, encode, NULL); }
}
int32_t ss_mpi_venc_create_chn(ot_venc_chn c, const ot_venc_chn_attr *a) {
    (void)c;
    if (g_enc.made) return -1;
    g_enc.made = 1, g_enc.on = g_enc.begun = g_enc.ask_key = g_enc.rows = 0, g_enc.since = 0, g_enc.head = g_enc.tail = 0, g_enc.a = *a;
    once();
    return TD_SUCCESS;
}
int32_t ss_mpi_venc_destroy_chn(ot_venc_chn c) { (void)c; g_enc.made = g_enc.on = 0; return TD_SUCCESS; }
int32_t ss_mpi_venc_get_chn_attr(ot_venc_chn c, ot_venc_chn_attr *a) { (void)c; *a = g_enc.a; return TD_SUCCESS; }
int32_t ss_mpi_venc_set_chn_attr(ot_venc_chn c, const ot_venc_chn_attr *a) { (void)c; g_enc.a = *a; return TD_SUCCESS; }
int32_t ss_mpi_venc_start_chn(ot_venc_chn c, const ot_venc_start_param *p) { (void)c, (void)p; g_enc.on = 1; return TD_SUCCESS; }
int32_t ss_mpi_venc_stop_chn(ot_venc_chn c) { (void)c; g_enc.on = 0; return TD_SUCCESS; }
int32_t ss_mpi_venc_get_fd(ot_venc_chn c) { (void)c; if (g_fd < 0) g_fd = cam_open(); return g_fd; }
int32_t ss_mpi_venc_query_status(ot_venc_chn c, ot_venc_chn_status *s) {
    (void)c;
    memset(s, 0, sizeof *s);
    if (!cam_ready()) return TD_SUCCESS;
    const slice *f = &g_enc.q[g_enc.head % DEEP];
    s->cur_packs = (uint32_t)f->packs;
    for (uint32_t i = g_enc.head; i != g_enc.tail; i++) s->left_stream_bytes += g_enc.q[i % DEEP].len, s->left_stream_frames += (uint32_t)g_enc.q[i % DEEP].last;
    return TD_SUCCESS;
}
int32_t ss_mpi_venc_get_stream(ot_venc_chn c, ot_venc_stream *s, int32_t ms) {
    (void)c, (void)ms;
    if (!cam_ready()) return -1;
    slice *f = &g_enc.q[g_enc.head % DEEP];
    if (s->pack_cnt < (uint32_t)f->packs) return -1;
    s->pack_cnt = (uint32_t)f->packs;
    for (int i = 0; i < f->packs; i++) {
        memset(&s->pack[i], 0, sizeof s->pack[i]);
        s->pack[i].addr = f->bytes + f->at[i], s->pack[i].len = f->n[i], s->pack[i].pts = f->pts;
        s->pack[i].is_frame_end = f->last && i == f->packs - 1 ? TD_TRUE : TD_FALSE;
        s->pack[i].data_type.h265_type = f->type[i];
    }
    return TD_SUCCESS;
}
int32_t ss_mpi_venc_release_stream(ot_venc_chn c, const ot_venc_stream *s) { (void)c, (void)s; g_enc.head++; return TD_SUCCESS; }
int32_t ss_mpi_venc_request_idr(ot_venc_chn c, td_bool now) { (void)c, (void)now; g_enc.ask_key = 1, cam_look.keys_asked++; return TD_SUCCESS; }
int32_t ss_mpi_venc_enable_idr(ot_venc_chn c, td_bool on) { (void)c, (void)on; return TD_SUCCESS; }
int32_t ss_mpi_venc_set_slice_split(ot_venc_chn c, const ot_venc_slice_split *s) { uint32_t v[4]; (void)c; memcpy(v, s, sizeof v); g_enc.rows = (int)v[2]; return TD_SUCCESS; }
int32_t ss_mpi_venc_get_roi_attr(ot_venc_chn c, uint32_t i, ot_venc_roi_attr *a) { (void)c; *a = g_enc.roi[i & 7u]; return TD_SUCCESS; }
int32_t ss_mpi_venc_set_roi_attr(ot_venc_chn c, const ot_venc_roi_attr *a) { (void)c; g_enc.roi[a->idx & 7u] = *a; return TD_SUCCESS; }
int32_t ss_mpi_venc_get_rc_param(ot_venc_chn c, ot_venc_rc_param *p) { (void)c; memset(p, 0, sizeof *p); return TD_SUCCESS; }
int32_t ss_mpi_venc_get_cu_pred(ot_venc_chn c, ot_venc_cu_pred *p) { (void)c; memset(p, 0, sizeof *p); return TD_SUCCESS; }
int32_t ss_mpi_venc_get_fg_protect(ot_venc_chn c, ot_venc_fg_protect *p) { (void)c; memset(p, 0, sizeof *p); return TD_SUCCESS; }
int32_t ss_mpi_venc_get_h265_vui(ot_venc_chn c, ot_venc_h265_vui *p) { (void)c; memset(p, 0, sizeof *p); return TD_SUCCESS; }
/* picture quality: nothing to see here */
int32_t ss_mpi_venc_set_rc_param(ot_venc_chn c, const ot_venc_rc_param *p) { (void)c, (void)p; return TD_SUCCESS; }
int32_t ss_mpi_venc_set_rc_adv_param(ot_venc_chn c, const ot_venc_rc_adv_param *p) { (void)c, (void)p; return TD_SUCCESS; }
int32_t ss_mpi_venc_set_scene_mode(ot_venc_chn c, ot_venc_scene_mode m) { (void)c, (void)m; return TD_SUCCESS; }
int32_t ss_mpi_venc_set_intra_refresh(ot_venc_chn c, const ot_venc_intra_refresh *r) { (void)c, (void)r; return TD_SUCCESS; }
int32_t ss_mpi_venc_set_cu_pred(ot_venc_chn c, const ot_venc_cu_pred *p) { (void)c, (void)p; return TD_SUCCESS; }
int32_t ss_mpi_venc_set_fg_protect(ot_venc_chn c, const ot_venc_fg_protect *p) { (void)c, (void)p; return TD_SUCCESS; }
int32_t ss_mpi_venc_set_h265_vui(ot_venc_chn c, const ot_venc_h265_vui *p) { (void)c, (void)p; return TD_SUCCESS; }
int32_t ss_mpi_sys_bind(const ot_mpp_chn *a, const ot_mpp_chn *b) { (void)a, (void)b; g_enc.bound = 1; return TD_SUCCESS; }
int32_t ss_mpi_sys_unbind(const ot_mpp_chn *a, const ot_mpp_chn *b) { (void)a, (void)b; g_enc.bound = 0; return TD_SUCCESS; }
