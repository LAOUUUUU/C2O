"""A host that breaks TCP's rules, for the boot tests (N2b): peer.py's end of
the cable with a TCP of its own, one behaviour for each port the guest
(user/tcptest.c, tcp-peer) connects to. Every frame the guest sends is
checked and kept in a capture. Our own code.

  7010 says nothing                 7014 connects, then says nothing
  7011 refuses                      7015 floods the guest's port 7000 with SYNs,
  7012 tricks with its window            an honest client among them
  7013 sends junk between the text  7016 resets in the middle

  tcppeer.py REPORT CAPTURE [LIMIT]   prints "OURS THEIRS" as peer.py does."""
import random
import select
import signal
import struct
import sys
import time

from peer import GUEST, US, Peer, ck, eth, ip
from tcphost import text

FIN, SYN, RST, PSH, ACK = 1, 2, 4, 8, 16
M = 0xFFFFFFFF
FAR = bytes([198, 51, 100])
WINDOWS = [0, 0, 1, 0, 3000, 100, 0, 65535, 500, 1, 8000, 0]
rnd = random.Random(2)


def seg(sport, dport, seq, ack, flags, wnd=65535, data=b"", opts=b"", src=US, sumxor=0, hl=None):
    opts += b"\0" * (-len(opts) % 4)
    h = struct.pack(">HHIIBBHHH", sport, dport, seq & M, ack & M,
                    (5 + len(opts) // 4 if hl is None else hl) << 4, flags, wnd, 0, 0) + opts + data
    c = ck(src + GUEST + struct.pack(">BBH", 0, 6, len(h)) + h) ^ sumxor
    return h[:16] + struct.pack(">H", c) + h[18:]


def ahead(a, b):
    """How far a is ahead of b, modulo 2^32."""
    d = (a - b) & M
    return d - (1 << 32) if d >> 31 else d


class Conn:
    def __init__(self, peer, ours, theirs, seq):
        self.p, self.ours, self.theirs = peer, ours, theirs
        self.iss = rnd.randrange(1 << 32)
        self.base = self.una = self.snd = (self.iss + 1) & M
        self.first = self.rcv = self.edge = (seq + 1) & M       # edge: the furthest one ever offered
        self.got, self.fin, self.up, self.dead = b"", False, False, False
        self.wnd = 0 if ours == 7012 else 65535
        self.next, self.step = 0, 0

    def send(self, flags, data=b"", seq=None, ack=None, wnd=None, **k):
        wnd = self.wnd if wnd is None else wnd
        ack = self.rcv if ack is None else ack
        if ahead(ack, self.rcv) <= 0 < ahead(ack + wnd, self.edge):
            self.edge = (ack + wnd) & M
        self.p.tcp_out(seg(self.ours, self.theirs, self.snd if seq is None else seq, ack, flags, wnd, data, **k))

    def segment(self, seq, ack, flags, data):
        if flags & RST:
            self.dead = True
            return
        if self.ours == 7014:
            return
        self.up = True
        old, last = self.rcv, seq + len(data)
        if ahead(last, self.edge) > 1:                          # one byte may probe
            self.p.wrong.append("port %d: text beyond the window, by %d" % (self.ours, ahead(last, self.edge)))
        if ahead(ack, self.una) > 0 and ahead(ack, self.snd) <= 0:
            self.una = ack
        off = ahead(self.rcv, seq)
        if 0 <= off < len(data):
            self.got += data[off:]
            self.rcv = last & M
        if flags & FIN and self.rcv == last & M:
            self.rcv = (self.rcv + 1) & M
            self.fin = True
        if self.ours == 7016 and len(self.got) > 50000:
            self.send(RST | ACK)
            self.dead = True
        elif self.rcv != old and self.ours != 7012:
            self.send(ACK)

    def tick(self, now):
        if not self.up or now < self.next:
            return
        if self.ours == 7012:
            self.window(now)
        elif self.ours == 7013 and self.got[:2] == b"go":
            self.junk(now)
        elif self.ours == 7015 and self.got[:5] == b"flood" and not self.step:
            self.step = 1
            self.p.flood_syns()

    def window(self, now):
        """0, a byte, 0 again, large, smaller than what is on its way ..."""
        if self.fin:
            self.next, self.wnd = now + 0.3, 65535
            if ahead(self.una, self.base) == 3:                 # our two bytes and the FIN arrived
                self.dead = True
                return
            self.snd = (self.base + 3) & M
            self.send(PSH | ACK | FIN, b"ok" if self.got == text(0, 60000) else b"no", seq=self.base)
            return
        self.next = now + 0.05
        self.wnd = WINDOWS[self.step] if self.step < len(WINDOWS) else 20000
        self.step += 1
        self.send(ACK)
        self.send(ACK, ack=self.rcv + 100000)                   # what was never sent
        self.send(ACK, ack=self.first - 1, wnd=7)               # older than anything
        self.send(ACK, opts=b"\1\1\5\x0a" + struct.pack(">II", (self.rcv + 90000) & M, (self.rcv + 90010) & M))

    def junk(self, now):
        """Text, 20 segments at a time from what is not acknowledged on, with
        a few that aren't right before each."""
        total, at = 100000, ahead(self.una, self.base)
        if at > total:
            self.dead = True
            return
        self.next = now + 0.2
        for _ in range(20):
            for _ in range(rnd.randrange(12)):
                self.one_wrong()
            n = min(rnd.randrange(1, 1461), total - at)
            flags = ACK if n else ACK | FIN
            self.send(flags, text(at, n), seq=self.base + at)
            at += n or 1
            if ahead(self.base + at, self.snd) > 0:
                self.snd = (self.base + at) & M
            if at > total:
                break

    def one_wrong(self):
        evil = b"evil" * rnd.randrange(1, 300)
        far = self.snd + rnd.choice((1, -1)) * rnd.randrange(3000000, 1 << 30)
        k = rnd.randrange(12)
        if k == 0:
            self.send(ACK, evil, sumxor=rnd.randrange(1, 65535))
        elif k == 1:
            self.send(ACK, evil[:20], hl=rnd.choice((0, 4, 15)))
        elif k == 2:
            self.send(ACK, evil, seq=far)
        elif k == 3:
            self.send(RST, seq=self.snd + rnd.randrange(2000, 30000))
        elif k == 4:
            self.send(SYN, seq=self.snd + rnd.randrange(30000))
        elif k == 5:
            self.send(ACK, evil, ack=self.rcv + rnd.randrange(1000, 1 << 30))
        elif k == 6:
            self.send(ACK, evil, opts=rnd.choice((b"\5\0", b"\5\x21", b"\x08\1", b"\2\xff")))
        elif k == 7:
            self.send(SYN | FIN | RST | ACK, evil, seq=far)
        elif k == 8:
            self.send(0, evil)                                  # no ACK at all
        elif k == 9:
            self.p.tcp_out(seg(rnd.randrange(1, 65536), rnd.randrange(1, 7000), rnd.randrange(1 << 32),
                               rnd.randrange(1 << 32), rnd.choice((ACK, FIN | ACK, RST, 0)), data=evil))
        elif k == 10:
            self.p.tcp_out(evil[:rnd.randrange(20)])
        else:
            self.send(FIN | ACK, seq=far)


class TcpPeer(Peer):
    def __init__(self, capture):
        super().__init__()
        self.conns, self.honest = {}, None
        self.cap = open(capture, "wb")
        self.cap.write(struct.pack("<IHHiIII", 0xA1B2C3D4, 2, 4, 0, 0, 65535, 1))

    def tcp_out(self, segment, src=US):
        self.send(eth(self.mac, 0x800, ip(6, segment, src=src, ident=rnd.randrange(65536))))

    def frame(self, f):
        self.cap.write(struct.pack("<IIII", self.seen // 1000, self.seen % 1000, len(f), len(f)) + f)
        super().frame(f)

    def ip(self, f, dst):
        p = f[14:]
        if p[9] != 6:
            return super().ip(f, dst)
        total = struct.unpack(">H", p[2:4])[0]
        if p[0] != 0x45 or total > len(p) or ck(p[:20]) or any(p[total:]) or p[12:16] != GUEST:
            return self.bad("IP header", f)
        t = p[20:total]
        if len(t) < 20 or ck(p[12:20] + struct.pack(">BBH", 0, 6, len(t)) + t):
            return self.bad("TCP checksum", f)
        sport, dport, seq, ack, hl, flags = struct.unpack(">HHIIBB", t[:14])
        hl = (hl >> 4) * 4
        if hl < 20 or hl > len(t) or not self.options(t[20:hl]) or (flags & SYN and flags & (FIN | RST)):
            return self.bad("TCP header", f)
        if p[16:20] != US:
            return None                                         # an answer to somebody who never asked
        if self.honest and dport == self.honest["port"]:
            return self.honest_in(seq, ack, flags, t[hl:])
        self.tcp(sport, dport, seq, ack, flags, t[hl:])

    @staticmethod
    def options(o):
        while o and o[0]:
            if o[0] == 1:
                o = o[1:]
                continue
            if len(o) < 2 or o[1] < 2 or o[1] > len(o):
                return False
            o = o[o[1]:]
        return not any(o)

    def tcp(self, sport, dport, seq, ack, flags, data):
        key = (sport, dport)
        if flags & SYN:
            if dport == 7011:
                self.tcp_out(seg(dport, sport, 0, seq + 1, RST | ACK))
            elif 7012 <= dport <= 7016:
                c = self.conns.get(key)
                if not c or c.first != (seq + 1) & M:
                    c = self.conns[key] = Conn(self, dport, sport, seq)
                c.send(SYN | ACK, seq=c.iss, opts=b"\2\4\5\xb4\1\1\4\2")
        elif key in self.conns and not self.conns[key].dead:
            self.conns[key].segment(seq, ack, flags, data)

    # ---- the flood, and one who means it ----
    def flood_syns(self):
        for i in range(3000):
            src = FAR + bytes([rnd.randrange(1, 255)])
            self.tcp_out(seg(rnd.randrange(1024, 65536), 7000, rnd.randrange(1 << 32), 0, SYN, opts=b"\2\4\5\xb4",
                             src=src), src=src)
            if i % 32 == 0:
                self.pace()
        self.honest = {"port": rnd.randrange(20000, 60000), "iss": rnd.randrange(1 << 32), "rcv": None, "at": 0,
                       "got": b""}

    def honest_out(self, now):
        h = self.honest
        if not h or now < h["at"]:
            return
        h["at"] = now + 0.5
        text_at = h["iss"] + 1
        if h["rcv"] is None:
            self.tcp_out(seg(h["port"], 7000, h["iss"], 0, SYN, opts=b"\2\4\5\xb4"))
        elif h["got"] != b"honest":
            self.tcp_out(seg(h["port"], 7000, text_at, h["rcv"], PSH | ACK, data=b"honest"))
        else:
            self.tcp_out(seg(h["port"], 7000, text_at + 6, h["rcv"], FIN | ACK))

    def honest_in(self, seq, ack, flags, data):
        h = self.honest
        if flags & RST:
            self.wrong.append("the honest client was reset")
            self.honest = None
        elif flags & SYN:
            if h["rcv"] is None and ack == (h["iss"] + 1) & M:
                h["rcv"], h["at"] = (seq + 1) & M, 0
        elif seq == h["rcv"] and (data or flags & FIN):
            h["got"] += data
            h["rcv"], h["at"] = (seq + len(data) + (flags & FIN)) & M, 0
            if flags & FIN:
                self.tcp_out(seg(h["port"], 7000, h["iss"] + 8, h["rcv"], ACK))
                self.honest = None

    def tick(self):
        now = time.monotonic()
        for c in list(self.conns.values()):
            if not c.dead:
                c.tick(now)
        self.honest_out(now)


def main():
    report, capture = sys.argv[1:3]
    end, stop = time.monotonic() + (float(sys.argv[3]) if len(sys.argv) > 3 else 60), []
    p = TcpPeer(capture)
    signal.signal(signal.SIGTERM, lambda *_: stop.append(1))
    print(p.s.getsockname()[1], p.qemu[1], flush=True)
    while time.monotonic() < end and not stop:
        r, _, _ = select.select([p.s], [], [], 0.02)
        while r:
            p.frame(p.s.recv(65536))
            r, _, _ = select.select([p.s], [], [], 0)
        p.tick()
    p.cap.close()
    with open(report, "w", encoding="utf-8") as h:
        if p.wrong or not p.seen:
            h.write("wrong: %s\n" % ("\n".join(p.wrong) or "the guest sent nothing"))
        else:
            h.write("ok: %d frames from the guest, all well made; %d sent to it\n" % (p.seen, p.sent))


if __name__ == "__main__":
    main()
