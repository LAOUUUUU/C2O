"""A bad cable between two C2Os (N2b): each QEMU's `-netdev dgram` sends its
frames here, on 127.0.0.1, and most of them go on to the other one: some are
lost, sent twice, or overtaken by the next, always the same ones for the same
traffic. The first two answers to each side's FIN are lost, too, so that it has
to be sent again. Our own code.

  relay.py REPORT LOSS [LIMIT]   LOSS in 1000. Prints "A B PA PB": our two
                                 ports and the two for the machines."""
import random
import select
import signal
import socket
import sys
import time


def ports_of_fin(f):
    """(the ports of a TCP segment as numbers, whether it carries a FIN), or None"""
    if len(f) < 54 or f[12:14] != b"\x08\0" or f[23] != 6:
        return None
    return int.from_bytes(f[34:36], "big"), int.from_bytes(f[36:38], "big"), f[47] & 1


def main():
    report, loss = sys.argv[1], int(sys.argv[2])
    end = time.monotonic() + (float(sys.argv[3]) if len(sys.argv) > 3 else 60)
    rnd = random.Random(1)
    s = [socket.socket(socket.AF_INET, socket.SOCK_DGRAM) for _ in range(4)]
    for x in s:
        x.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4 << 20)
        x.bind(("127.0.0.1", 0))
    names = [x.getsockname() for x in s]
    s[2].close()
    s[3].close()
    fins = {}                   # ports, as the sender of the FIN has them: how many answers were lost
    stop, count, held = [], [0, 0, 0, 0], [None, None]
    signal.signal(signal.SIGTERM, lambda *_: stop.append(1))
    print(*(n[1] for n in names), flush=True)

    def send(to, f):
        try:
            s[to].sendto(f, names[2 + to])
        except OSError:
            pass                # that machine isn't there yet, or its buffer is full

    while time.monotonic() < end and not stop:
        r, _, _ = select.select(s[:2], [], [], 0.01)
        for i in (0, 1):        # from machine i to the other
            to = 1 - i
            if s[i] in r:
                f = s[i].recv(65536)
                count[0] += 1
                t = ports_of_fin(f) if loss else None
                if t:
                    here, there = (t[0], t[1], i), (t[1], t[0], to)
                    if fins.get(there, 2) < 2:
                        fins[there] += 1
                        count[1] += 1
                        continue
                    if t[2]:
                        fins.setdefault(here, 0)
                k = rnd.randrange(1000)
                if k < loss:
                    count[1] += 1
                    continue
                if k < loss + loss // 2 and held[i] is None:
                    held[i] = f
                    count[2] += 1
                    continue
                send(to, f)
                if k >= 1000 - loss // 2:
                    send(to, f)
                    count[3] += 1
            if held[i] is not None:
                send(to, held[i])
                held[i] = None
    with open(report, "w", encoding="utf-8") as h:
        h.write("ok: %d frames, %d lost, %d overtaken, %d sent twice\n" % tuple(count))


if __name__ == "__main__":
    main()
