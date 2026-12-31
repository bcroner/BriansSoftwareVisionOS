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

/* Datagrams on one port. A reply goes back the way the datagram came. */
struct net_peer { uint32_t ip; uint16_t port; uint8_t mac[6]; };
void net_listen(uint16_t port, void (*on_datagram)(const struct net_peer *from, const char *data, int len));
void net_udp_send(const struct net_peer *to, uint16_t from_port, const char *data, int len);
uint32_t net_random(void);                  /* differs from boot to boot; not secret */

#endif
