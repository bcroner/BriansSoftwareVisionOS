# SPDX-License-Identifier: AGPL-3.0-or-later
"""A hostile little network for the OS: one machine that is router, DHCP server,
DNS server and web server, and that loses, repeats and reorders packets."""
import random, socket, struct, threading, time

MAC = bytes.fromhex("525500000001")
IP = bytes([10, 0, 2, 2])
DNS = bytes([10, 0, 2, 3])
GUEST = bytes([10, 0, 2, 15])
SITE = bytes([93, 184, 1, 9])


def csum(b):
    if len(b) % 2:
        b += b"\0"
    s = sum(struct.unpack(f">{len(b) // 2}H", b))
    while s >> 16:
        s = (s & 0xFFFF) + (s >> 16)
    return ~s & 0xFFFF


class FakeNet:
    def __init__(self, body, drop=0.0, names=("site.test",), seed=1, lease=None):
        self.body, self.drop, self.names = body, drop, names
        self.lease, self.renewals, self.silent, self.others = lease, 0, False, []
        self.rng = random.Random(seed)
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind(("127.0.0.1", 0))
        probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        probe.bind(("127.0.0.1", 0))
        self.guest_port = probe.getsockname()[1]
        probe.close()
        self.outage_at, self.outage_until = None, 0     # lose everything for a second, once
        self.conns, self.bad, self.lossy, self.lost = {}, [], False, 0
        threading.Thread(target=self.run, daemon=True).start()

    def args(self):
        return ["-netdev", f"dgram,id=net0,local.type=inet,local.host=127.0.0.1,local.port={self.guest_port},"
                f"remote.type=inet,remote.host=127.0.0.1,remote.port={self.sock.getsockname()[1]}",
                "-device", "virtio-net-device,netdev=net0"]

    def send(self, frame):
        if time.time() < self.outage_until:
            self.lost += 1
            return
        if self.lossy and self.rng.random() < self.drop:
            self.lost += 1
            return
        self.sock.sendto(frame, ("127.0.0.1", self.guest_port))
        if self.lossy and self.rng.random() < self.drop / 2:
            self.sock.sendto(frame, ("127.0.0.1", self.guest_port))

    def ip(self, dst_mac, src, dst, proto, seg):
        at = 16 if proto == 6 else 6
        ck = csum(src + dst + struct.pack(">HH", proto, len(seg)) + seg)
        seg = seg[:at] + struct.pack(">H", ck) + seg[at + 2:]
        h = struct.pack(">BBHHHBBH", 0x45, 0, 20 + len(seg), 0, 0, 64, proto, 0) + src + dst
        h = h[:10] + struct.pack(">H", csum(h)) + h[12:]
        self.send(dst_mac + MAC + b"\x08\x00" + h + seg)

    def udp(self, mac, src, dst, sp, dp, data):
        self.ip(mac, src, dst, 17, struct.pack(">HHHH", sp, dp, 8 + len(data), 0) + data)

    def run(self):
        self.sock.settimeout(0.1)
        while True:
            self.resend()
            try:
                f = self.sock.recv(4096)
            except TimeoutError:
                continue
            if self.silent or time.time() < self.outage_until:
                continue
            if self.lossy and self.rng.random() < self.drop:
                self.lost += 1
                continue
            mac, kind = f[6:12], f[12:14]
            if kind == b"\x08\x06" and f[20:22] == b"\0\1" and f[38:42] in (IP, DNS):
                self.send(mac + MAC + b"\x08\x06\0\1\x08\0\6\4\0\2" + MAC + f[38:42] + mac + f[28:32])
            elif kind == b"\x08\x00":
                total = struct.unpack(">H", f[16:18])[0]
                ip, seg = f[14:34], f[34:14 + total]
                if csum(ip):
                    self.bad.append("ip checksum")
                if ip[9] == 17:
                    self.on_udp(mac, ip, seg)
                elif ip[9] == 6:
                    if csum(ip[12:20] + struct.pack(">HH", 6, len(seg)) + seg):
                        self.bad.append("tcp checksum")
                    self.on_tcp(mac, ip, seg)

    def on_udp(self, mac, ip, seg):
        sp, dp = struct.unpack(">HH", seg[:4])
        q = seg[8:]
        if dp == 67:
            offer = b"\5" if b"\x35\x01\x03" in q[240:] else b"\2"
            r = b"\2\1\6\0" + q[4:8] + bytes(8) + GUEST + IP + bytes(4) + q[28:44] + bytes(192) + b"\x63\x82\x53\x63"
            if any(q[12:16]):               # a client that already has an address
                self.renewals += 1
            if self.lease:
                r += b"\x33\4" + struct.pack(">I", self.lease)
            r += b"\x35\1" + offer + b"\x36\4" + IP + b"\1\4\xff\xff\xff\0\3\4" + IP + b"\6\4" + DNS + b"\xff"
            self.udp(b"\xff" * 6, IP, b"\xff" * 4, 67, 68, r + bytes(300 - len(r)) if len(r) < 300 else r)
        elif dp != 53:
            self.others.append((sp, dp, ip[16:20], q))
        elif ip[16:20] == DNS:
            if csum(ip[12:20] + struct.pack(">HH", 17, len(seg)) + seg):
                self.bad.append("udp checksum")
            n, labels = 12, []
            while q[n]:
                labels.append(q[n + 1:n + 1 + q[n]].decode())
                n += 1 + q[n]
            question = q[12:n + 5]
            if ".".join(labels) in self.names:
                # a CNAME first, as most real sites have
                a = (b"\xc0\x0c\0\5\0\1\0\0\0\x3c\0\4\1x\xc0\x0c" + b"\xc0\x0c\0\1\0\1\0\0\0\x3c\0\4" + SITE)
                r = q[:2] + b"\x81\x80\0\1\0\2\0\0\0\0" + question + a
            else:
                r = q[:2] + b"\x81\x83\0\1\0\0\0\0\0\0" + question
            self.udp(mac, DNS, GUEST, 53, sp, r)

    def seg(self, c, flags, seq, data=b""):
        self.ip(c["mac"], SITE, GUEST, 6,
                struct.pack(">HHIIBBHHH", 80, c["port"], seq & 0xFFFFFFFF, c["ack"], 0x50, flags, 60000, 0, 0) + data)

    def on_tcp(self, mac, ip, t):
        if ip[16:20] != SITE:
            return
        sp, dp, seq, ack = struct.unpack(">HHII", t[:12])
        flags, data = t[13], t[(t[12] >> 4) * 4:]
        if flags & 2:
            # a sequence number that wraps during the transfer
            c = self.conns.setdefault(sp, {"mac": mac, "port": sp, "iss": 0xFFFFF000, "ack": seq + 1, "req": b"", "una": 0, "open": True, "tries": 0})
            self.seg(c, 0x12, c["iss"])
            return
        c = self.conns.get(sp)
        if not c or not c["open"]:
            return
        if flags & 4:
            c["open"] = False
            return
        if data and seq == c["ack"]:
            c["req"] += data
            c["ack"] = (c["ack"] + len(data)) & 0xFFFFFFFF
        if not c["req"].endswith(b"\r\n\r\n"):
            return
        c["una"] = max(c["una"], (ack - c["iss"] - 1) & 0xFFFFFFFF if ack else 0)
        if c["una"] > len(self.body):
            c["open"] = False
            return
        if self.outage_at is not None and c["una"] >= self.outage_at:
            self.outage_at, self.outage_until = None, time.time() + 1
        self.push(c)

    def resend(self):
        """What any real server does when nothing has been acknowledged for a while."""
        for c in self.conns.values():
            if c["open"] and c.get("pushed") and time.time() - c["pushed"] > 0.4 and c["tries"] < 40:
                c["tries"] += 1
                self.push(c)

    def push(self, c):
        c["pushed"] = time.time()
        # go-back-N: every ACK (re)sends the next few segments, in a jumbled order
        window = []
        for i in range(4):
            at = c["una"] + i * 1460
            if at < len(self.body) or at == 0:
                window.append((at, self.body[at:at + 1460]))
        if self.lossy:
            self.rng.shuffle(window)
        for at, chunk in window:
            last = at + len(chunk) >= len(self.body)
            self.seg(c, 0x11 if last else 0x10, c["iss"] + 1 + at, chunk)
        if c["una"] == len(self.body):
            self.seg(c, 0x11, c["iss"] + 1 + c["una"])
