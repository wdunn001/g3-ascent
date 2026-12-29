/*
 * usb.h: the cable between the bridge (dsp/m7/ap_fpvos.c over shim/s2/s2_dwc3.h) and the goggles' Linux (service/s2_loader.c over host.c):
 * SuperSpeed bulk transfers in packets of 1024 bytes, where a short packet or a full buffer ends a transfer.
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef SITL_GOG_USB_H
#define SITL_GOG_USB_H
#include <stdint.h>
#include "../sim.h"

typedef struct usb_urb {
    uint8_t *data;
    uint32_t len, done;     /* bytes of it that have gone over */
    int      in, zlp;       /* zlp: an empty packet after it, if it ends with a full one */
    int      finished;
    void    *tag;
    struct usb_urb *next;
} usb_urb;

int  usb_there(void);                       /* the bridge runs */
void usb_post(usb_urb *u);                  /* the host's; it stays the caller's */
void usb_take_back(usb_urb *u);             /* if it has not finished */
extern const char usb_told;                 /* sim_wait() on it: one has finished */
void usb_reset(void);
#endif
