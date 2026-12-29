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
/* The session that the goggles' menu starts (fpvos_session.c's cmd_session()): one receiver after the other, by the same rules. Its own process, its
 * settings and its status are not here: a loop on a thread of the world's, which calls fpvos_session.h's rules */
typedef struct {
    int channel, most_mhz, pair;
    const char *video;                          /* "1280x720@60"; NULL: whatever comes */
    const char *more;
} gog_session;
void gog_session_start(const gog_session *s);
void gog_session_width(int most_mhz);           /* the setting "Max bandwidth" changes: the user's doing, or it belongs to one air unit and another came */
void gog_session_power(int power);              /* the list "Air unit power": mW, and 1 for "up to" that many. Without it: 25 */
void gog_session_stop(void);                    /* the menu's Stop */
void gog_session_cut(void);                     /* the goggles' battery is taken out */
typedef struct { int runs, starts, code; } gog_session_state; /* `code`: what the last receiver ended with, -1: none has */
const gog_session_state *gog_session_look(void);
int  gog_host_file(const char *path, char *out, size_t cap); /* one of its files; the length, -1: none */

/* A picture that came to the decoder */
extern void (*gog_on_picture)(const uint8_t *au, size_t n, uint64_t captured_us);
typedef struct { uint32_t pictures, strips, opened, ui; uint64_t bytes; } gog_screen;
const gog_screen *gog_host_screen(void);
/* What the UI is sent (fpvos_osd_link.h's messages); return 0: it does not listen */
extern int (*gog_on_ui)(const void *msg, size_t n);
#endif
