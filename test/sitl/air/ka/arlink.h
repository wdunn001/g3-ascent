/*
 * arlink.h: the calls of ar_libre's client library that kestrel-air makes (radio/client.c), as air/host.c has them: straight to the
 * firmware's bus. Written from the calls, not from the library.
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef SITL_ARLINK_H
#define SITL_ARLINK_H

#include <stdint.h>

typedef struct bb_host_t bb_host_t;
typedef struct bb_dev_handle_t bb_dev_handle_t;
typedef struct bb_dev_t bb_dev_t;
typedef bb_dev_t *bb_dev_list_t;
typedef struct { uint32_t tx_buf_size, rx_buf_size; } bb_sock_opt_t;

int  bb_host_connect(bb_host_t **host, const char *address, int port);
int  bb_dev_getlist(bb_host_t *host, bb_dev_list_t **list);
void bb_dev_freelist(bb_dev_list_t *list);
bb_dev_handle_t *bb_dev_open(bb_dev_list_t dev);
int  bb_socket_open(bb_dev_handle_t *dev, int slot, uint32_t port, uint32_t flags, bb_sock_opt_t *opt);
int  bb_socket_read(int fd, void *buf, uint32_t len, int timeout_ms);
int  bb_socket_write(int fd, const void *buf, uint32_t len, int timeout_ms);
int  bb_socket_close(int fd);
const char *arlink_version(void);
int  arlink_socket_write_all(int fd, const void *buf, uint32_t len, int timeout_ms);
int  arlink_socket_write_ahead(int fd, const void *buf, uint32_t len, int timeout_ms, uint32_t *short_before);
int  arlink_request(uint32_t req, const void *in, uint32_t in_len, void *out, uint32_t out_len, uint32_t *got, int timeout_ms);
int  arlink_subscribe(int event, void (*cb)(const uint8_t *data, uint32_t len, void *arg), void *arg);
#endif
