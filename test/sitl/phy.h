/*
 * phy.h: the air interface's two directions for the software in the loop: the downlink burst an air unit sends (made here, received by the
 * mod's own DSP code) and the uplink burst the mod sends (made by the mod, received here).
 *
 * The downlink is made from the receiver's own tables (ar8030_burst_tables_make(), ar8030_interleaver()), so an error in a table that both
 * sides share does not show. The uplink receiver shares nothing with fpvos_reply.c but its header's bit order.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef SITL_PHY_H
#define SITL_PHY_H

#include <stddef.h>
#include <stdint.h>

#include "ar8030_dsp_rx.h"

enum { SITL_DL_MOST = 3968 + 27 * 2176, SITL_BLOCK_MOST = 48 * 1728 / 8 };

typedef struct {
    int      mhz;      /* 5, 10, 20 or 40 */
    int      mcs;      /* -1, 0, 3, 5, 6, 8 or 10 */
    uint8_t  id;       /* symbol 0's: 0 without a link */
    int      announce; /* the header's tones say that the width is about to change */
    double   late;     /* a part of a sample, 0 .. 1 */
    uint32_t seed;     /* the header tones that have no known meaning */
} sitl_dl;

int  sitl_dl_bytes(int mhz, int mcs);            /* of a half burst's block; 0: no such rate */
int  sitl_dl_before(int mhz);                    /* samples ahead of symbol 0's prefix */
int  sitl_dl_hz(int mhz);                        /* the samples' rate */
/* Both blocks as they go to the encoder (not whitened), to samples of power 1. Returns how many. */
int  sitl_dl_make(const sitl_dl *b, const uint8_t *const block[2], ar8030_cf air[SITL_DL_MOST]);

typedef struct {
    int     at;        /* where the burst was found, in samples */
    double  hz;        /* its carrier */
    int     head_ok;   /* the header's CRC is right */
    uint8_t info[12];  /* the header's 96 bits, bit 0 of byte 0 first */
    int     seq;       /* the packet's number in it */
    int     data_ok;   /* and so is the data block's */
    uint8_t block[144];
    double  match;     /* training symbol against the identity's, 0 .. 1 */
} sitl_ul;
/* `n` samples at 5.6 MS/s that may have a reply for the air unit `identity` in them. Returns 1 if it is there. */
int  sitl_ul_take(const ar8030_cf *x, int n, uint8_t identity, sitl_ul *out);

#endif
