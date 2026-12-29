/*
 * chan.h: the air between the two radios, both ways: loss, a reflection, noise, carriers that are not quite where they should be, and bursts
 * that are lost whole. Nothing here transmits anything: samples in memory.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef SITL_CHAN_H
#define SITL_CHAN_H

#include "ar8030_dsp_rx.h"
#include "sim.h"
#include "air/radio.h"

typedef struct {
    double loss_db;             /* from one to the other, on antenna 0 */
    double ant_db[4];           /* the goggles' antennas against that */
    double echo_db, echo_us;    /* a reflection: against the direct path (below -90: none) */
    double noise_db;            /* both receivers' noise figure */
    double ppm;                 /* how much faster the air unit's crystal runs than the goggles': its carrier. (Its clock: air_radio_ppm) */
    double down_lose, up_lose;  /* the part of bursts, of replies, that do not arrive at all */
    int    down_off, up_off;    /* 1: none do */
} chan_t;
extern chan_t chan;
void chan_usual(void);          /* a quiet bench: 70 dB apart */

typedef struct { uint32_t down, down_lost, up, up_lost; double up_dbm; } chan_count;
extern chan_count chan_n;

void chan_down(const air_burst *b);                                             /* air_radio_send */
void chan_hear(sim_t from, uint32_t khz, int n, ar8030_cf *x);                  /* air_radio_hear: noise is 1 */
/* What the goggles' antennas have at `fs` samples a second from `from` on, with the oscillator at `lo_hz`; size 1 is a milliwatt */
void chan_take(sim_t from, double fs, double lo_hz, int n, ar8030_cf (*out)[4]);
double chan_noise(double fs);                                                   /* its size a sample, in the same units */
/* A piece of a reply as it leaves the transmitter: 5.6 MS/s; `whole`: its mean power is that */
void chan_up(int first, sim_t at, uint32_t lo_khz, double dbm, const ar8030_ci16 *x, int n);
float chan_gauss(void);
#endif
