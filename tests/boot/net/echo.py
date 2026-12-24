"""A UDP echo server for the boot tests, on 127.0.0.1 only (QEMU's user
network shows it to the guest at 10.0.2.2). Prints its port, then answers
for LIMIT seconds (it is stopped by its pid). Our own code.
  echo.py [LIMIT]"""
import select
import socket
import sys
import time


def main():
    end = time.monotonic() + (float(sys.argv[1]) if len(sys.argv) > 1 else 120)
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1 << 20)
    s.bind(("127.0.0.1", 0))
    print(s.getsockname()[1], flush=True)
    while time.monotonic() < end:
        ready, _, _ = select.select([s], [], [], 1)
        if s in ready:
            data, who = s.recvfrom(65536)
            try:
                s.sendto(data, who)
            except OSError as e:
                print("echo.py:", e, file=sys.stderr)


if __name__ == "__main__":
    main()
