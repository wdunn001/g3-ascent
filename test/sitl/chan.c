/* chan.c: see chan.h.
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#include "chan.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "phy.h"

#define PI 3.14159265358979323846
enum { TAPS = 32, PHASES = 512, GAUSS = 1 << 18, REPLY = 9216 + TAPS };

chan_t chan;
chan_count chan_n;
void chan_usual(void) {
    chan = (chan_t){ .loss_db = 70.0, .ant_db = { 0.0, -3.0, -1.0, -6.0 }, .echo_db = -100.0, .noise_db = 7.0, .ppm = 1.145 };
}

typedef struct { int used; sim_t at; double hz, fs, size; int n; ar8030_cf *x; double lose; } wave; /* hz: its carrier; size: at antenna 0 */
static wave g_down[4], g_up[3];
static float g_taps[PHASES + 1][TAPS], g_gauss[GAUSS];

static double i0(double x) {
    double sum = 1.0, t = 1.0;
    for (int k = 1; k < 40; k++) t *= x * x / 4.0 / (k * k), sum += t;
    return sum;
}
static void tables(void) {
    static int ready;
    if (ready) return;
    ready = 1;
    for (int p = 0; p <= PHASES; p++) {
        double sum = 0.0, v[TAPS];
        for (int k = 0; k < TAPS; k++) {
            const double t = k - (TAPS / 2 - 1) - (double)p / PHASES, a = PI * t, w = t / (TAPS / 2.0);
            v[k] = (fabs(t) < 1e-9 ? 1.0 : sin(a) / a) * (fabs(w) >= 1.0 ? 0.0 : i0(7.0 * sqrt(1.0 - w * w)) / i0(7.0));
            sum += v[k];
        }
        for (int k = 0; k < TAPS; k++) g_taps[p][k] = (float)(v[k] / sum);
    }
    uint32_t r = 0x12345u;
    for (int i = 0; i < GAUSS; i += 2) {
        double u[2];
        for (int k = 0; k < 2; k++) r ^= r << 13, r ^= r >> 17, r ^= r << 5, u[k] = (r + 1.0) / 4294967297.0;
        const double m = sqrt(-2.0 * log(u[0]));
        g_gauss[i] = (float)(m * cos(2.0 * PI * u[1])), g_gauss[i + 1] = (float)(m * sin(2.0 * PI * u[1]));
    }
}
float chan_gauss(void) {
    static uint32_t at, left;
    if (!left) tables(), left = 509, at = sim_rand();
    left--;
    return g_gauss[at++ % GAUSS];
}

/* A wave through one path: `late` seconds, times `by`, onto n samples at fs from `from`, turned to the oscillator lo */
static void path(const wave *w, sim_t from, double fs, double lo, double late, ar8030_cf by, int n, const ar8030_cf *ant, int ants, ar8030_cf *out) {
    const double t0 = (double)(from - w->at) * 1e-12 - late, step = w->fs / fs;
    double pos = t0 * w->fs;
    int i = pos < -(TAPS / 2) ? (int)floor((-(TAPS / 2) - pos) / step) : 0;
    const double f = w->hz - lo;
    double a = 2.0 * PI * (fmod(f * (double)(from - w->at) * 1e-12, 1.0) - fmod(w->hz * late, 1.0) + f / fs * i);
    double c = cos(a), s = sin(a);
    const double dc = cos(2.0 * PI * f / fs), ds = sin(2.0 * PI * f / fs);
    ar8030_cf g[4];
    for (int k = 0; k < ants; k++) g[k] = (ar8030_cf){ ant[k].re * by.re - ant[k].im * by.im, ant[k].re * by.im + ant[k].im * by.re };
    pos += step * i;
    for (; i < n; i++, pos += step) {
        const double whole = floor(pos);
        const int at = (int)whole - (TAPS / 2 - 1);
        if (at >= w->n) break;
        const float *t = g_taps[(int)((pos - whole) * PHASES + 0.5)];
        float re = 0.0f, im = 0.0f;
        if (at >= 0 && at + TAPS <= w->n) for (int k = 0; k < TAPS; k++) re += t[k] * w->x[at + k].re, im += t[k] * w->x[at + k].im;
        else for (int k = 0; k < TAPS; k++) if (at + k >= 0 && at + k < w->n) re += t[k] * w->x[at + k].re, im += t[k] * w->x[at + k].im;
        const float r = (float)(re * c - im * s), q = (float)(re * s + im * c);
        for (int k = 0; k < ants; k++) out[i * ants + k].re += r * g[k].re - q * g[k].im, out[i * ants + k].im += r * g[k].im + q * g[k].re;
        const double nc = c * dc - s * ds;
        s = c * ds + s * dc, c = nc;
        if ((i & 1023) == 1023) { const double m = 1.0 / sqrt(c * c + s * s); c *= m, s *= m; }
    }
}
static int over(const wave *w, sim_t from, sim_t to) {
    return w->used && w->at < to + SIM_US && from < w->at + (sim_t)((w->n / w->fs + chan.echo_us * 1e-6) * 1e12) + 3 * SIM_US;
}
static void onto(const wave *w, sim_t from, double fs, double lo, int n, const ar8030_cf *ant, int ants, ar8030_cf *out) {
    if (!over(w, from, from + (sim_t)(n / fs * 1e12))) return;
    path(w, from, fs, lo, 0.0, (ar8030_cf){ (float)w->size, 0.0f }, n, ant, ants, out);
    if (chan.echo_db > -90.0) path(w, from, fs, lo, chan.echo_us * 1e-6, (ar8030_cf){ (float)(w->size * pow(10.0, chan.echo_db / 20.0)), 0.0f }, n, ant, ants, out);
}

/* ---- to the goggles ---- */

void chan_down(const air_burst *b) {
    static int next;
    wave *w = &g_down[next++ % 4];
    tables();
    chan_n.down++;
    w->used = 0;
    if (chan.down_off || sim_uniform() < chan.down_lose) { chan_n.down_lost++; return; }
    if (!w->x) w->x = malloc(SITL_DL_MOST * sizeof *w->x);
    const sitl_dl d = { .mhz = b->mhz, .mcs = b->mcs, .id = b->id, .announce = b->announce, .late = 0.0, .seed = b->frame + 1u };
    w->n = sitl_dl_make(&d, b->block, w->x);
    w->at = b->at, w->fs = sitl_dl_hz(b->mhz) * (1.0 + chan.ppm * 1e-6), w->hz = b->khz * 1e3 * (1.0 + chan.ppm * 1e-6);
    w->size = pow(10.0, ((b->dbm == 0xff ? 13 : b->dbm) - chan.loss_db) / 20.0);
    w->used = w->n > 0;
}
double chan_noise(double fs) { return pow(10.0, (-174.0 + chan.noise_db + 10.0 * log10(fs)) / 20.0); }
void chan_take(sim_t from, double fs, double lo_hz, int n, ar8030_cf (*out)[4]) {
    static const double k_turn[4] = { 0.7, 2.1, -1.3, 2.9 };
    ar8030_cf ant[4];
    for (int a = 0; a < 4; a++) {
        const double g = pow(10.0, chan.ant_db[a] / 20.0);
        ant[a] = (ar8030_cf){ (float)(g * cos(k_turn[a])), (float)(g * sin(k_turn[a])) };
    }
    memset(out, 0, (size_t)n * sizeof *out);
    for (int i = 0; i < 4; i++) onto(&g_down[i], from, fs, lo_hz, n, ant, 4, &out[0][0]);
}

/* ---- to the air unit ---- */

void chan_up(int first, sim_t at, uint32_t lo_khz, double dbm, const ar8030_ci16 *x, int n) {
    static wave *w;
    static int next;
    if (first) {
        tables();
        w = &g_up[next++ % 3];
        chan_n.up++;
        chan_n.up_dbm = dbm;
        w->used = 0;
        if (chan.up_off || sim_uniform() < chan.up_lose) { chan_n.up_lost++; w = NULL; return; }
        if (!w->x) w->x = malloc(REPLY * sizeof *w->x);
        double p = 0.0; /* by its preamble and training symbol, which all have */
        for (int i = 28; i < n; i++) p += (double)x[i].i * x[i].i + (double)x[i].q * x[i].q;
        p /= n > 28 ? n - 28 : 1;
        w->n = 0, w->at = at, w->fs = 5.6e6, w->hz = lo_khz * 1e3;
        w->size = p > 0.0 ? pow(10.0, (dbm - chan.loss_db) / 20.0) / sqrt(p) : 0.0;
        w->used = 1;
    }
    if (!w) return;
    for (int i = 0; i < n && w->n < REPLY; i++) w->x[w->n++] = (ar8030_cf){ x[i].i, x[i].q };
}
void chan_hear(sim_t from, uint32_t khz, int n, ar8030_cf *x) {
    static const ar8030_cf one = { 1.0f, 0.0f };
    tables();
    for (int i = 0; i < 3; i++) onto(&g_up[i], from, 5.6e6, khz * 1e3 * (1.0 + chan.ppm * 1e-6), n, &one, 1, x);
    const float up = (float)(1.0 / chan_noise(5.6e6));
    for (int i = 0; i < n; i++) x[i].re = x[i].re * up + 0.7071f * chan_gauss(), x[i].im = x[i].im * up + 0.7071f * chan_gauss();
}
