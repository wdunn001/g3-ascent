/* unit.c: see unit.h. SPDX-License-Identifier: AGPL-3.0-or-later */
#include "unit.h"

#include <errno.h>
#include <linux/spi/spidev.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../posix.h"
#include "bus.h"
#include "camera.h"
#include "radio.h"

int kestrel_air_main(int argc, char **argv);

enum { D_FC = 1, D_VENC, D_MEM, D_IMU, PICTURES = 4096 };
air_world air_around = { .temp_c = 55 };
air_unit_state cam_look;
static char g_root[300];
static int g_powered, g_reboot;
static uint32_t g_life;

const air_unit_state *air_unit_look(void) { cam_look.bus_lost = bus_lost; return &cam_look; }

/* ---- pictures ---- */

static air_picture g_pic[PICTURES];
static uint64_t fnv(uint64_t h, const uint8_t *p, size_t n) { while (n--) h = (h ^ *p++) * 0x100000001b3ull; return h; }
#define FNV 0xcbf29ce484222325ull
uint64_t air_picture_hash(const uint8_t *au, size_t n) { return fnv(FNV, au, n); }
void cam_picture(uint32_t number, const uint8_t *s, uint32_t n, int k, int key, int w, int h) {
    air_picture *p = &g_pic[number % PICTURES];
    if (!k) *p = (air_picture){ .number = number, .hash = FNV, .key = key, .w = w, .h = h };
    p->hash = fnv(p->hash, s, n), p->bytes += n;
    if (p->slices == 32) abort();
    p->slice[p->slices].bytes = n, p->slice[p->slices++].hash = fnv(FNV, s, n);
}
int air_picture_lacks(const air_picture *p, const uint8_t *au, size_t n) {
    int lacks = 0;
    for (int k = 0; k < p->slices; k++) {
        const uint32_t b = p->slice[k].bytes;
        if (n >= b && fnv(FNV, au, b) == p->slice[k].hash) au += b, n -= b; else lacks++;
    }
    return n ? -1 : lacks;
}
const air_picture *air_unit_picture(uint32_t number) { const air_picture *p = &g_pic[number % PICTURES]; return number && p->number == number ? p : NULL; }
int air_picture_number(const uint8_t *au, size_t n, uint32_t *number) {
    for (size_t i = 0; i + 15 <= n; i++) {
        if (au[i] || au[i + 1] || au[i + 2] || au[i + 3] != 1 || (au[i + 4] >> 1 & 63) >= 32) continue;
        *number = 0;
        for (int k = 0; k < 8; k++) *number = *number << 4 | (au[i + 7 + (size_t)k] & 15u);
        return 0;
    }
    return -1;
}

/* ---- the encoder's descriptor ---- */

static const char g_slice;
uint64_t cam_us(void) { return 1000000000ull + (uint64_t)(sim_now() / SIM_US); }
void cam_wait(uint64_t us) { const uint64_t n = cam_us(); if (us > n) sim_sleep((sim_t)(us - n) * SIM_US); }
void cam_wake(void) { sim_wake(&g_slice); }
uint32_t cam_seed(void) { return sim_rand(); }
extern int sh_open(const char *path, int flags, ...);
int cam_open(void) { return sh_open("/dev/venc", 2); }

/* ---- the flight controller: Betaflight, as far as it is asked ---- */

static struct { uint8_t q[8192]; uint32_t head, tail; sim_t line; uint32_t draw; sim_t drawn; } g_fc;
static void fc_put(int cmd, const uint8_t *p, int n) {
    uint8_t f[262] = { '$', 'M', '>', (uint8_t)n, (uint8_t)cmd };
    if (n) memcpy(f + 5, p, (size_t)n);
    for (int i = 3; i < 5 + n; i++) f[5 + n] ^= f[i];
    if (sizeof g_fc.q - (g_fc.tail - g_fc.head) < (size_t)n + 6u) return;
    for (int i = 0; i < n + 6; i++) g_fc.q[g_fc.tail++ % sizeof g_fc.q] = f[i];
}
void air_osd_text(uint32_t draw, int row, int cols, char *out) {
    for (int c = 0; c < cols; c++) out[c] = (char)(33u + (draw * 7u + (uint32_t)row * 13u + (uint32_t)c) % 90u);
    out[cols] = 0;
}
static void fc_asked(int cmd) {
    uint8_t p[32] = { 0 };
    switch (cmd) {
    case 101: p[0] = 125, p[6] = (uint8_t)(air_around.armed != 0), p[11] = 12; fc_put(cmd, p, 16); break;
    case 130: p[0] = 4, p[1] = 0x14, p[2] = 5, p[3] = 158, p[9] = 0x18, p[10] = 6; fc_put(cmd, p, 11); break;
    case 109: p[0] = 100; fc_put(cmd, p, 6); break;
    case 106: p[0] = 1, p[1] = 9; fc_put(cmd, p, 18); break;
    case 107: p[0] = 42; fc_put(cmd, p, 5); break;
    case 110: p[0] = 158; fc_put(cmd, p, 9); break;
    case 119: p[0] = 0, p[1] = 1; fc_put(cmd, p, 2); break;
    case 3: p[0] = 25, p[1] = 12; fc_put(cmd, p, 3); break;
    case 2: fc_put(cmd, (const uint8_t *)"BTFL", 4); break;
    case 102: fc_put(cmd, p, 18); break;
    default: break;
    }
}
static void fc_draw(void) {
    if (!air_around.osd_hz || sim_now() - g_fc.drawn < SIM_S / air_around.osd_hz || g_fc.tail != g_fc.head) return;
    g_fc.drawn = sim_now();
    uint8_t p[80] = { 2 };
    fc_put(182, p, 1);
    const uint32_t d = ++g_fc.draw;
    cam_look.draws = d;
    for (int r = 0; r < air_around.osd_rows; r++) {
        p[0] = 3, p[1] = (uint8_t)r, p[2] = 0, p[3] = 0;
        air_osd_text(d, r, air_around.osd_cols, (char *)p + 4);
        fc_put(182, p, 4 + air_around.osd_cols);
    }
    p[0] = 4;
    fc_put(182, p, 1);
}
static long fc_read(uint8_t *out, size_t cap) { /* 115200 baud */
    fc_draw();
    if (g_fc.head == g_fc.tail) { g_fc.line = sim_now(); return 0; }
    size_t n = (size_t)((sim_now() - g_fc.line) / (87 * SIM_US));
    if (n > cap) n = cap;
    if (n > g_fc.tail - g_fc.head) n = g_fc.tail - g_fc.head;
    for (size_t i = 0; i < n; i++) out[i] = g_fc.q[g_fc.head++ % sizeof g_fc.q];
    g_fc.line += (sim_t)n * 87 * SIM_US;
    return (long)n;
}

/* ---- the process's devices ---- */

static int device(const char *path) {
    if (!strcmp(path, "/dev/ttyAMA1")) return D_FC;
    if (!strcmp(path, "/dev/venc")) return D_VENC;
    if (!strcmp(path, "/dev/mem")) return D_MEM;
    if (!strcmp(path, "/dev/spidev0.0")) return D_IMU;
    if (!strncmp(path, "/dev/", 5)) { errno = ENOENT; return -1; }
    return 0;
}
static long dev_read(int fd, void *out, size_t cap) { return sh_device(fd) == D_FC ? fc_read(out, cap) : 0; }
static long dev_write(int fd, const void *data, size_t n) {
    const uint8_t *p = data;
    if (sh_device(fd) == D_FC) for (size_t i = 0; i + 6 <= n; i += 6) if (p[i] == '$' && p[i + 1] == 'M' && p[i + 2] == '<') fc_asked(p[i + 4]);
    return (long)n;
}
static int dev_poll(int fd, short events, sim_t until) {
    (void)events;
    if (sh_device(fd) != D_VENC) return -1;
    while (!cam_ready()) if ((until >= 0 && sim_now() >= until) || !sim_wait(&g_slice, until)) return cam_ready();
    return 1;
}
/* The camera's ICM-40609-D, lying still: its FIFO has a sample each millisecond */
static struct { uint8_t reg[128]; uint64_t read; } g_imu;
static void spi(const uint8_t *tx, uint8_t *rx, uint32_t n) {
    const uint64_t now = (uint64_t)(sim_now() / SIM_MS);
    const uint32_t r = tx[0] & 0x7fu;
    memset(rx, 0, n);
    if (!(tx[0] & 0x80u)) { if (r == 0x4bu) g_imu.read = now; else if (r != 0x11u) g_imu.reg[r] = tx[1]; return; }
    if (now - g_imu.read > 128u) g_imu.read = now - 128u;
    const uint32_t have = 16u * (uint32_t)(now - g_imu.read);
    if (r == 0x75u) rx[1] = 0x3b;
    else if (r == 0x2eu) rx[1] = (uint8_t)(have >> 8), rx[2] = (uint8_t)have;
    else if (r == 0x30u) for (uint32_t i = 1; i + 16u <= n && g_imu.read < now; i += 16u, g_imu.read++) {
        const uint32_t us = (uint32_t)(g_imu.read * 1000u);
        rx[i] = 0x68, rx[i + 5] = 4, rx[i + 14] = (uint8_t)(us >> 8), rx[i + 15] = (uint8_t)us;
        for (int k = 2; k <= 12; k += 2) rx[i + (uint32_t)k] = (uint8_t)(sim_rand() & 7u);
    } else for (uint32_t i = 1; i < n; i++) rx[i] = g_imu.reg[(r + i - 1u) & 127u];
}
static int dev_ioctl(int fd, unsigned long what, void *arg) {
    if (sh_device(fd) == D_IMU) {
        if (what == SPI_IOC_MESSAGE(1)) { const struct spi_ioc_transfer *t = arg; spi((const uint8_t *)(uintptr_t)t->tx_buf, (uint8_t *)(uintptr_t)t->rx_buf, t->len); }
        return 0;
    }
    errno = ENOTTY;
    return -1;
}
static int shell(const char *what) {
    if (!strcmp(what, "reboot")) g_reboot = 1;
    return 0;
}
/* The one piece of memory that is looked at: the clock of the sensor, and the SoC's thermometer (backends/hisilicon/platform.c) */
static uint32_t g_regs[0x10000 / 4];
void *air_mmap(void *at, size_t n, int prot, int flags, int fd, long off);
void *air_mmap(void *at, size_t n, int prot, int flags, int fd, long off) {
    (void)at, (void)prot, (void)flags, (void)off;
    return sh_device(fd) == D_MEM && n <= sizeof g_regs ? g_regs : (void *)-1;
}
int air_munmap(void *at, size_t n);
int air_munmap(void *at, size_t n) { (void)at, (void)n; return 0; }

static void put(const char *path, const char *text) { sh_file(g_root, path, text, strlen(text)); }
void air_unit_key(int pressed) { put("/sys/class/gpio/gpio0/value", pressed ? "0" : "1"); }
void air_unit_files(const char *root) {
    snprintf(g_root, sizeof g_root, "%s", root);
    put("/usrdata/fpv/fpv_board_type", "482\n");
    put("/sys/module/arlink/parameters/fw_name", "open8030.img\n");
    put("/sys/class/misc/arlink0/stats", "bus_errors 0\ntx_frames 1\nuploads 1\n");
    put("/sys/class/gpio/gpio63/value", "0"), put("/sys/class/gpio/gpio8/value", "0");
    put("/etc/app.version", "APP_VERSION=18.21.10\n");
    put("/factory/.keep", ""), put("/tmp/.keep", "");
    char p[600];
    (void)remove(sh_path(root, "/factory/fpv_config.json", p, sizeof p)), (void)remove(sh_path(root, "/factory/user_cfg.json", p, sizeof p));
    air_unit_key(0);
}
int air_unit_file(const char *path, char *out, size_t cap) {
    char p[600];
    FILE *f = fopen(sh_path(g_root, path, p, sizeof p), "rb");
    if (!f) return -1;
    const size_t n = fread(out, 1, cap - 1, f);
    fclose(f);
    out[n] = 0;
    return (int)n;
}

/* ---- power, and the script that starts kestrel-air ---- */

static void start(void) {
    static const sh_process k = { .root = g_root, .ioctl = dev_ioctl, .poll = dev_poll, .device = device, .read = dev_read, .write = dev_write, .system = shell };
    char *argv[] = { "kestrel-air", "--tx-mode", "ar8030", "--imu", getenv("AIR_VERBOSE") ? "--bb-verbose" : NULL };
    SIM_FRESH(air_host);
    memset(&g_fc, 0, sizeof g_fc), memset(&g_imu, 0, sizeof g_imu);
    cam_look.starts++;
    sh_start(SIM_AIR_HOST, &k, "kestrel-air", kestrel_air_main, argv[4] ? 5 : 4, argv);
}
static void *life(void *mine) {
    const uint32_t me = (uint32_t)(uintptr_t)mine;
    air_radio_start();
    sim_sleep(AIR_BOOT);
    if (g_life == me) start();
    while (g_life == me) {
        g_regs[2] = (uint32_t)((air_around.temp_c + 40) * 784 / 165 + 128);
        sim_sleep(100 * SIM_MS);
        if (g_life != me || (sh_running(SIM_AIR_HOST) && !g_reboot)) continue;
        if (!g_reboot) cam_look.exits++;
        if (g_reboot || sh_status(SIM_AIR_HOST) == 2) {
            cam_look.reboots++;
            air_unit_off();
            sim_sleep(2 * SIM_S);
            if (!g_powered) air_unit_on();
            return NULL;
        }
        sim_sleep(SIM_S);
        if (g_life == me) start();
    }
    return NULL;
}
void air_unit_on(void) {
    if (g_powered) return;
    g_powered = 1, g_reboot = 0;
    sim_spawn(SIM_WORLD, "air unit", life, (void *)(uintptr_t)++g_life);
}
void air_unit_off(void) {
    g_life++, g_powered = g_reboot = 0, cam_look.camera = 0;
    sh_kill(SIM_AIR_HOST);
    air_radio_off();
}
