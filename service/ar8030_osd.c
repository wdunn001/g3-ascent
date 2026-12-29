/*
 * ar8030_osd.c — fpvOS FE A5 telemetry/OSD parser and CRC-32C air command builder.
 *
 * Derived from apoorv1in/fpvDROID native/ar8030/osd.h & native/fpvos/reply_make.h
 * (GPL-2.0-or-later).
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include "ar8030_osd.h"
#include "fpvos_video.h"

#include <string.h>

static uint8_t crc8_dvb_s2(uint8_t crc, uint8_t v) {
    crc ^= v;
    for (int i = 0; i < 8; i++) {
        unsigned v2 = (unsigned)crc << 1;
        crc = (uint8_t)((crc & 0x80u) ? (v2 ^ 0xd5u) : v2);
    }
    return crc;
}

static int apply_osd_frame(ar8030_osd_parser *p, const uint8_t *payload, size_t size) {
    if (size < 3u || payload[0] != 0x35u) return 0;
    memset(p->screen.cell, 0, sizeof p->screen.cell);
    memset(p->screen.attr, 0, sizeof p->screen.attr);
    for (size_t i = 3u; i + 4u <= size;) {
        size_t total = payload[i];
        size_t row = payload[i + 1u];
        size_t col = payload[i + 2u];
        if (total < 4u || i + total > size) break;
        for (size_t k = 0u; k + 4u < total; k++) {
            if (row < (size_t)AR8030_OSD_ROWS && col + k < (size_t)AR8030_OSD_COLS) {
                p->screen.cell[row][col + k] = payload[i + 4u + k];
                p->screen.attr[row][col + k] = payload[i + 3u];
            }
        }
        i += total;
    }
    p->screen.count++;
    return 1;
}

static int msp_restart(ar8030_osd_parser *p, uint8_t v) {
    p->msp_len = 0u;
    if (v == '$') p->msp_buf[p->msp_len++] = v;
    return 0;
}

static int msp_feed_byte(ar8030_osd_parser *p, uint8_t v) {
    if (p->msp_len >= sizeof p->msp_buf) return msp_restart(p, v);
    p->msp_buf[p->msp_len++] = v;
    size_t n = p->msp_len;

    if ((n == 1u && v != '$') ||
        (n == 2u && v != 'X') ||
        (n == 3u && v != '>' && v != '<')) {
        return msp_restart(p, v);
    }
    if (n < 8u) return 0;

    size_t size = (size_t)p->msp_buf[6] | ((size_t)p->msp_buf[7] << 8);
    if (size > AR8030_MSP_MAX_SIZE) return msp_restart(p, v);
    if (n < 9u + size) return 0;

    uint8_t crc = 0u;
    for (size_t i = 3u; i + 1u < n; i++) crc = crc8_dvb_s2(crc, p->msp_buf[i]);
    uint16_t func = (uint16_t)((uint16_t)p->msp_buf[4] | ((uint16_t)p->msp_buf[5] << 8));
    int ok = (crc == p->msp_buf[n - 1u]) && (func == 182u) &&
             apply_osd_frame(p, p->msp_buf + 8u, size);
    p->msp_len = 0u;
    return ok;
}

void ar8030_osd_init(ar8030_osd_parser *p) {
    if (!p) return;
    memset(p, 0, sizeof *p);
    p->air.temp_c = AR8030_NO_TEMP;
    p->air.low_power = p->air.encoder = p->air.camera_off = p->air.paused = -1;
    p->air.low_setting = -1;
}

/* The value of a "key=value" line, if it is this key's */
static const char *value_of(const char *l, const char *e, const char *key) {
    const size_t n = strlen(key);
    return (size_t)(e - l) > n && !memcmp(l, key, n) && l[n] == '=' ? l + n + 1u : NULL;
}

/* "rotate,ev,wb,..." */
static uint32_t camera_has(const char *v, const char *e) {
    static const struct { const char *name; uint32_t bit; } k_names[] = {
        { "rotate", AR8030_CAM_ROTATE }, { "scene", AR8030_CAM_SCENE }, { "ev", AR8030_CAM_EV }, { "wb", AR8030_CAM_WB },
        { "wb_lock", AR8030_CAM_WB_LOCK }, { "sat", AR8030_CAM_SAT }, { "contrast", AR8030_CAM_CONTRAST },
        { "sharpness", AR8030_CAM_SHARPNESS }, { "3dnr", AR8030_CAM_3DNR }, { "focus", AR8030_CAM_FOCUS },
    };
    uint32_t has = 0u;
    while (v < e) {
        const char *to = memchr(v, ',', (size_t)(e - v));
        if (!to) to = e;
        for (size_t i = 0u; i < sizeof k_names / sizeof k_names[0]; i++)
            if (strlen(k_names[i].name) == (size_t)(to - v) && !memcmp(v, k_names[i].name, (size_t)(to - v))) has |= k_names[i].bit;
        v = to + 1;
    }
    return has;
}

/* What the air unit is and has (kestrel-air's KA_MSG_INFO): "key=value" lines. Only a whole one counts, by its CRC */
static void info_read(ar8030_osd_parser *p, size_t body) {
    static const struct { const char *key; uint32_t bit; } k_flags[] = {
        { "maxexp", AR8030_AIR_MAXEXP }, { "antiflicker", AR8030_AIR_FLICKER }, { "pwr400", AR8030_AIR_PWR400 },
    };
    ar8030_air_report *a = &p->air;
    const uint8_t *f = p->info, *end = f + 6u + body;
    const uint32_t crc = (uint32_t)end[1] | (uint32_t)end[2] << 8 | (uint32_t)end[3] << 16 | (uint32_t)end[4] << 24;
    if (ar8030_crc32c_raw(f, 7u + body) != crc) return;
    static const struct { const char *key; int need; } k_videos[] = {
        { "50fps", FPVOS_VIDEO_50 }, { "720p90", FPVOS_VIDEO_720P90 }, { "864p144", FPVOS_VIDEO_864P144 }, { "1080p120", FPVOS_VIDEO_1080P120 },
    };
    int listed = 0, named = 0;
    uint32_t wide = 0u, narrow = 0u, keys = 0u; /* 16:9, 4:3 */
    a->has = a->run = 0u;
    a->strips = a->strips_now = 0u;
    a->camlock = 0.0f;
    a->videos_listed = 0;
    for (const char *l = (const char *)f + 7, *stop = (const char *)end; l < stop;) {
        const char *e = memchr(l, '\n', (size_t)(stop - l)), *v;
        if (!e) e = stop;
        if ((v = value_of(l, e, "model"))) {
            const size_t size = (size_t)(e - v) < sizeof a->model ? (size_t)(e - v) : sizeof a->model - 1u;
            for (size_t i = 0u; i < size; i++) a->model[i] = v[i] >= 0x20 && v[i] < 0x7f ? v[i] : '?';
            a->model[size] = 0;
            named = 1;
        } else if ((v = value_of(l, e, "cam_ctrl"))) {
            a->has |= camera_has(v, e);
            listed = 1;
        } else if ((v = value_of(l, e, "run"))) {
            for (; v < e; v++) a->run = a->run << 4 | (uint32_t)(*v >= '0' && *v <= '9' ? *v - '0' : *v >= 'a' && *v <= 'f' ? *v - 'a' + 10 : 0);
        } else if ((v = value_of(l, e, "strips"))) { /* "now/most" */
            if (e - v == 3 && v[0] >= '1' && v[0] <= '9' && v[1] == '/' && v[2] >= '1' && v[2] <= '9') {
                if (v[0] <= v[2]) { /* it cannot send more than the most it can */
                    a->strips_now = (uint8_t)(v[0] - '0');
                    a->strips = (uint8_t)(v[2] - '0');
                }
            }
        } else if ((v = value_of(l, e, "camlock"))) {
            float part = 1.0f;
            int point = 0;
            for (; v < e && (*v == '.' || (*v >= '0' && *v <= '9')); v++) {
                if (*v == '.') point = 1;
                else if (point) a->camlock += (part *= 0.1f) * (float)(*v - '0');
                else if (a->camlock < 1000.0f) a->camlock = a->camlock * 10.0f + (float)(*v - '0');
            }
        } else if ((v = value_of(l, e, "radiofw"))) {
            if (e - v == 5 && !memcmp(v, "stock", 5u)) a->has |= AR8030_AIR_STOCK_RADIO;
        } else if ((v = value_of(l, e, "modes"))) {
            wide = fpvos_video_list(v, e);
            a->videos_listed = 1;
        } else if ((v = value_of(l, e, "4x3"))) {
            narrow = fpvos_video_list(v, e);
        } else {
            for (size_t i = 0u; i < sizeof k_flags / sizeof k_flags[0]; i++)
                if ((v = value_of(l, e, k_flags[i].key)) && *v == '1') a->has |= k_flags[i].bit;
            for (size_t i = 0u; i < sizeof k_videos / sizeof k_videos[0]; i++)
                if ((v = value_of(l, e, k_videos[i].key)) && *v == '1') keys |= fpvos_video_need(k_videos[i].need);
        }
        l = e + 1;
    }
    a->videos = narrow | (a->videos_listed ? wide : keys);
    a->models += (uint32_t)named;
    if (!listed && !strstr(a->model, "P1 Air")) a->has |= AR8030_CAM_UNLISTED; /* (a P1 Air that lists none applies none) */
    a->infos++;
}

#define HEADER 7u   /* FE A5 sum seq len len type */
#define REPORT 45u  /* as much of a type-4 or type-5 message as is read */

static int header_sum_ok(const uint8_t *d) { return d[2] == (uint8_t)(d[3] + d[4] + d[5]); }

/* Whether `n` bytes can be the beginning of a message, and of a type-0x50 one */
static int message_begins(const uint8_t *h, size_t n) {
    return h[0] == 0xfeu && (n < 2u || h[1] == 0xa5u) && (n < 6u || header_sum_ok(h));
}
static int info_begins(const uint8_t *h, size_t n) { return message_begins(h, n) && (n < HEADER || h[6] == 0x50u); }

/* It is longer than a packet may be: gathered on the side, so that a lost piece costs nothing else. The next one comes 2 s later.
 * The radio fills its packets from a byte stream, so the header may be cut anywhere too. */
static void info_push(ar8030_osd_parser *p, const uint8_t *d, size_t n) {
    if (n >= 6u && d[0] == 0xfeu && d[1] == 0xa5u && header_sum_ok(d)) p->info_len = 0u; /* another message: the rest got lost */
    for (size_t i = 0u; i < n;) {
        if (p->info_len < 7u) {
            p->info[p->info_len++] = d[i++];
            while (p->info_len && !info_begins(p->info, p->info_len)) memmove(p->info, p->info + 1u, --p->info_len);
        }
        if (p->info_len < 7u) continue;
        const size_t body = (size_t)((uint32_t)p->info[4] | (uint32_t)p->info[5] << 8) >> 4, all = body + 11u;
        if (all > sizeof p->info) {
            p->info_len = 0u;
            continue;
        }
        const size_t left = all - p->info_len, take = left < n - i ? left : n - i;
        memcpy(p->info + p->info_len, d + i, take);
        p->info_len += take;
        i += take;
        if (p->info_len < all) return;
        p->info_len = 0u;
        info_read(p, body);
    }
}

/* The flight controller's bytes in a type-2 message: `want` of them, of which `d` has the first `n`. Keeps count of what the next
 * packet has to bring. Returns 1 if a screen is complete. */
static int msp_piece(ar8030_osd_parser *p, const uint8_t *d, size_t n, size_t want) {
    const size_t take = want < n ? want : n;
    int fresh = 0;
    for (size_t k = 0u; k < take; k++) fresh |= msp_feed_byte(p, d[k]);
    p->msp_left = want - take;
    return fresh;
}

/* One message, of which `d` has the first `n` bytes: at least its header. Returns how many bytes it takes up, which may be more than
 * `n`, or 2 if it is none that is read here. A report (type 4 or 5) that is cut before its last needed byte is left out: it has no
 * checksum over its body to tell a wrong rest by, and comes again. */
static size_t message(ar8030_osd_parser *p, const uint8_t *d, size_t n, int *fresh) {
    const size_t len = (size_t)((uint32_t)d[4] | ((uint32_t)d[5] << 8)) >> 4;
    const uint8_t type = d[6];
    if (type == 5u && len >= 34u && n >= 21u) {
        int t = (int)(int8_t)d[7];
        p->air.temp_c = (t == 0 || t == 127) ? AR8030_NO_TEMP : t;
        p->air.power = (uint16_t)((uint16_t)d[15] | ((uint16_t)d[16] << 8));
        if (n >= 37u && d[36] != 0u) {
            float cur = (float)d[36] / 4.0f;
            p->air.dbm4 = d[36];
            p->air.dbm = (p->air.dbm != 0.0f) ? (p->air.dbm + (cur - p->air.dbm) / 4.0f) : cur;
        }
        const int state = n >= 36u;
        p->air.low_power = state ? (int8_t)(d[35] & 1u) : (int8_t)-1;
        p->air.encoder = state ? (int8_t)(d[35] >> 1 & 1u) : (int8_t)-1;
        p->air.camera_off = state ? (int8_t)(d[35] >> 3 & 1u) : (int8_t)-1;
        p->air.paused = state ? (int8_t)(d[35] >> 2 & 1u) : (int8_t)-1;
        if (len >= 39u && n >= REPORT) {
            p->air.no_picture = d[43];
            p->air.not_sent = d[44] & 15u;
        }
        p->air.count++;
        return HEADER + len;
    }
    if (type == 4u && len >= 16u && n >= 22u) {
        p->air.low_setting = (int8_t)(d[21] & 1u);
        p->air.fine_power = d[7] == 'K' && d[8] == 'A' && (d[10] & 0x80u);
        p->air.p864 = d[7] == 'K' && d[8] == 'A' && (d[10] & 0x40u);
        p->air.versions++;
        return HEADER + len;
    }
    if (type == 2u && len && (HEADER + len <= n || header_sum_ok(d))) {
        /* the length counts the type byte: one byte more would put a 0 into every screen longer than one message */
        *fresh |= msp_piece(p, d + HEADER, n - HEADER, len - 1u);
        return HEADER + len;
    }
    return 2u;
}

/* Keeps what may be the beginning of a header until the next packet brings the rest */
static void head_keep(ar8030_osd_parser *p, const uint8_t *h, size_t n) {
    memmove(p->head, h, n);
    p->head_len = n;
}

int ar8030_osd_push(ar8030_osd_parser *p, const uint8_t *d, size_t n) {
    if (!p || !d || !n) return 0;
    int fresh = 0;
    size_t i = 0u;
    info_push(p, d, n);
    if (n >= 6u && message_begins(d, n)) {
        if (p->msp_left) p->msp_left = p->msp_len = 0u; /* another message: the rest got lost, and that screen */
        p->head_len = 0u;
    }
    if (p->head_len) { /* the messages that begin in the last packet's end */
        uint8_t h[HEADER - 1u + REPORT];
        const size_t have = p->head_len, take = n < REPORT ? n : REPORT, all = have + take;
        size_t j = 0u;
        memcpy(h, p->head, have);
        memcpy(h + have, d, take);
        p->head_len = 0u;
        while (j < have) {
            if (!message_begins(h + j, all - j)) {
                j++;
            } else if (all - j < HEADER) {
                head_keep(p, h + j, all - j);
                return fresh;
            } else {
                j += message(p, h + j, all - j, &fresh);
            }
        }
        i = p->msp_left ? take : j - have < n ? j - have : n;
    }
    if (p->msp_left) {
        const size_t left = p->msp_left;
        fresh |= msp_piece(p, d + i, n - i, left);
        i += left < n - i ? left : n - i;
    }
    while (i < n) {
        if (n - i < HEADER) {
            if (message_begins(d + i, n - i)) {
                head_keep(p, d + i, n - i);
                break;
            }
            i++;
        } else if (d[i] != 0xfeu || d[i + 1u] != 0xa5u) {
            i++;
        } else {
            i += message(p, d + i, n - i, &fresh);
        }
    }
    return fresh;
}

uint32_t ar8030_crc32c_raw(const uint8_t *data, size_t len) {
    uint32_t c = 0u;
    for (size_t i = 0u; i < len; i++) {
        c ^= data[i];
        for (int b = 0; b < 8; b++) {
            c = (c & 1u) ? ((c >> 1) ^ 0x82f63b78u) : (c >> 1);
        }
    }
    return c;
}

int ar8030_build_air_cmd(uint8_t seq, uint8_t command,
                         const uint8_t *payload, size_t payload_len,
                         uint8_t *out, size_t out_cap) {
    if (!out || (payload_len > 0u && !payload) || payload_len > 88u) return -1;
    size_t body_len = 7u + payload_len + 1u; /* FE A5 chk seq len_lo len_hi cmd [payload] 0 */
    size_t total = body_len + 4u;            /* + CRC-32C */
    if (out_cap < total) return -2;

    uint32_t n_field = (uint32_t)(payload_len + 1u) << 4;
    out[0] = 0xfeu;
    out[1] = 0xa5u;
    out[2] = (uint8_t)((seq + (n_field & 0xffu) + ((n_field >> 8) & 0xffu)) & 0xffu);
    out[3] = seq;
    out[4] = (uint8_t)(n_field & 0xffu);
    out[5] = (uint8_t)((n_field >> 8) & 0xffu);
    out[6] = command;
    if (payload_len > 0u) memcpy(out + 7u, payload, payload_len);
    out[7u + payload_len] = 0u;

    uint32_t crc = ar8030_crc32c_raw(out, body_len);
    out[body_len + 0u] = (uint8_t)(crc & 0xffu);
    out[body_len + 1u] = (uint8_t)((crc >> 8) & 0xffu);
    out[body_len + 2u] = (uint8_t)((crc >> 16) & 0xffu);
    out[body_len + 3u] = (uint8_t)((crc >> 24) & 0xffu);
    return (int)total;
}
