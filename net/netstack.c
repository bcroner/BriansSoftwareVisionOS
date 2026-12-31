/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "netstack.h"
#include "bs_net.h"
#include "kernel.h"
#include "klib.h"
#include "uart.h"
#include "virtio_net.h"

#define RX_CAP (256 * 1024)
#define MSS 1460
#define WINDOW 14600u                       /* at most ten frames in flight */

enum { T_FIN = 1, T_SYN = 2, T_RST = 4, T_PSH = 8, T_ACK = 16 };
enum phase { P_IDLE, P_ARP_DNS, P_DNS, P_ARP, P_SYN, P_OPEN, P_DONE, P_FAILED };

static int up;
static uint8_t frame[1600], tx[1600];
static int pending_len;                     /* frame waiting for bs_net_poll() */
static int handed_over;                     /* the library no longer owns receive */

static enum phase phase;
static const char *message = "";
static struct url target;
static uint32_t remote_ip, arp_ip;
static uint8_t hop_mac[6];
static uint16_t sport = 49152, dns_port = 40000, dns_id;
static uint32_t snd_una, snd_nxt, rcv_nxt;
static uint64_t deadline, retry_at, retry_ms;
static char request[URL_MAX + 256], *rx;
static int request_len, rx_len, rx_truncated;

static uint16_t listen_port;
static void (*listener)(const struct net_peer *from, const char *data, int len);

/* ---- Link to BriansSoftwareNet ------------------------------------------ */

static int nic_recv(void *out, uint32_t cap) {
    if (!handed_over) return virtio_net_recv(out, cap);     /* during DHCP */
    int n = pending_len;
    if (n > (int)cap) n = (int)cap;
    memcpy(out, frame, (size_t)n);
    pending_len = 0;
    return n;
}

void net_start(void) {
    if (virtio_net_init()) return;
    static const bs_net_nic_ops_t ops = {
        .send_frame = virtio_net_send, .recv_frame = nic_recv,
        .get_mac = virtio_net_get_mac, .log = uart_puts,
    };
    bs_net_init(&ops);
    handed_over = 1;
    rx = kalloc(RX_CAP + 1);
    up = 1;
}

int net_is_up(void) { return up && bs_net_get_config()->dhcp_bound; }
void net_address(char *out) { bs_net_format_ip(up ? bs_net_get_config()->local_ip : 0, out); }

/* ---- Packet building ---------------------------------------------------- */

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put32(uint8_t *p, uint32_t v) { put16(p, v >> 16); put16(p + 2, v & 0xffff); }
static uint32_t get16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }
static uint32_t get32(const uint8_t *p) { return get16(p) << 16 | get16(p + 2); }

static uint32_t sum16(uint32_t sum, const uint8_t *p, int len) {
    for (; len > 1; p += 2, len -= 2) sum += get16(p);
    return len ? sum + ((uint32_t)p[0] << 8) : sum;
}
static uint16_t fold(uint32_t s) {
    while (s >> 16) s = (s & 0xffff) + (s >> 16);
    return (uint16_t)~s;
}

/* The segment is already at tx + 34; add its checksum and the headers. */
static void send_ip_via(const uint8_t *mac, uint32_t dst, int proto, int seg_len) {
    static uint16_t ident;
    const bs_net_config_t *c = bs_net_get_config();
    uint8_t *ip = tx + 14, *seg = tx + 34;
    memcpy(tx, mac, 6);
    memcpy(tx + 6, c->mac, 6);
    put16(tx + 12, 0x0800);
    memset(ip, 0, 20);
    ip[0] = 0x45;
    put16(ip + 2, (uint32_t)(20 + seg_len));
    put16(ip + 4, ident++);
    ip[8] = 64;
    ip[9] = (uint8_t)proto;
    put32(ip + 12, c->local_ip);
    put32(ip + 16, dst);
    put16(ip + 10, fold(sum16(0, ip, 20)));

    uint8_t *ck = seg + (proto == 6 ? 16 : 6);
    put16(ck, 0);
    uint32_t v = fold(sum16(sum16((uint32_t)(proto + seg_len), ip + 12, 8), seg, seg_len));
    put16(ck, v ? v : 0xffff);
    virtio_net_send(tx, (uint32_t)(34 + seg_len));
}
static void send_ip(uint32_t dst, int proto, int seg_len) { send_ip_via(hop_mac, dst, proto, seg_len); }

static void send_arp(uint32_t ip) {
    const bs_net_config_t *c = bs_net_get_config();
    static const uint8_t fixed[8] = { 0, 1, 8, 0, 6, 4, 0, 1 };
    memset(tx, 0xff, 6);
    memcpy(tx + 6, c->mac, 6);
    put16(tx + 12, 0x0806);
    memcpy(tx + 14, fixed, 8);
    memcpy(tx + 22, c->mac, 6);
    put32(tx + 28, c->local_ip);
    memset(tx + 32, 0, 6);
    put32(tx + 38, ip);
    virtio_net_send(tx, 42);
}

static void send_dns(void) {
    uint8_t *u = tx + 34, *q = u + 8;
    int n = 12;
    memset(q, 0, 12);
    put16(q, dns_id);
    q[2] = 1;                                               /* recursion desired */
    q[5] = 1;
    for (const char *p = target.host; *p;) {
        int l = 0;
        while (p[l] && p[l] != '.') l++;
        q[n++] = (uint8_t)l;
        memcpy(q + n, p, (size_t)l);
        n += l;
        p += l;
        if (*p) p++;
    }
    q[n++] = 0;
    put16(q + n, 1); put16(q + n + 2, 1);
    n += 4;
    put16(u, dns_port); put16(u + 2, 53); put16(u + 4, (uint32_t)(8 + n));
    send_ip(bs_net_get_config()->dns_ip, 17, 8 + n);
}

static void send_tcp(int flags, uint32_t seq, const char *data, int len) {
    uint8_t *t = tx + 34;
    int hl = flags & T_SYN ? 24 : 20;
    put16(t, sport); put16(t + 2, target.port);
    put32(t + 4, seq);
    put32(t + 8, flags & T_ACK ? rcv_nxt : 0);
    t[12] = (uint8_t)(hl << 2);
    t[13] = (uint8_t)flags;
    put16(t + 14, WINDOW);
    put32(t + 16, 0);
    if (flags & T_SYN) { t[20] = 2; t[21] = 4; put16(t + 22, MSS); }
    if (len) memcpy(t + hl, data, (size_t)len);
    send_ip(remote_ip, 6, hl + len);
}

/* ---- Datagrams ---------------------------------------------------------- */

void net_listen(uint16_t port, void (*fn)(const struct net_peer *, const char *, int)) {
    listen_port = port;
    listener = fn;
}

void net_udp_send(const struct net_peer *to, uint16_t from_port, const char *data, int len) {
    uint8_t *u = tx + 34;
    if (!up || len < 0 || len > 1400) return;
    put16(u, from_port); put16(u + 2, to->port); put16(u + 4, (uint32_t)(8 + len));
    memcpy(u + 8, data, (size_t)len);
    send_ip_via(to->mac, to->ip, 17, 8 + len);
}

uint32_t net_random(void) {
    uint64_t ticks;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(ticks));
    return (mmio_r32(0x09010000UL) * 2654435761u) ^ ((uint32_t)ticks * 1103515245u);     /* RTC and counter */
}

/* ---- Fetch state machine ------------------------------------------------ */

static void finish(enum phase p, const char *why) {
    phase = p;
    message = why;
}

static void transmit(void) {
    switch (phase) {
    case P_ARP_DNS: case P_ARP: send_arp(arp_ip); break;
    case P_DNS: send_dns(); break;
    case P_SYN: send_tcp(T_SYN, snd_una, 0, 0); break;
    case P_OPEN:
        if (snd_una != snd_nxt) {
            int off = request_len - (int)(snd_nxt - snd_una);
            send_tcp(T_ACK | T_PSH, snd_una, request + off, request_len - off);
        }
        break;
    default: break;
    }
}

static void enter(enum phase p, const char *what) {
    phase = p;
    message = what;
    retry_ms = 1000;
    retry_at = time_ms() + retry_ms;
    transmit();
}

static void arp_for(uint32_t ip, enum phase p) {
    const bs_net_config_t *c = bs_net_get_config();
    arp_ip = (ip ^ c->local_ip) & c->subnet_mask ? c->gateway_ip : ip;
    enter(p, "Connecting...");
}

int fetch_start(const struct url *u) {
    if (phase == P_SYN || phase == P_OPEN) send_tcp(T_RST | T_ACK, snd_nxt, 0, 0);
    phase = P_IDLE;
    target = *u;
    rx_len = rx_truncated = 0;
    if (u->https) { finish(P_FAILED, "This site needs HTTPS, which this system cannot do yet."); return -1; }
    if (up && !net_is_up()) {               /* the lease ran out, or no router answered at boot */
        handed_over = 0;
        bs_net_dhcp_discover();
        handed_over = 1;
    }
    if (!net_is_up()) { finish(P_FAILED, "There is no network connection."); return -1; }
    int label = 0;
    for (const char *p = u->host; *p; p++) {
        label = *p == '.' ? 0 : label + 1;
        if (label > 63 || (*p == '.' && (p == u->host || p[-1] == '.'))) {
            finish(P_FAILED, "That address is not valid.");
            return -1;
        }
    }

    char port[8] = "";
    if (u->port != 80) kfmt(port, sizeof port, ":%u", u->port);
    request_len = kfmt(request, sizeof request,
        "GET %s HTTP/1.0\r\nHost: %s%s\r\nUser-Agent: BriansSoftwareVisionOS/" BV_VERSION
        "\r\nAccept: text/html, text/*\r\nConnection: close\r\n\r\n", u->path, u->host, port);

    uint32_t seed = (uint32_t)time_ms() * 2654435761u;
    sport = (uint16_t)(49152u + ((sport + 1 + (seed >> 24)) & 0x3fff));
    dns_port = (uint16_t)(40000u + (seed >> 12) % 8000u);
    dns_id = (uint16_t)(seed >> 8);
    snd_una = snd_nxt = seed;
    deadline = time_ms() + 20000;
    if (ip_parse(u->host, &remote_ip)) arp_for(remote_ip, P_ARP);
    else arp_for(bs_net_get_config()->dns_ip, P_ARP_DNS);
    return 0;
}

enum fetch_state fetch_status(const char **msg) {
    if (msg) *msg = message;
    return phase == P_IDLE ? FETCH_IDLE : phase == P_DONE ? FETCH_DONE : phase == P_FAILED ? FETCH_FAILED : FETCH_BUSY;
}

char *fetch_data(int *len, int *truncated) {
    rx[rx_len] = 0;
    *len = rx_len;
    *truncated = rx_truncated;
    return rx;
}

static int skip_name(const uint8_t *r, int i, int n) {
    while (i < n && r[i]) {
        if ((r[i] & 0xc0) == 0xc0) return i + 2;
        i += 1 + r[i];
    }
    return i + 1;
}

static void on_dns(const uint8_t *r, int n) {
    if (phase != P_DNS || n < 12 || get16(r) != dns_id || !(r[2] & 0x80)) return;
    if (r[3] & 15) { finish(P_FAILED, "No site was found at that address."); return; }
    int i = skip_name(r, 12, n) + 4;
    for (uint32_t a = get16(r + 6); a && i < n; a--) {
        i = skip_name(r, i, n);
        if (i + 10 > n) break;
        uint32_t type = get16(r + i), len = get16(r + i + 8);
        i += 10;
        if (type == 1 && len == 4 && i + 4 <= n) {
            remote_ip = get32(r + i);
            arp_for(remote_ip, P_ARP);
            return;
        }
        i += (int)len;
    }
    finish(P_FAILED, "No site was found at that address.");
}

static void on_tcp(const uint8_t *t, int n) {
    int hl = (t[12] >> 4) * 4, flags = t[13], len = n - hl;
    if ((phase != P_SYN && phase != P_OPEN) || hl < 20 || len < 0) return;
    if (get16(t) != target.port || get16(t + 2) != sport) return;
    uint32_t seq = get32(t + 4), ack = get32(t + 8);

    if (phase == P_SYN) {
        if ((flags & T_ACK) && ack != snd_una + 1) return;
        if (flags & T_RST) { finish(P_FAILED, "The site refused the connection."); return; }
        if ((flags & (T_SYN | T_ACK)) != (T_SYN | T_ACK)) return;
        rcv_nxt = seq + 1;
        snd_una = ack;
        snd_nxt = snd_una + (uint32_t)request_len;
        enter(P_OPEN, "Loading...");
        return;
    }
    if (flags & T_RST) {
        if (seq != rcv_nxt) return;
        if (rx_len) finish(P_DONE, ""); else finish(P_FAILED, "The site closed the connection.");
        return;
    }
    if ((flags & T_ACK) && (int32_t)(ack - snd_una) > 0 && (int32_t)(ack - snd_nxt) <= 0) snd_una = ack;

    /* Accept in-order data only, trimming anything already received. */
    const uint8_t *data = t + hl;
    int32_t old = (int32_t)(rcv_nxt - seq);
    if (old < 0) { send_tcp(T_ACK, snd_nxt, 0, 0); return; }        /* gap: ask again */
    if (old > len) { send_tcp(T_ACK, snd_nxt, 0, 0); return; }      /* old duplicate */
    data += old;
    int fresh = len - old, room = RX_CAP - rx_len;
    int keep = fresh < room ? fresh : room;
    if (keep < fresh) rx_truncated = 1;
    memcpy(rx + rx_len, data, (size_t)keep);
    rx_len += keep;
    rcv_nxt += (uint32_t)fresh;
    if (fresh) deadline = time_ms() + 20000;

    if (flags & T_FIN) {
        rcv_nxt++;
        send_tcp(T_ACK | T_FIN, snd_nxt, 0, 0);
        if (rx_len) finish(P_DONE, ""); else finish(P_FAILED, "The site sent an empty reply.");
    } else if (rx_truncated || http_complete(rx, rx_len)) {
        send_tcp(T_ACK | T_RST, snd_nxt, 0, 0);
        finish(P_DONE, "");
    } else if (fresh || old) {
        send_tcp(T_ACK, snd_nxt, 0, 0);
    }
}

static void give_to_library(int n) {
    pending_len = n;
    bs_net_poll();
}

static void on_frame(int n) {
    const bs_net_config_t *c = bs_net_get_config();
    uint32_t type = n >= 14 ? get16(frame + 12) : 0;
    if (type == 0x0806 && n >= 42) {
        const uint8_t *a = frame + 14;
        if (get16(a + 6) == 2) {
            if ((phase == P_ARP || phase == P_ARP_DNS) && get32(a + 14) == arp_ip) {
                memcpy(hop_mac, a + 8, 6);
                if (phase == P_ARP_DNS) enter(P_DNS, "Finding the site...");
                else enter(P_SYN, "Connecting...");
            }
            return;
        }
        give_to_library(n);                 /* which answers requests */
        return;
    }
    if (type != 0x0800 || n < 34) return;
    const uint8_t *ip = frame + 14;
    int hl = (ip[0] & 15) * 4, total = (int)get16(ip + 2);
    if (ip[0] >> 4 != 4 || hl < 20 || total > n - 14 || total < hl) return;
    if (ip[9] == 17 && total >= hl + 8 && get16(ip + hl + 2) == 68) {       /* lease renewal */
        give_to_library(n);
        return;
    }
    if (get32(ip + 16) != c->local_ip || (get16(ip + 6) & 0x3fff)) return;  /* fragments */
    uint32_t dst = get32(ip + 16), broadcast = c->local_ip | 0xff;
    if (dst != c->local_ip && dst != 0xffffffffu && dst != broadcast) return;
    if (get16(ip + 6) & 0x3fff) return;                                     /* fragments */
    if (fold(sum16(0, ip, hl))) return;
    const uint8_t *seg = ip + hl;
    int len = total - hl;
    uint32_t src = get32(ip + 12);
    if (ip[9] == 17 && len >= 8) {
        int ulen = (int)get16(seg + 4);
        if (ulen < 8 || ulen > len) return;
        if (get16(seg + 6) && fold(sum16(sum16((uint32_t)(17 + ulen), ip + 12, 8), seg, ulen))) return;
        len = ulen;
        if (listener && get16(seg + 2) == listen_port) {
            struct net_peer from = { src, (uint16_t)get16(seg), { 0 } };
            memcpy(from.mac, frame + 6, 6);
            listener(&from, (const char *)seg + 8, len - 8);
            return;
        }
        if (src == c->dns_ip && get16(seg) == 53 && get16(seg + 2) == dns_port) on_dns(seg + 8, len - 8);
    } else if (ip[9] == 6 && len >= 20 && src == remote_ip) {
        if (fold(sum16(sum16((uint32_t)(6 + len), ip + 12, 8), seg, len))) return;
        on_tcp(seg, len);
    }
}

void net_poll(void) {
    if (!up) return;
    int n;
    for (int budget = 32; budget && (n = virtio_net_recv(frame, sizeof frame)) > 0; budget--) on_frame(n);
    bs_net_poll();                          /* with nothing pending, renews the lease */

    if (fetch_status(0) != FETCH_BUSY) return;
    uint64_t now = time_ms();
    if (now >= deadline) {
        if (phase == P_OPEN) send_tcp(T_RST | T_ACK, snd_nxt, 0, 0);
        finish(P_FAILED, phase == P_DNS || phase == P_ARP_DNS ? "The address lookup got no answer."
                                                              : "The site took too long to answer.");
    } else if (now >= retry_at) {
        transmit();
        retry_ms *= 2;
        retry_at = now + retry_ms;
    }
}
