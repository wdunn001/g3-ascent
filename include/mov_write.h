/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Writes a video-only MP4 (H.264) or QuickTime MOV (Motion JPEG): recorder-side container (OpenOFDM view/mov_write.h).
 *
 *   ftyp, mdat (64-bit size) with the pictures one after another, moov at the end
 *
 * Every picture is a chunk of its own, at a fixed rate. The file is of no use before mov_end() wrote its index. An MP4
 * holds H.264 only; Motion JPEG goes into a .mov. */
#ifndef MOV_WRITE_H
#define MOV_WRITE_H
#include <stddef.h>
#include <stdint.h>

enum { MOV_AVC, MOV_JPEG };
#define MOV_PS_MAX 256 /* bytes an SPS or a PPS at most */

typedef struct {
    int       fd, codec, w, h;
    uint32_t  rate_1000; /* thousandths of a picture a second */
    uint64_t  pos;       /* the file's length so far, with what waits in buf */
    uint8_t  *buf;       /* waits to be written */
    size_t    fill;
    struct mov_sample {
        uint64_t at;
        uint32_t size, key;
    } *s;
    uint32_t  n, room;
    uint8_t   sps[MOV_PS_MAX], pps[MOV_PS_MAX];
    uint32_t  n_sps, n_pps;
    int       error; /* errno of the first write that failed; nothing is written after it */
} mov_t;

int  mov_begin(mov_t *m, const char *path, int codec, int w, int h, uint32_t rate_1000);
int  mov_picture(mov_t *m, const uint8_t *p, size_t n);
void mov_sets(mov_t *m, const mov_t *last);
int  mov_again(mov_t *m);
int  mov_end(mov_t *m);
void mov_drop(mov_t *m);
int  mov_avc_key(const uint8_t *p, size_t n);
#endif