/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* BriansSoftwareNet provides the virtio-net driver, DHCP, the network
   configuration and ARP replies. Its DNS and HTTP calls busy-wait, which would
   freeze the compositor, so this file adds a non-blocking DNS + TCP + HTTP/1.0
   client that advances a little on every pass of the main loop. */
#ifndef BV_NETSTACK_H
#define BV_NETSTACK_H

#include "http.h"

enum fetch_state { FETCH_IDLE, FETCH_BUSY, FETCH_DONE, FETCH_FAILED };

void net_start(void);
void net_poll(void);
int net_is_up(void);
void net_address(char *out);                /* at least 16 bytes */

int fetch_start(const struct url *u);       /* cancels any fetch in progress */
enum fetch_state fetch_status(const char **message);
char *fetch_data(int *len, int *truncated);

#endif
