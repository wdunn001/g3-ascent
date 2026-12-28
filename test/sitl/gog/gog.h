/*
 * gog.h: the goggles' radio, as the loop sees it: the bridge's own firmware (dsp/m7/ap_fpvos.c) on a model of the Sparrow2 around it: the
 * radio's timer, the sample rings, the L1C and its transmitter's clock, and the CEVA DSP by the C code that says what its programs do.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef SITL_GOG_H
#define SITL_GOG_H

#include <stdint.h>

#include "ar8030_dsp_rx.h"
#include "../sim.h"

void gog_radio_start(void);             /* our firmware is loaded and runs */
void gog_radio_off(void);
void gog_turn(void);                    /* the bridge looks round once */

typedef struct {
    int      up, running, rate, door2;  /* the L1C's rate number; the capture with a ring for each antenna */
    uint32_t khz;                       /* the oscillator */
    uint32_t fires, spoke, tx_dbm2;     /* transmissions, those that were not silence; the power last set, in half dBm */
    uint32_t jobs[16];                  /* the DSP's, wide ones from 8 on */
    uint32_t power[4], step[4];         /* as the L1C has them: the last ms' samples, 2 dB steps below the most gain */
} gog_state;
const gog_state *gog_look(void);
extern int gog_hot;                     /* the reply's amplifier is too hot: the L1C leaves replies out */

/* dsp.c: does the job that lies in the DSP's mailbox, and says how long the DSP takes for it */
sim_t gog_dsp_job(uint32_t op, int wide);
void  gog_dsp_wide(int wide);           /* the other program begins */
void  gog_dsp_reset(void);
#endif
