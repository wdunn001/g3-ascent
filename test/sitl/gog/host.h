/*
 * host.h: the goggles' Linux: fpvos_view's receiver with everything around it (service/), as the session starts it (`join --session`), on the simulated
 * clock. Of the hardware behind it: the bridge over USB (usb.h), and instead of the decoder and the panel something that takes the pictures and keeps them.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef SITL_GOG_HOST_H
#define SITL_GOG_HOST_H

#include <stddef.h>
#include <stdint.h>

#include "../sim.h"

void gog_host_files(const char *root);          /* its files: once, before the first start */
/* fpvos_view join --session ... as fpvos_session.c's child_start() does; more: options after those, separated by spaces, or NULL */
void gog_host_start(int channel, int most_mhz, int pair, const char *more);
void gog_host_stop(void);                       /* SIGTERM */
int  gog_host_file(const char *path, char *out, size_t cap); /* one of its files; the length, -1: none */

/* A picture that came to the decoder */
extern void (*gog_on_picture)(const uint8_t *au, size_t n, uint64_t captured_us);
typedef struct { uint32_t pictures, strips, opened, ui; uint64_t bytes; } gog_screen;
const gog_screen *gog_host_screen(void);
#endif
