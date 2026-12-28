/* phy_ul.c: an air unit's receiver for our replies. See phy.h.
 *
 * Written against docs/architecture.md, not against fpvos_reply.c, but for the header's order of bits, for which no rule is known. The
 * header is decided bit by bit and by its CRC, without its parity bits: a real receiver does somewhat better in noise.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later */
#include "phy.h"

#include <math.h>
#include <string.h>

#include "ar8030_phy.h"

#define PI 3.14159265358979323846
enum { FFT = 512, CP = 32, TONES = 216, SYMS = 14, PERIOD = 2047 };

static const uint16_t k_header_at[384] = {
     39,  22,  17,  44,  47,  58,  53,  52, 235, 258,  93,  64, 319,  86, 277,  88, 295, 146,  89,  72, 143, 122, 185, 148,
    159, 226, 193, 200, 207, 118,  81, 116, 311, 166, 189, 180, 155, 342, 161, 268,  55, 198, 245, 256, 371, 362, 297,  16,
    167, 310, 225, 212, 107, 110,  65, 280, 363, 206, 249, 336, 379,  70,  85, 184, 187, 290, 365, 284, 275, 314, 117, 300,
     23, 354, 353, 308, 171, 374, 281,  28, 227, 230, 345, 120, 339, 250, 137, 376, 243, 106,  77, 136, 123,  66, 301, 100,
    211, 326,  45,  56,   7,  94, 317, 316,  51,  46, 321, 304, 239,  54, 177,  40, 231, 318, 381, 244, 307, 134,  97,  12,
    287, 182, 105, 144,  59, 114, 233, 172, 383, 202, 217, 340, 303, 142, 165,  68, 199,  98,  37, 108, 195,  42, 337, 188,
     15, 294, 241, 348, 315, 210,  13, 228, 103, 370, 141,  24, 359, 322, 205, 236, 375, 358, 149, 204, 259, 186, 201, 112,
    291, 306, 377, 356,  91, 130,  57,  36,  95, 242,  25, 128, 251, 162,   9,  20,  67,  78,  69, 264, 279, 238, 293, 344,
    175, 350, 125, 252, 139, 214,   5,  76,  83, 246, 369,   4, 347, 178, 221, 232, 215,  26,  21, 240, 327,  50, 357, 380,
    111, 298, 181, 288,  31,   6, 257, 168, 223, 138, 313, 156, 219, 334, 341, 364, 323,  30, 329, 324, 335,  14, 229, 196,
    247, 174, 121, 372,  75, 382, 173, 360, 255, 150, 285, 152, 131, 330, 305, 332,  87,  74,  41,  96,  35, 282, 129, 208,
    183, 270, 237, 140, 283, 262, 153, 224,  79,  62, 373, 104,  99, 126,  33,  48, 151, 366, 333, 220, 115, 378, 169,   8,
     43,  90,  29, 176,  19, 154, 157, 248,  11, 218, 213, 216, 163,  82, 265, 124,   3,  10, 101, 192, 191, 170,   1,   0,
    127, 194,  61, 272,  71, 266,  49,  92, 135, 158, 269,  60,  27, 274,  73, 132, 267, 222, 133, 276, 331, 254, 309, 260,
    299, 346, 113, 320, 179, 286, 197, 164, 263, 234, 325, 160, 271, 278, 145, 368, 367, 302, 253, 312, 343, 338, 361, 296,
     63,   2, 209, 352, 119, 102, 273, 292, 355,  38, 261, 328, 147,  34, 109,  84, 203, 190, 289,  80, 351,  18, 349,  32,
};

static void lfsr(uint8_t *x, unsigned taps) { /* bit t: x[i - t] */
    for (int i = 11; i < PERIOD; i++) for (int t = 1; t <= 11; t++) if (taps >> t & 1u) x[i] ^= x[i - t];
}
static int carrier(int t) { return t - TONES / 2 + (t >= TONES / 2); } /* -108 .. 108 without 0 */

static ar8030_cf mulc(ar8030_cf a, ar8030_cf b) { return (ar8030_cf){ a.re * b.re + a.im * b.im, a.im * b.re - a.re * b.im }; }

/* 512 samples from `at`, the carrier `step` (turns a sample) taken off, to the used tones */
static void window(const ar8030_cf *x, int at, double step, ar8030_cf tone[TONES]) {
    ar8030_cf z[FFT];
    for (int i = 0; i < FFT; i++) {
        const double a = -2.0 * PI * step * (at + i);
        const float c = (float)cos(a), s = (float)sin(a);
        z[i] = (ar8030_cf){ x[at + i].re * c - x[at + i].im * s, x[at + i].re * s + x[at + i].im * c };
    }
    ar8030_fft(z, FFT);
    for (int t = 0; t < TONES; t++) tone[t] = z[carrier(t) & (FFT - 1)];
}

static uint16_t crc_bits(const uint8_t *bit, int n) {
    uint16_t crc = 0;
    for (int i = 0; i < n; i++) crc = (uint16_t)(crc << 1 ^ ((crc >> 15 ^ bit[i]) & 1 ? 0x1021 : 0));
    return crc;
}

int sitl_ul_take(const ar8030_cf *x, int n, uint8_t identity, sitl_ul *out) {
    static uint8_t own[PERIOD], common[PERIOD], sign[PERIOD] = { 0, 0, 0, 1, 0, 1, 1, 1 }, white[1152];
    static uint16_t at_of[2304];
    if (!own[0]) {
        own[0] = common[0] = 1u;
        lfsr(own, 1u << 3 | 1u << 6 | 1u << 9 | 1u << 11);
        lfsr(common, 1u << 9 | 1u << 11);
        lfsr(sign, 1u << 2 | 1u << 11);
        ar8030_data_scrambler(white, sizeof white);
        (void)ar8030_interleaver(-1, at_of);
    }
    memset(out, 0, sizeof *out);
    const int tail = 2 * FFT + SYMS * (FFT + CP) + 16;
    if (n < tail) return 0;

    /* The training symbol comes twice: where 512 samples are most like the next 512 */
    double re = 0.0, im = 0.0, e = 0.0, best = 0.0, all = 0.0;
    int at = -1;
    double fre = 0.0, fim = 0.0;
    for (int i = 0; i < n; i++) all += (double)(x[i].re * x[i].re + x[i].im * x[i].im);
    const double loud = all / n * FFT; /* the mean, over a window's length */
    for (int i = 0; i + 2 * FFT <= n; i++) {
        const int from = i ? i + FFT - 1 : 0, to = i + FFT;
        for (int k = from; k < to; k++) {
            const ar8030_cf p = mulc(x[k + FFT], x[k]);
            re += p.re, im += p.im;
            e += (double)(x[k].re * x[k].re + x[k].im * x[k].im + x[k + FFT].re * x[k + FFT].re + x[k + FFT].im * x[k + FFT].im) / 2.0;
        }
        const double m = e > loud / 2.0 ? sqrt(re * re + im * im) / (e + loud / 100.0) : 0.0;
        if (m > best && i + tail <= n) best = m, at = i, fre = re, fim = im;
        const ar8030_cf p = mulc(x[i + FFT], x[i]);
        re -= p.re, im -= p.im;
        e -= (double)(x[i].re * x[i].re + x[i].im * x[i].im + x[i + FFT].re * x[i + FFT].re + x[i + FFT].im * x[i + FFT].im) / 2.0;
    }
    if (at < 0 || best < 0.25) return 0;
    /* less than half a turn in 512 samples: carriers up to 5.4 kHz off, or whole tones more, which the training symbol tells. How far a real
     * air unit looks is not known: here it is as far as two crystals of 10 ppm and a little can be apart */
    const double part = atan2(fim, fre) / (2.0 * PI * FFT);
    ar8030_cf h[TONES], y[TONES];
    double top = 0.0, delay = 0.0, step = part;
    for (int whole = -7; whole <= 7; whole++) {
        const double s = part + (double)whole / FFT;
        ar8030_cf z[TONES];
        window(x, at + 8, s, z);
        window(x, at + 8 + FFT, s, y);
        double a = 0.0, b = 0.0, p = 0.0;
        for (int t = 0; t < TONES; t++) {
            const int g = 1627 + TONES + t, neg = own[(g - identity) % PERIOD] ^ common[g % PERIOD];
            z[t].re += y[t].re, z[t].im += y[t].im;
            if (neg) z[t].re = -z[t].re, z[t].im = -z[t].im;
            p += (double)(z[t].re * z[t].re + z[t].im * z[t].im);
            if (t && t != TONES / 2) { const ar8030_cf d = mulc(z[t], z[t - 1]); a += d.re, b += d.im; }
        }
        const double m = p > 0.0 ? sqrt(a * a + b * b) / p : 0.0;
        if (m > top) top = m, delay = -atan2(b, a) * FFT / (2.0 * PI), step = s, memcpy(h, z, sizeof h);
    }
    out->match = top;
    if (top < 0.4) return 0;
    /* `delay` > 0: the symbol begins that much later than the window, which began 8 samples after `at` */
    int begin = at + 8 + (int)lround(delay);
    while (begin > at + 256) begin -= FFT;
    while (begin < at - 256) begin += FFT;
    const double off = begin - (at + 8);
    for (int t = 0; t < TONES; t++) { /* the channel as a window at `begin` sees it, less the 16 samples the others begin early */
        const double a = 2.0 * PI * carrier(t) * (off - 16.0) / FFT;
        const float c = (float)cos(a), s = (float)sin(a);
        h[t] = (ar8030_cf){ h[t].re * c - h[t].im * s, h[t].re * s + h[t].im * c };
    }
    out->at = begin;
    out->hz = step * 5.6e6;
    if (begin < 0 || begin + tail - 16 > n) return 0;

    float flat[SYMS * 192];
    int next = 0;
    for (int s = 0; s < SYMS; s++) {
        window(x, begin + 2 * FFT + s * (FFT + CP) + CP - 16, step, y);
        double a = 0.0, b = 0.0, size;
        for (int pass = 0; pass < 2; pass++) {
            for (int t = 0; t < TONES; t++) {
                const int c = t + (t >= TONES / 2), pilot = c % 9 == 8 - 3 * (s % 3);
                const float sg = sign[(218 + c - s) % PERIOD] ? -1.0f : 1.0f;
                const ar8030_cf d = mulc(y[t], h[t]);
                if (!pass && pilot) a += sg * d.re, b += sg * d.im;
                if (pass && !pilot) flat[next++] = sg * (float)(d.re * a + d.im * b);
            }
            if (!pass && (size = sqrt(a * a + b * b)) > 0.0) a /= size, b /= size;
        }
    }
    uint8_t info[96];
    for (int i = 0; i < 96; i++) info[i] = flat[k_header_at[i]] < 0.0f;
    for (int i = 0; i < 96; i++) out->info[i / 8] |= (uint8_t)(info[i] << (i % 8));
    uint16_t want = 0;
    for (int i = 0; i < 16; i++) want = (uint16_t)(want << 1 | info[80 + i]);
    out->head_ok = crc_bits(info, 80) == want;
    out->seq = info[14] | info[15] << 1 | info[16] << 2 | info[17] << 3;

    int16_t llr[2304];
    uint8_t word[2304], raw[1152];
    double mean = 1e-9;
    for (int i = 0; i < 2304; i++) mean += fabs((double)flat[384 + i]) / 2304.0;
    for (int i = 0; i < 2304; i++) { /* > 0: a 0; the parity bits are sent the other way round */
        const double v = flat[384 + at_of[i]] / mean * 64.0 * (i < 1152 ? 1.0 : -1.0);
        llr[i] = (int16_t)(v > 500.0 ? 500.0 : v < -500.0 ? -500.0 : v);
    }
    const int left = ar8030_ldpc_decode_word(llr, NULL, 0, word, NULL);
    for (int i = 0; i < 1152; i++) {
        raw[i] = word[i] ^ white[i];
        out->block[i >> 3] = (uint8_t)(out->block[i >> 3] << 1 | raw[i]);
    }
    out->data_ok = left == 0 && crc_bits(raw, 1152) == 0;
    return 1;
}
