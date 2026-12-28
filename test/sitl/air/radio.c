/*
 * radio.c: a model of the AR8030 under Open8030's firmware. See radio.h.
 *
 * What is modelled is what the firmware waits for and what goes on the air: the registers as plain memory, the interrupts of the TDD frame
 * in their order, the two blocks of a broadcast from the packets the firmware hands over, sending a burst again when no reply confirmed it
 * (docs/status.md, "Resent blocks"), and the uplink's packets and headers by DMA and registers. The frame's times are computed from the
 * firmware's own window registers. Not modelled: calibration, gain control, ranging, the channel scan, interference in the air unit.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "radio.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#include "ar_boot.h"
#include "ar_factory.h"
#include "ar_rf_device.h"
#include "ar_sdio_device.h"
#include "ar_transport.h"
#include "ar_usb_device.h"

#define SITL_CHANNELS "4915000,4945000,4975000,5005000,5035000,5065000,5120000,5160000,5200000,5240000,5275000,5320000,5360000,5400000,5440000," \
    "5839000,5475000,5510000,5545000,5580000,5620000,5660000,5695000,5740000,5770000,5805000,5878000,5914000,5955000,5985000,6015000,6045000," \
    "6075000,6110000,6145000,6180000,6220000,6255000,6290000,6325000,6360000,6395000"
#include "config.json.h"

#define BB    0x0a110000u
#define TIMER 0xe000bff8u
enum { UNIT = 640 }; /* ns: the frame registers' */

extern int sitl_ap_dbm(void);
extern int sitl_radio_main(void);

void (*air_radio_send)(const air_burst *b);
void (*air_radio_hear)(sim_t from, uint32_t khz, int n, ar8030_cf *x);
double air_radio_ppm;
const char air_radio_told;

/* ---- registers ---- */

static struct { uint32_t address, value; } g_reg[1 << 14];
static uint32_t *reg(uint32_t address) {
    if (address >= BB && address < BB + 0x1000u) return (uint32_t *)(uintptr_t)(address & ~3u); /* (real memory: SET 100 writes there without asking) */
    uint32_t i = (address >> 2) * 2654435761u >> 18;
    while (g_reg[i].address && g_reg[i].address != address) i = (i + 1) & (sizeof g_reg / sizeof *g_reg - 1);
    g_reg[i].address = address;
    return &g_reg[i].value;
}
static uint32_t bb(uint32_t offset) { return *reg(BB + offset); }

static sim_t g_born;
static uint64_t ticks(void) { return (uint64_t)((double)(sim_now() - g_born) * 4e-5 * (1.0 + air_radio_ppm * 1e-6)); }

static air_radio_state g_look;
static uint8_t g_rx[4096];
static int g_rx_len;
static unsigned g_run; /* which start of the frame is on: events of the ones before are void */

static uint32_t irq_word(unsigned index) { return 0xe0801000u + (index + (index < 4u ? 72u : 76u)) * 4u; }
static void irq(unsigned index) { *reg(irq_word(index)) |= 1u; }

static void start_frame(sim_t burst);

uint32_t ar_rf_test_read(uint32_t address);
void ar_rf_test_write(uint32_t address, uint32_t value);
void ar_rf_test_start_dma(uint8_t *buffer, unsigned length);

uint32_t ar_rf_test_read(uint32_t address) {
    sim_spend(30 * SIM_NS);
    if (address == TIMER || address == TIMER + 4u) {
        const uint64_t t = ticks();
        *(volatile uint32_t *)(uintptr_t)TIMER = (uint32_t)t;
        return address == TIMER ? (uint32_t)t : (uint32_t)(t >> 32);
    }
    if (address == 0x001400a4u) return 4u; /* the one-time memory is ready at once: word 2 names the chip, the others are empty */
    if (address == 0x0014009cu) return *reg(0x00140098u) == 2u ? 1u << 16 : 0u;
    return *reg(address);
}

static sim_t units(uint32_t n) { return (sim_t)((double)n * UNIT * 1000.0 / (1.0 + air_radio_ppm * 1e-6)); }
static sim_t window(void) { return units(bb(0x970) & 0xffffu); }
static sim_t rest(void) { return units(3u * (bb(0x984) & 0xffffu) + (bb(0x980) & 0xffffu) + (bb(0xa10) & 0xffffu)); }

void ar_rf_test_write(uint32_t address, uint32_t value) {
    uint32_t *r = reg(address);
    const uint32_t was = *r;
    if (address >= 0xe0801000u && address < 0xe0802000u) { *r = value; return; }
    *r = value;
    if (address == BB + 0xd40u && (value >> 24) & ~(was >> 24)) { /* a segment of the packet for the encoder */
        extern void sitl_segment(uint32_t from, uint32_t length, uint32_t bits);
        sitl_segment(*reg(BB + 0xd44u), value & 0xffffu, value >> 24);
    }
    if (address == BB + 0x80cu) {
        /* the engines' flush requests are answered at once */
        *reg(BB + 0xfa8u) = (*reg(BB + 0xfa8u) & ~0x300u) | (value >> 2 & 3u) << 8;
        if ((was & 0xcu) == 0xcu) g_run++;            /* both let go: the frame begins anew */
    }
    if (address == BB + 0x800u && (was & 9u) && !(value & 9u) && g_look.up) { g_run++; start_frame(sim_now() + rest()); }
}

void ar_rf_test_start_dma(uint8_t *buffer, unsigned length) {
    memcpy(buffer, g_rx, length < (unsigned)g_rx_len ? length : (unsigned)g_rx_len);
    irq(13);
}

/* ---- the broadcast ---- */

typedef struct { uint8_t bytes[2][SITL_BLOCK_MOST]; int mhz, mcs, have, ids[2]; } frame_blocks;
static frame_blocks g_next, g_out;    /* being encoded; sent last */
static uint8_t g_packet[12288 + 64];
static int g_packet_len, g_encoding, g_newest, g_confirmed;
static sim_t g_t0;

static int mcs_of(int internal) {
    static const int8_t k[13] = { -99, -1, 0, -99, -99, 3, -99, 5, 6, -99, 8, -99, 10 };
    return internal >= 0 && internal < 13 ? k[internal] : -99;
}
static int parts_of(int mhz, int mcs) { /* what fpvos_rx.c finds: a CRC for so many code words */
    const int words = sitl_dl_bytes(mhz, mcs) / (mcs == 10 ? 192 : mcs == 5 || mcs == 8 ? 216 : 144);
    if (mhz == 5) return mcs == 6 || mcs == 8 ? (mcs == 6 ? 2 : 1) : mcs == 10 ? 3 : 1;
    const int n = words / 2 / (mcs == 5 || mcs == 8 ? 4 : 2);
    return n > 1 ? n : 1;
}

void sitl_segment(uint32_t from, uint32_t length, uint32_t bits);
void sitl_segment(uint32_t from, uint32_t length, uint32_t bits) {
    if (bits == 255u) return;
    if (bits == 1u) g_packet_len = 0;
    if (g_encoding && g_packet_len + (int)length <= (int)sizeof g_packet) {
        memcpy(g_packet + g_packet_len, (const void *)(uintptr_t)from, length);
        g_packet_len += (int)length;
    }
}

static uint16_t crc16(const uint8_t *p, int n) {
    uint16_t c = 0;
    for (int i = 0; i < n; i++) for (int b = 7; b >= 0; b--) c = (uint16_t)(c << 1 ^ ((c >> 15 ^ (p[i] >> b & 1)) & 1 ? 0x1021 : 0));
    return c;
}
/* The packet into its block: parts with 5 bytes ahead (in the first the length) and a CRC-16 behind */
static void encode_block(int half) {
    const int size = sitl_dl_bytes(g_next.mhz, g_next.mcs), parts = parts_of(g_next.mhz, g_next.mcs), part = size / parts, body = part - 7;
    uint8_t *out = g_next.bytes[half];
    memset(out, 0, (size_t)size);
    if (g_packet_len > parts * body) { sim_log("radio: a packet of %d bytes for %d", g_packet_len, parts * body); g_packet_len = 0; }
    for (int p = 0; p < parts; p++) {
        uint8_t *to = out + p * part;
        const int left = g_packet_len - p * body;
        if (p == 0) to[0] = (uint8_t)(g_packet_len >> 8), to[1] = (uint8_t)g_packet_len;
        if (left > 0) memcpy(to + 5, g_packet + p * body, (size_t)(left < body ? left : body));
        const uint16_t c = crc16(to, part - 2);
        to[part - 2] = (uint8_t)(c >> 8), to[part - 1] = (uint8_t)c;
    }
}

#define EVENT(name) static void name(void *run)
#define OURS() do { if ((uintptr_t)run != g_run || !g_look.up) return; } while (0)
static void later(sim_t when, void (*fn)(void *)) { sim_at(when, fn, (void *)(uintptr_t)g_run); }

EVENT(ev_encode2) { OURS(); if (g_encoding == 1) { encode_block(0); g_packet_len = 0; g_encoding = 2; irq(19); } }
EVENT(ev_control) {
    OURS();
    const int off = bb(0xb20) >> 30 & 1, was = g_out.have;
    static const int k_mhz[8] = { 0, 0, 5, 10, 20, 40, 0, 0 };
    const int mhz = k_mhz[bb(0xb20) & 7u], mcs = mcs_of((int)ar_rf_ap_information()->broadcast_mcs);
    g_encoding = 0;
    if (was && !off && !g_confirmed) {
        *reg(BB + 0xf64u) = (uint32_t)g_out.ids[0] << 20 | (uint32_t)g_out.ids[1] << 16; /* the same blocks again */
    } else {
        if (mcs == -99 || !mhz) { g_look.bad_mcs++; g_out.have = 0; return; }
        g_next.mhz = mhz, g_next.mcs = mcs;
        g_next.ids[0] = (g_newest + 1) & 15, g_next.ids[1] = (g_newest + 2) & 15;
        g_newest = g_next.ids[1];
        *reg(BB + 0xf64u) = (uint32_t)g_next.ids[0] << 20 | (uint32_t)g_next.ids[1] << 16;
        const int parts = parts_of(mhz, mcs);
        *reg(BB + 0xf5cu) = (uint32_t)((parts * (sitl_dl_bytes(mhz, mcs) / parts - 7)) & ~7) << 16;
        *reg(BB + 0xf70u) = 8u << 12;
        g_encoding = 1, g_packet_len = 0;
        irq(19);
    }
    *reg(BB + 0xf68u) = 8u << 4;
    irq(18);
}
EVENT(ev_send) {
    OURS();
    const uint32_t c0 = bb(0xb8c);
    const int command = c0 >> 8 & 15, life = (int)(c0 >> 12 & 15u) | (int)(c0 >> 16 & 1u) << 4;
    air_burst b = { .at = sim_now(), .khz = ar_rf_receive_information()->frequency_khz, .dbm = sitl_ap_dbm(), .id = (uint8_t)(bb(0xb84) >> 16),
                    .announce = command == 5 && life >= 1 && life <= 2 };
    if (g_encoding == 2) { encode_block(1); g_next.have = 1; g_out = g_next; }
    else if (g_encoding == 1) sim_log("radio: a block was not encoded in time");
    else b.again = 1;
    g_encoding = 0;
    if (g_out.have && !(bb(0x800) & 4u)) {
        b.mhz = g_out.mhz, b.mcs = g_out.mcs, b.block[0] = g_out.bytes[0], b.block[1] = g_out.bytes[1], b.frame = g_look.bursts;
        g_look.bursts++, g_look.resent += (uint32_t)b.again;
        g_look.khz = b.khz, g_look.mhz = b.mhz, g_look.mcs = b.mcs, g_look.dbm = b.dbm;
        if (air_radio_send) air_radio_send(&b);
    }
    g_confirmed = 0;
}
EVENT(ev_tx_end) { OURS(); irq(11); }
EVENT(ev_last_block) { OURS(); irq(17); }

EVENT(ev_uplink) {
    OURS();
    static ar8030_cf x[13000];
    static uint8_t air_id;
    sitl_ul u;
    const sim_t slot = units(bb(0xa10) & 0xffffu);
    const int n = (int)((double)slot * 5.6e-6) < 12600 ? (int)((double)slot * 5.6e-6) : 12600;
    if (!air_radio_hear || (bb(0x800) & 2u)) return;
    memset(x, 0, sizeof x);
    const sim_t from = sim_now() - slot;
    air_radio_hear(from, ar_rf_receive_information()->frequency_khz, n, x);
    air_id = (uint8_t)(bb(0xde0) & 0xffu);
    if (!sitl_ul_take(x, n, air_id, &u) || !u.head_ok) { g_look.no_reply++; return; }
    g_look.reply_hz = u.hz;
    g_look.reply_at_us = (double)(from - g_t0) / 1e6 + (u.at - 512) / 5.6;
    g_confirmed = 1;
    g_look.replies++;
    for (int w = 0; w < 3; w++) memcpy(reg(BB + 0xf04u + 4u * (uint32_t)w), u.info + 4 * w, 4);
    *reg(BB + 0xf00u) = 0x0096u; /* valid, user 0 */
    *reg(BB + 0xea0u) = 600u;
    irq(14);
    if (!u.data_ok) { g_look.replies_bad++; return; }
    g_rx_len = u.block[0] << 8 | u.block[1];
    if (!g_rx_len || g_rx_len > 137) { g_look.replies_bad++; return; }
    memcpy(g_rx, u.block + 5, (size_t)g_rx_len);
    *reg(BB + 0xf88u) = 1u;
    *reg(BB + 0xf90u) = (uint32_t)g_rx_len;
    *reg(BB + 0xfbcu) = 0u;
    irq(16);
    irq(12);
}

EVENT(ev_sweep) {
    OURS();
    irq(5);
    start_frame(sim_now() + rest());
}
/* The frame whose burst goes out at `burst` (a restart since makes these void) */
static void start_frame(sim_t burst) {
    const sim_t w = window();
    if (w < SIM_MS) return; /* not set up yet */
    later(burst - units(3u * (bb(0x984) & 0xffffu) + (bb(0x980) & 0xffffu)), ev_uplink); /* the end of the slot before */
    later(burst - 370 * SIM_US, ev_control);
    later(burst - 180 * SIM_US, ev_encode2);
    later(burst, ev_send);
    later(burst + w - 320 * SIM_US, ev_last_block);
    later(burst + w - 200 * SIM_US, ev_tx_end);
    later(burst + w, ev_sweep);
    g_t0 = burst;
}

/* ---- the bus ---- */

enum { PIPE = 1 << 18, OUT = 16 };
static uint8_t g_in[PIPE], g_taken[4096];
static uint32_t g_in_head, g_in_tail;
static struct { int len; sim_t at; uint8_t bytes[10400]; } g_q[OUT];
static uint32_t g_q_head, g_q_tail;

void air_radio_write(const uint8_t *data, size_t n) {
    for (size_t i = 0; i < n; i++) g_in[(g_in_tail + i) % PIPE] = data[i];
    g_in_tail += (uint32_t)n;
}
int air_radio_backlog(void) { return (int)(g_in_tail - g_in_head); }
size_t air_radio_read(uint8_t *data, size_t cap) {
    if (g_q_head == g_q_tail || g_q[g_q_head % OUT].at > sim_now()) return 0;
    const int n = g_q[g_q_head % OUT].len;
    if ((size_t)n > cap) abort();
    memcpy(data, g_q[g_q_head++ % OUT].bytes, (size_t)n);
    return (size_t)n;
}
static void tell(void *unused) { (void)unused; sim_wake(&air_radio_told); }

static void t_init(void) { }
static size_t t_receive(const uint8_t **data) {
    size_t n = 0;
    while (g_in_head != g_in_tail && n < sizeof g_taken) g_taken[n++] = g_in[g_in_head++ % PIPE];
    if (n) sim_spend((sim_t)n * 25 * SIM_NS); /* 40 MB/s */
    if (n) sim_wake(&air_radio_told);
    *data = g_taken;
    *(volatile uint32_t *)(uintptr_t)TIMER = (uint32_t)ticks();
    return n;
}
static int t_send(const uint8_t *data, size_t length) {
    if (g_q_tail - g_q_head == OUT || length > sizeof g_q[0].bytes) return -1;
    memcpy(g_q[g_q_tail % OUT].bytes, data, length);
    g_q[g_q_tail % OUT].len = (int)length;
    g_q[g_q_tail % OUT].at = sim_now() + 40 * SIM_US;
    g_q_tail++;
    sim_at(sim_now() + 40 * SIM_US, tell, NULL);
    return 0;
}
static unsigned t_room(void) { return OUT - (g_q_tail - g_q_head); }
static void t_fault(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { sim_log("radio: fault %x %x %x %x", a, b, c, d); }
static void t_progress(uint32_t s, uint32_t a, uint32_t b, uint32_t c) { if (s >= 0xc000) sim_log("radio: progress %x %x %x %x", s, a, b, c); }

const struct ar_transport *ar_transport_detect(void) {
    static const struct ar_transport k = { t_init, t_receive, t_send, t_room, t_fault, t_progress, OUT, 512, 2048, 0 };
    return &k;
}
static struct ar_sdio_stats g_sdio;
static struct ar_usb_stats g_usb;
const struct ar_sdio_stats *ar_sdio_statistics(void) { return &g_sdio; }
unsigned ar_sdio_tx_room(void) { return t_room(); }
uint32_t ar_sdio_active_ticks(void) { return 0; }
const struct ar_usb_stats *ar_usb_statistics(void) { return &g_usb; }

int ar_factory_device_read(const struct ar_flash_part *parts, size_t count, uint8_t record[8], struct ar_factory_info *info) {
    (void)parts, (void)count, (void)record;
    info->stage = AR_FACTORY_PARTITION; /* no factory record: the configuration's own rows */
    return -2;
}
int ar_factory_device_flash_read(uint32_t capacity, uint32_t offset, uint8_t *out, size_t length) {
    (void)capacity, (void)offset, (void)out, (void)length;
    return -95;
}

void sitl_air_idle(void);
void sitl_air_idle(void) { sim_spend(3 * SIM_US); }

static void *boot(void *unused) {
    (void)unused;
    sitl_radio_main();
    return NULL;
}

void air_radio_start(void) {
    air_radio_off();
    static int mapped;
    if (!mapped) {
        void *a = mmap((void *)0xe000b000u, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        void *b = mmap((void *)0x200000u, 16384, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        void *c = mmap((void *)(uintptr_t)BB, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        if (a == MAP_FAILED || b == MAP_FAILED || c == MAP_FAILED) abort();
        mapped = 1;
    }
    memset((void *)0x200000u, 0, 16384);
    memcpy((void *)0x200000u, k_config, sizeof k_config);
    memset(g_reg, 0, sizeof g_reg);
    memset((void *)(uintptr_t)BB, 0, 4096);
    /* what a start of the chip leaves for the firmware to find */
    *reg(0x0a104080u) = 0x80000000u;
    *reg(0x0a1060c8u) = 0x80000000u;
    *reg(BB + 0xe0u) = 0xff00006fu;
    *reg(BB + 0x360u) = 6u;
    *reg(BB + 0xfa4u) = 0xaa991007u;
    g_born = sim_now();
    g_in_head = g_in_tail = g_q_head = g_q_tail = 0;
    memset(&g_look, 0, sizeof g_look);
    memset(&g_out, 0, sizeof g_out);
    g_look.up = 1, g_run++, g_encoding = 0, g_confirmed = 0, g_newest = 0;
    sim_spawn(SIM_AIR_RADIO, "open8030", boot, NULL);
}
void air_radio_off(void) {
    g_look.up = 0, g_run++;
    sim_kill_side(SIM_AIR_RADIO);
}
const air_radio_state *air_radio_look(void) {
    const struct ar_rf_rx_info *const r = ar_rf_receive_information();
    const struct ar_rf_ap_info *const a = ar_rf_ap_information();
    sim_log("radio: headers %u right %u wrong %u empty, last %08x %08x %08x; phy %u, rates asked %u, uplink packets %u, connects %u", r->matching_control_headers, r->bad_control_headers,
            r->empty_control_headers, r->last_control_words[0], r->last_control_words[1], r->last_control_words[2], a->uplink_phy, a->mcs_requests, a->uplink_packets, a->connects);
    g_look.connected = ar_rf_ap_information()->state == 2;
    g_look.retx_off = ar_rf_ap_information()->retx_disables;
    return &g_look;
}
