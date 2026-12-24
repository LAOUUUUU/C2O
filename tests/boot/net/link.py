"""Pulls the guest's network cable and puts it back, through QEMU's QMP
socket (the boot case net-link). Our own code.
  link.py SOCKET LOG [LIMIT]   waits for "cable out, please", "cable in,
                               please", "cable bounce, please" and "cable wild, please" in LOG.
A bounce is out and in with the machine stopped, so that it can only see
that something changed; wild is 200 times out and in, as fast as it goes
in about a second."""
import json
import os
import re
import socket
import sys
import time


def main():
    path, log = sys.argv[1], sys.argv[2]
    end = time.monotonic() + (float(sys.argv[3]) if len(sys.argv) > 3 else 60)
    print("ready", flush=True)
    s = f = None

    def command(verb, **arguments):
        f.write((json.dumps({"execute": verb, "arguments": arguments}) + "\n").encode())
        f.flush()
        while "return" not in json.loads(f.readline()):
            pass

    done = 0
    while time.monotonic() < end:
        time.sleep(0.1)
        if s is None and os.path.exists(path):
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            s.connect(path)
            f = s.makefile("rwb")
            f.readline()
            command("qmp_capabilities")
        if s is None or not os.path.exists(log):
            continue
        with open(log, "rb") as h:
            text = h.read()
        for what in re.findall(rb"cable (out|in|bounce|wild), please", text)[done:]:
            if what == b"bounce":
                command("stop")
                command("set_link", name="n0", up=False)
                command("set_link", name="n0", up=True)
                command("cont")
            elif what == b"wild":
                for _ in range(200):
                    command("set_link", name="n0", up=False)
                    command("set_link", name="n0", up=True)
                    time.sleep(0.005)
            else:
                command("set_link", name="n0", up=what == b"in")
            done += 1


if __name__ == "__main__":
    main()
