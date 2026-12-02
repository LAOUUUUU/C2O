#!/usr/bin/env python3
"""Ask a QEMU VNC server (a Unix socket) for a new desktop size, the way a
client window being resized would: RFB 3.8 with no security (RFC 6143),
SetEncodings with the ExtendedDesktopSize pseudo-encoding (-308), one
framebuffer update request, then SetDesktopSize (message 251) once the
server has announced the extension. QEMU passes the size to the display
device as a UI-size change, which virtio-gpu reports to the guest as a
display event.

Usage: vnc_resize.py SOCKET WIDTH HEIGHT. Our own code; standard library.
"""
import socket
import struct
import sys
import time

EXT_DESKTOP = -308


def recv_exact(s, n):
    b = b""
    while len(b) < n:
        part = s.recv(n - len(b))
        if not part:
            raise RuntimeError("VNC server closed the connection")
        b += part
    return b


def main(path, w, h):
    s = socket.socket(socket.AF_UNIX)
    s.settimeout(10)
    s.connect(path)
    if not recv_exact(s, 12).startswith(b"RFB 003."):
        raise RuntimeError("not an RFB server")
    s.sendall(b"RFB 003.008\n")
    n = recv_exact(s, 1)[0]
    if n == 0:
        raise RuntimeError("server refused: %r" % recv_exact(s, struct.unpack(">I", recv_exact(s, 4))[0]))
    types = recv_exact(s, n)
    if 1 not in types:
        raise RuntimeError("server wants authentication: %r" % list(types))
    s.sendall(b"\x01")
    if struct.unpack(">I", recv_exact(s, 4))[0] != 0:
        raise RuntimeError("security handshake failed")
    s.sendall(b"\x01")                                    # ClientInit: shared
    fw, fh = struct.unpack(">HH", recv_exact(s, 4))
    fmt = recv_exact(s, 16)
    bpp = fmt[0] // 8
    recv_exact(s, struct.unpack(">I", recv_exact(s, 4))[0])  # name
    s.sendall(struct.pack(">BBHii", 2, 0, 2, 0, EXT_DESKTOP))       # raw + ExtendedDesktopSize
    s.sendall(struct.pack(">BBHHHH", 3, 0, 0, 0, fw, fh))
    screen_id = 0
    announced = False
    deadline = time.time() + 10
    while not announced and time.time() < deadline:
        mtype = recv_exact(s, 1)[0]
        if mtype != 0:                                    # only updates expected here
            raise RuntimeError("unexpected server message %d" % mtype)
        recv_exact(s, 1)
        for _ in range(struct.unpack(">H", recv_exact(s, 2))[0]):
            x, y, rw, rh, enc = struct.unpack(">HHHHi", recv_exact(s, 12))
            if enc == 0:
                recv_exact(s, rw * rh * bpp)
            elif enc == EXT_DESKTOP:
                count = recv_exact(s, 4)[0]
                for i in range(count):
                    sid, _, _, _, _, _ = struct.unpack(">IHHHHI", recv_exact(s, 16))
                    if i == 0:
                        screen_id = sid
                announced = True
            elif enc == -223:                             # DesktopSize
                pass
            else:
                raise RuntimeError("unexpected encoding %d" % enc)
    if not announced:
        raise RuntimeError("server never announced ExtendedDesktopSize")
    s.sendall(struct.pack(">BBHHBB", 251, 0, w, h, 1, 0) + struct.pack(">IHHHHI", screen_id, 0, 0, w, h, 0))
    time.sleep(0.3)
    s.close()


if __name__ == "__main__":
    main(sys.argv[1], int(sys.argv[2]), int(sys.argv[3]))
