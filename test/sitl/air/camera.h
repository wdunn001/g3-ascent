/* camera.h: between camera.c, which lives and ends with kestrel-air's process, and unit.c, which stays. SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef SITL_AIR_CAMERA_H
#define SITL_AIR_CAMERA_H
#include <stddef.h>
#include <stdint.h>
#include "unit.h"
extern air_unit_state cam_look;
uint64_t cam_us(void);               /* CLOCK_MONOTONIC */
void cam_wait(uint64_t us);
void cam_wake(void);                 /* there is a slice */
int  cam_ready(void);
int  cam_open(void);                 /* the encoder's descriptor */
uint32_t cam_seed(void);
void cam_picture(uint32_t number, const uint8_t *slice, uint32_t n, int k, int key, int w, int h);
#endif
