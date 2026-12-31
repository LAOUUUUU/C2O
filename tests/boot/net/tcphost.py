"""TCP on the host for the boot tests (N2b), on 127.0.0.1 only; QEMU's user
network shows it to the guest at 10.0.2.2. Our own code.

  tcphost.py serve [LIMIT]         prints its port. A connection says what it
                                   wants in its first line: "echo", "close",
                                   "reset", "hello" (a line back), "escapes" (what
                                   a terminal must not obey), "sink N" (reads N bytes and their
                                   end, answers "ok" if the SHA-256 is that of
                                   the text the guest was to send) or "source
                                   N" (sends that text).
  tcphost.py clients PORT REPORT [LIMIT]
                                   40 clients at once and 10 after them to
                                   PORT, which QEMU passes on to the guest: each
                                   sends text, closes its side, and wants the
                                   text back. Then "bye".
  tcphost.py visit PORT [LIMIT]    one client, again and again until the guest
                                   is there: sends HOSTILE, prints what it is
                                   sent. For "c2o net listen"."""
import hashlib
import socket
import struct
import sys
import threading
import time

BLOCK = 65521


def make_block():
    """The guest's text (user/tcptest.c): this block again and again."""
    x, b = 1, bytearray()
    for _ in range(BLOCK):
        x = (x * 1103515245 + 12345) & 0xFFFFFFFF
        b.append(x >> 16 & 255)
    return bytes(b)


TEXT = make_block()
# Clears the screen, renames the window, turns the writing round, and isn't UTF-8.
HOSTILE = b"from outside: \x1b[2J\x1b]0;owned\x07 \xe2\x80\xae \xff end \xc3\xa9\r\nsecond line\n"


def text(start, n):
    s = start % BLOCK
    return (TEXT * ((s + n) // BLOCK + 1))[s:s + n]


def sha_of(n):
    h, big = hashlib.sha256(), TEXT * 16
    while n >= len(big):
        h.update(big)
        n -= len(big)
    h.update(text(0, n))
    return h.digest()


def reset(c):
    c.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))


def handle(c):
    try:
        first = b""
        while not first.endswith(b"\n"):
            b = c.recv(1)
            if not b:
                return
            first += b
        word, _, n = first.decode().strip().partition(" ")
        n = int(n or 0)
        if word == "echo":
            while True:
                b = c.recv(65536)
                if not b:
                    break
                c.sendall(b)
        elif word == "sink":
            h, got, buf = hashlib.sha256(), 0, bytearray(1 << 18)
            while True:
                k = c.recv_into(buf)
                if not k:
                    break
                h.update(memoryview(buf)[:k])
                got += k
            c.sendall(b"ok" if got == n and h.digest() == sha_of(n) else b"wrong")
        elif word == "source":
            big, at = TEXT * 16, 0
            while at < n:
                k = min(len(big), n - at)
                c.sendall(memoryview(big)[:k])
                at += k
        elif word == "hello":
            c.sendall(b"good day from the host\n")
        elif word == "escapes":
            c.sendall(HOSTILE)
        elif word == "reset":
            reset(c)
    except OSError as e:
        print("tcphost.py:", e, file=sys.stderr)
    finally:
        c.close()


def serve(limit):
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    s.listen(64)
    print(s.getsockname()[1], flush=True)
    s.settimeout(1)
    end = time.monotonic() + limit
    while time.monotonic() < end:
        try:
            c, _ = s.accept()
        except socket.timeout:
            continue
        c.settimeout(None)
        threading.Thread(target=handle, args=(c,), daemon=True).start()


def talk(port, data, end):
    """data there and back. QEMU answers for a guest that isn't there yet, and
    then closes: that is tried again."""
    while True:
        try:
            with socket.create_connection(("127.0.0.1", port), 5) as c:
                c.settimeout(20)
                c.sendall(data)
                c.shutdown(socket.SHUT_WR)
                got = b""
                while True:
                    b = c.recv(65536)
                    if not b:
                        break
                    got += b
            if got == data:
                return None
            if got:
                return "%d bytes back for %d" % (len(got), len(data))
        except OSError as e:
            if time.monotonic() > end:
                return str(e)
        if time.monotonic() > end:
            return "nobody answers"
        time.sleep(0.2)


def visit(port, limit):
    end = time.monotonic() + limit
    print("ready", flush=True)
    while time.monotonic() < end:
        got = b""
        try:
            with socket.create_connection(("127.0.0.1", port), 5) as c:
                c.settimeout(20)
                c.sendall(HOSTILE + b"the visitor's line\n")
                while b := c.recv(65536):
                    got += b
        except OSError:                                     # QEMU answers for a guest that isn't there yet
            pass
        if got:
            print("got:", got, flush=True)
            return
        time.sleep(0.2)


def clients(port, report, limit):
    end = time.monotonic() + limit
    print("ready", flush=True)
    # The guest's test runs twice: until it no longer answers.
    rounds = 0
    wrong = []
    while not wrong:
        e = talk(port, text(0, 10), end if not rounds else time.monotonic() + 10)
        if e:
            wrong += [e] if not rounds else []
            break
        for many in (40, 10):
            answers = []
            ts = [threading.Thread(target=lambda i=i: answers.append(talk(port, text(i * 1000, 1 + i * 997), end)))
                  for i in range(many)]
            for t in ts:
                t.start()
            for t in ts:
                t.join()
            wrong += [a for a in answers if a]
        wrong += [a for a in [talk(port, b"bye", end)] if a]
        rounds += 1
        with open(report, "w", encoding="utf-8") as h:
            h.write("wrong: %s\n" % wrong if wrong else "ok: %d times 50 clients got their text back\n" % rounds)
        if rounds == 2:
            break
    if wrong:
        with open(report, "w", encoding="utf-8") as h:
            h.write("wrong: %s\n" % wrong)


def main():
    if sys.argv[1] == "serve":
        serve(float(sys.argv[2]) if len(sys.argv) > 2 else 120)
    elif sys.argv[1] == "visit":
        visit(int(sys.argv[2]), float(sys.argv[3]) if len(sys.argv) > 3 else 60)
    else:
        clients(int(sys.argv[2]), sys.argv[3], float(sys.argv[4]) if len(sys.argv) > 4 else 60)


if __name__ == "__main__":
    main()
