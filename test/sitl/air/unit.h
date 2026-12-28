/*
 * unit.h: the air unit as a whole: kestrel-air, the real program, on the radio of radio.h, with a camera, an encoder, a flight controller
 * and a board that are models; and its power.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef SITL_AIR_UNIT_H
#define SITL_AIR_UNIT_H

#include <stddef.h>
#include <stdint.h>

#include "../sim.h"

void air_unit_files(const char *root);          /* a unit as it leaves the factory: paired to nobody. Once, before the first power on */
void air_unit_on(void);                         /* power: the radio, and kestrel-air AIR_BOOT later */
void air_unit_off(void);                        /* at once, without a word */
#define AIR_BOOT (3 * SIM_S)
int  air_unit_file(const char *path, char *out, size_t cap); /* one of its files; the length, -1: none */

/* What surrounds it */
typedef struct {
    int temp_c;                                 /* the SoC's */
    int armed;                                  /* what the flight controller says */
    int osd_hz;                                 /* the flight controller draws the screen so often; 0: never */
    int osd_rows, osd_cols;                     /* text all over so many rows and columns; the rows differ from draw to draw */
} air_world;
extern air_world air_around;
void air_unit_key(int pressed);                 /* its one key: pairs when it is let go */

typedef struct {
    uint32_t starts, reboots, exits;            /* kestrel-air's; those it asked for; all ends of the process that nobody here asked for */
    uint32_t encoded, slices, keys, keys_asked; /* pictures out of the encoder; and keyframes among them, and the asking for those */
    uint32_t full;                              /* pictures the encoder left out: nobody took the ones before */
    int      w, h, fps, kbps, camera;           /* the encoder's channel as set last; 1: the camera's pipeline runs */
    uint32_t bus_lost;                          /* requests to the radio without an answer */
    uint32_t draws;                             /* the flight controller's */
} air_unit_state;
const air_unit_state *air_unit_look(void);

/* An encoded picture, by the number that its slices carry: the hash of its NAL units, each with a start code of four bytes. 0: too old, or never there */
typedef struct { uint32_t number; uint64_t hash; uint32_t bytes; int key, w, h, slices; struct { uint32_t bytes; uint64_t hash; } slice[32]; } air_picture;
const air_picture *air_unit_picture(uint32_t number);
int  air_picture_number(const uint8_t *au, size_t n, uint32_t *number);  /* of a picture as it came out at the other end; -1: it says none */
uint64_t air_picture_hash(const uint8_t *au, size_t n);
int  air_picture_lacks(const air_picture *p, const uint8_t *au, size_t n); /* how many of its slices are not there, the others being as they were encoded and in order; -1: it is not so */
/* The text at the row, the way the flight controller drew it at draw `draw` */
void air_osd_text(uint32_t draw, int row, int cols, char *out);
#endif
