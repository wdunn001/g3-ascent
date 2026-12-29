/*
 * radio.h: the air unit's radio, as the loop sees it: Open8030's own firmware (main.c and all it calls) over a model of the AR8030's
 * registers, interrupts and frame.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef SITL_AIR_RADIO_H
#define SITL_AIR_RADIO_H

#include <stddef.h>
#include <stdint.h>

#include "../phy.h"
#include "../sim.h"

typedef struct {
    sim_t    at;           /* when its first sample goes out */
    uint32_t khz;
    int      dbm;          /* 0xff: not set */
    int      mhz, mcs;
    uint8_t  id;           /* symbol 0's */
    int      announce;
    const uint8_t *block[2];
    int      again;        /* the same blocks as in the burst before */
    uint32_t frame;
} air_burst;

/* The world's part: what goes on the air, and what comes in (5.6 MS/s, `n` samples from `from`, at the channel `khz`) */
extern void (*air_radio_send)(const air_burst *b);
extern void (*air_radio_hear)(sim_t from, uint32_t khz, int n, ar8030_cf *x);

void air_radio_start(void);              /* power on: the firmware boots */
void air_radio_off(void);
extern double air_radio_ppm;             /* its clock */

/* The bus to the host: whole frames as Open8030 encodes them. */
void air_radio_write(const uint8_t *data, size_t n);
size_t air_radio_read(uint8_t *data, size_t cap);   /* 0: nothing there */
extern const char air_radio_told;        /* sim_wait() on it: there is something to read, or room to write */
int  air_radio_backlog(void);            /* bytes the radio has not taken yet */

typedef struct {
    int      up, connected, mhz, mcs, dbm;
    uint32_t khz, bursts, resent, replies, replies_bad, no_reply, blocks_lost, bad_mcs;
    uint32_t retx_off;
    double   reply_at_us;                /* after the burst's first sample */
    double   reply_hz;
} air_radio_state;
const air_radio_state *air_radio_look(void);

#endif
