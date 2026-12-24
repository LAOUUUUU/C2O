"""The other end of the cable for the boot tests (N1): a scripted host at
10.0.2.2 behind QEMU's `-netdev dgram`, where one UDP datagram on 127.0.0.1
is one raw Ethernet frame. It answers ARP and ping, echoes UDP on port
9700, and on demand sends the guest (10.0.2.15) broken frames with good ones
between them ("go"), or a flood ("flood"). Every frame the guest sends is
checked: addresses, lengths, checksums. Our own code.

  peer.py REPORT [LIMIT]   prints "OURS THEIRS" (the two ports for QEMU's
                           remote.port and local.port), runs until it is
                           told to end (SIGTERM) or LIMIT seconds pass, then
                           writes REPORT: "ok: ..." or what was wrong."""
import random
import select
import signal
import socket
import struct
import sys
import time

GUEST, US = bytes([10, 0, 2, 15]), bytes([10, 0, 2, 2])
OUR_MAC, ALL = bytes.fromhex("52550a000202"), b"\xff" * 6
rnd = random.Random(1)


def ck(data):
    if len(data) & 1:
        data += b"\0"
    s = sum(struct.unpack(">%dH" % (len(data) // 2), data))
    while s >> 16:
        s = (s & 0xFFFF) + (s >> 16)
    return ~s & 0xFFFF


def eth(dst, typ, body, src=OUR_MAC):
    return (dst + src + struct.pack(">H", typ) + body).ljust(60, b"\0")


def ip(proto, body, src=US, dst=GUEST, ident=1, frag=0, ttl=64, ver=0x45, total=None, opts=b"", sumxor=0):
    hl = 20 + len(opts)
    if opts:
        ver = 0x40 | hl // 4
    h = struct.pack(">BBHHHBBH4s4s", ver, 0, hl + len(body) if total is None else total, ident, frag, ttl, proto, 0,
                    src, dst) + opts
    h = h[:10] + struct.pack(">H", ck(h) ^ sumxor) + h[12:]
    return h + body


def udp(sport, dport, data, src=US, dst=GUEST, length=None, sumxor=0):
    n = 8 + len(data) if length is None else length
    h = struct.pack(">HHHH", sport, dport, n, 0)
    c = ck(src + dst + struct.pack(">BBH", 0, 17, 8 + len(data)) + h + data) or 0xFFFF
    return struct.pack(">HHHH", sport, dport, n, c ^ sumxor) + data


def icmp(typ, code, rest, data=b""):
    h = struct.pack(">BBHI", typ, code, 0, rest) + data
    return h[:2] + struct.pack(">H", ck(h)) + h[4:]


def arp(op, sha, spa, tha, tpa):
    return struct.pack(">HHBBH6s4s6s4s", 1, 0x800, 6, 4, op, sha, spa, tha, tpa)


class Peer:
    def __init__(self):
        self.s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1 << 20)
        self.s.bind(("127.0.0.1", 0))
        t = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        t.bind(("127.0.0.1", 0))
        self.qemu = t.getsockname()
        t.close()
        self.mac = None
        self.wrong, self.seen, self.sent = [], 0, 0
        self.parts = {}
        self.flood_until, self.scripting = 0, False
        self.answers = 0                # to our ARP questions

    def send(self, frame):
        self.sent += 1
        try:
            self.s.sendto(frame, self.qemu)
        except OSError:
            pass                        # QEMU isn't there yet, or its buffer is full: a lost frame

    def bad(self, what, f):
        if len(self.wrong) < 20:
            self.wrong.append("%s: %s" % (what, f[:80].hex()))

    # ---- what the guest sends ----
    def frame(self, f):
        self.seen += 1
        if len(f) < 60 or len(f) > 1514:
            return self.bad("length %d" % len(f), f)
        dst, src, typ = f[:6], f[6:12], struct.unpack(">H", f[12:14])[0]
        if src[0] & 1 or not any(src) or (self.mac and src != self.mac):
            return self.bad("source address", f)
        self.mac = src
        if dst not in (OUR_MAC, ALL):
            return self.bad("sent to somebody else", f)
        if typ == 0x806:
            return self.arp(f)
        if typ == 0x800:
            return self.ip(f, dst)
        self.bad("type", f)

    def arp(self, f):
        a = f[14:42]
        if a[:6] != b"\0\1\x08\0\x06\x04" or a[8:14] != self.mac or a[6:8] not in (b"\0\1", b"\0\2") or any(f[42:]):
            return self.bad("ARP", f)
        if a[7] == 2:
            self.answers += 1
        elif a[24:28] == US:
            self.send(eth(self.mac, 0x806, arp(2, OUR_MAC, US, self.mac, a[14:18])))

    def ip(self, f, dst):
        p = f[14:]
        total, ident, frag = struct.unpack(">HHH", p[2:8])
        if p[0] != 0x45 or total > len(p) or ck(p[:20]) or any(p[total:]) or p[12:16] != GUEST:
            return self.bad("IP header", f)
        body = p[20:total]
        if frag & 0x3FFF:                # put together in order, as they are sent
            key = (ident, p[9])
            self.parts.setdefault(key, []).append(((frag & 0x1FFF) * 8, body))
            if frag & 0x2000:
                return None
            whole = b""
            for off, b in self.parts.pop(key):
                if off != len(whole):
                    return self.bad("fragments", f)
                whole += b
            body = whole
        if p[16:20] != US:
            return None
        if p[9] == 17:
            sport, dport, n, c = struct.unpack(">HHHH", body[:8])
            if n != len(body) or not c or ck(p[12:20] + struct.pack(">BBH", 0, 17, n) + body):
                return self.bad("UDP", f)
            return self.udp(sport, dport, body[8:])
        if p[9] == 1:
            if ck(body):
                return self.bad("ICMP checksum", f)
            if body[0] == 8:
                self.datagram(1, icmp(0, 0, struct.unpack(">I", body[4:8])[0], body[8:]))
            return None
        self.bad("protocol", f)

    def datagram(self, proto, body, ident=None):
        ident = rnd.randrange(65536) if ident is None else ident
        for off in range(0, max(len(body), 1), 1480):
            part = body[off:off + 1480]
            more = 0x2000 if off + 1480 < len(body) else 0
            self.send(eth(self.mac, 0x800, ip(proto, part, ident=ident, frag=off // 8 | more)))

    def udp(self, sport, dport, data):
        if dport != 9700:
            return
        if data == b"go":
            self.datagram(17, udp(9700, sport, b"started"))
            self.scripting = True
            self.script(sport)
            self.scripting = False
            self.datagram(17, udp(9700, sport, b"done"))
        elif data == b"flood":
            self.flood_until = time.monotonic() + 5
        else:
            self.datagram(17, udp(9700, sport, data))

    # ---- what it sends to the guest ----
    def script(self, port):
        m, n = self.mac, 0
        evil = udp(9700, port, b"evil" + b"x" * 60)
        to = lambda body, **k: eth(m, 0x800, ip(17, body, **k))
        fr = lambda off, more: off // 8 | (0x2000 if more else 0)
        fake = ip(17, udp(port, 9700, b"q"), src=GUEST, dst=US)
        frames = [
            # frames
            b"\1", m, m + OUR_MAC, m + OUR_MAC + b"\x08", (m + OUR_MAC + b"\x08\0"), m + OUR_MAC + b"\x08\x06\0\1",
            to(evil)[:33], to(evil).ljust(1515, b"\0"), to(evil).ljust(3000, b"\0"), to(evil).ljust(9000, b"\0"),
            eth(bytes.fromhex("525400999999"), 0x800, ip(17, evil)), eth(m, 0x800, ip(17, evil), src=ALL),
            eth(m, 0x88CC, evil), eth(m, 0x8100, b"\0\1\x08\0" + ip(17, evil)), eth(m, 0x86DD, evil), eth(m, 64, evil),
            # ARP: cut, of other kinds, lies about our own addresses
            eth(m, 0x806, b""), eth(m, 0x806, arp(1, OUR_MAC, US, ALL, GUEST)[:20]),
            eth(m, 0x806, b"\0\6" + arp(1, OUR_MAC, US, ALL, GUEST)[2:]), eth(m, 0x806, arp(9, OUR_MAC, US, m, GUEST)),
            eth(ALL, 0x806, arp(2, OUR_MAC, GUEST, OUR_MAC, GUEST)), eth(m, 0x806, arp(2, ALL, US, m, GUEST)),
            # IP headers
            to(evil, ver=0x44), to(evil, ver=0x65), to(evil, ver=0x4F), to(evil, total=19), to(evil, total=1400),
            to(evil, sumxor=1), to(evil, sumxor=0x8000), to(evil, opts=b"\x83\7\4\1\2\3\4\0"), to(evil,
                opts=b"\7\0\0\0"),
            to(evil, opts=b"\7\xff\0\0"), eth(m, 0x800, b""), eth(m, 0x800, b"\x45"),
            # sources and destinations that can't be
            to(udp(9700, port, b"evil", src=b"\x7f\0\0\1"), src=b"\x7f\0\0\1"),
            to(udp(9700, port, b"evil", src=GUEST), src=GUEST), to(udp(9700, port, b"evil", src=ALL[:4]), src=ALL[:4]),
            to(udp(9700, port, b"evil", src=b"\xe0\0\0\1"), src=b"\xe0\0\0\1"),
            to(udp(9700, port, b"evil", src=b"\0\0\0\0"), src=b"\0\0\0\0"),
            to(udp(9700, port, b"evil", dst=b"\x7f\0\0\1"), dst=b"\x7f\0\0\1"),
            to(udp(9700, port, b"evil", dst=b"\x0a\0\2\x63"), dst=b"\x0a\0\2\x63"),
            # UDP
            to(udp(9700, port, b"evil", sumxor=1)), to(udp(9700, port, b"evil", length=7)), to(b"\0\1"),
            to(udp(9700, port, b"evil", length=600)), to(udp(9700, 0, b"evil")), to(udp(9700, 9999, b"evil")),
            # ICMP: about datagrams never sent, cut, of kinds nobody knows
            eth(m, 0x800, ip(1, icmp(3, 3, 0, fake))), eth(m, 0x800, ip(1, icmp(3, 4, 0, fake[:9]))),
            eth(m, 0x800, ip(1, icmp(3, 3, 0))), eth(m, 0x800, ip(1, b"\3")),
            eth(m, 0x800, ip(1, icmp(5, 1, 0x0A000263, fake))),
            eth(m, 0x800, ip(1, icmp(250, 9, 7, b"?"))), eth(m, 0x800, ip(1, b"\x08\0\0\0\0\0\0\0")),
            eth(m, 0x800, ip(99, evil)),
            # fragments: overlapping, past the end of any datagram, alone, of length 0, not a multiple of 8
            eth(m, 0x800, ip(17, evil[:40], ident=900, frag=fr(0, 1))),
            eth(m, 0x800, ip(17, evil[32:], ident=900, frag=fr(32, 0))),
            eth(m, 0x800, ip(17, evil, ident=901, frag=0x1FFF)), eth(m, 0x800, ip(17, evil, ident=902, frag=0x3FFF)),
            eth(m, 0x800, ip(17, evil[:40], ident=903, frag=fr(0, 1))),
            eth(m, 0x800, ip(17, b"", ident=904, frag=0x2000)),
            eth(m, 0x800, ip(17, evil[:39], ident=905, frag=fr(0, 1))),
        ]
        whole = to(evil)
        end = 14 + 20 + len(evil)
        for _ in range(1500):           # one byte changed under a checksum: never delivered
            f = bytearray(whole)
            f[rnd.randrange(14, end)] ^= rnd.randrange(1, 256)
            frames.append(bytes(f))
        for _ in range(2500):           # noise with a believable start
            typ = rnd.choice((0x800, 0x800, 0x806, rnd.randrange(65536)))
            body = bytearray(rnd.randbytes(rnd.choice((0, 5, 20, 28, 46, 200, 1500, rnd.randrange(1501)))))
            if len(body) >= 20 and typ == 0x800 and rnd.random() < 0.8:
                struct.pack_into(">BBHHHBB", body, 0, 0x45, 0, len(body), rnd.randrange(65536),
                                 rnd.choice((0, 0, rnd.randrange(65536))), 64, rnd.choice((1, 17, 6)))
                body[12:20] = US + GUEST
                body[10:12] = b"\0\0"
                struct.pack_into(">H", body, 10, ck(bytes(body[:20])))
                if body[9] == 17 and len(body) >= 28:       # a UDP checksum of 0 means "none": not noise then
                    body[26:28] = body[26:28] if any(body[26:28]) else b"\1\1"
            frames.append(eth(m, typ, bytes(body)))
        for i, f in enumerate(frames):
            self.send(f)
            if i % 100 == 50:           # and good ones, some in pieces and out of order
                g = udp(9700, port, b"good" + rnd.randbytes(rnd.randrange(900)))
                cut = min(len(g) - 1, 8 * rnd.randrange(1, 40)) & ~7
                if i % 200 == 50 and cut:
                    self.send(eth(m, 0x800, ip(17, g[cut:], ident=5000 + i, frag=fr(cut, 0))))
                    self.send(eth(m, 0x800, ip(17, g[:cut], ident=5000 + i, frag=fr(0, 1))))
                else:
                    self.send(to(g))
            if i % 16 == 0:
                self.pace()
        self.pace()
        self.pump(0.3)

    def pace(self):
        """Wait until the guest has worked through what it was sent: it answers
        an ARP question after it. (Not by the clock: a Mac may stretch a wait
        of 2 ms to 100.)"""
        before = self.answers
        self.send(eth(ALL, 0x806, arp(1, OUR_MAC, US, bytes(6), GUEST)))
        end = time.monotonic() + 0.5
        while self.answers == before and time.monotonic() < end:
            self.pump(0.5, once=True)

    def pump(self, wait, once=False):
        """Take what the guest sent for that long (no commands inside a script)."""
        end = time.monotonic() + wait
        while True:
            r, _, _ = select.select([self.s], [], [], max(0, end - time.monotonic()))
            if not r:
                return
            f = self.s.recv(65536)
            if not self.scripting or f[42:44] != b"go":
                self.frame(f)
            if once:
                return

    def flood(self):
        """120 frames for ports nobody reads, then a look at what came."""
        for _ in range(120):
            port = 9701 + rnd.randrange(48)
            self.send(eth(self.mac, 0x800, ip(17, udp(9, port, b"f" * rnd.choice((1, 200, 1400))))))


def main():
    report, end = sys.argv[1], time.monotonic() + (float(sys.argv[2]) if len(sys.argv) > 2 else 60)
    p, stop = Peer(), []
    signal.signal(signal.SIGTERM, lambda *_: stop.append(1))
    print(p.s.getsockname()[1], p.qemu[1], flush=True)
    while time.monotonic() < end and not stop:
        flooding = time.monotonic() < p.flood_until
        r, _, _ = select.select([p.s], [], [], 0 if flooding else 0.5)
        if r:
            p.frame(p.s.recv(65536))
        elif flooding:
            p.flood()
            p.pace()
    with open(report, "w", encoding="utf-8") as h:
        if p.wrong or not p.seen:
            h.write("wrong: %s\n" % ("\n".join(p.wrong) or "the guest sent nothing"))
        else:
            h.write("ok: %d frames from the guest, all well made; %d sent to it\n" % (p.seen, p.sent))


if __name__ == "__main__":
    main()
