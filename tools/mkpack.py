#!/usr/bin/env python3
"""mkpack: make and sign C2O support packs (.c2pack). Our own code.

Ed25519 here is written from RFC 8032 (sections 5.1.1-5.1.7), with Python's
big integers. It is NOT constant-time: use it on your own machine. For the
release key, `sign` can hand the signing to `openssl pkeyutl` instead
(--openssl).
"""
import hashlib

# ---- Ed25519 (RFC 8032 section 5.1) ----
P = 2**255 - 19
L = 2**252 + 27742317777372353535851937790883648493
D = -121665 * pow(121666, P - 2, P) % P
SQRT_M1 = pow(2, (P - 1) // 4, P)
IDENT = (0, 1, 1, 0)


def _inv(x):
    return pow(x, P - 2, P)


def pt_add(a, b):
    """Extended coordinates (X, Y, Z, T), RFC 8032 5.1.4."""
    x1, y1, z1, t1 = a
    x2, y2, z2, t2 = b
    A = (y1 - x1) * (y2 - x2) % P
    B = (y1 + x1) * (y2 + x2) % P
    C = t1 * 2 * D * t2 % P
    Dd = z1 * 2 * z2 % P
    E, F, G, H = B - A, Dd - C, Dd + C, B + A
    return (E * F % P, G * H % P, F * G % P, E * H % P)


def pt_mul(s, pt):
    q = IDENT
    while s > 0:
        if s & 1:
            q = pt_add(q, pt)
        pt = pt_add(pt, pt)
        s >>= 1
    return q


def pt_neg(pt):
    x, y, z, t = pt
    return (-x % P, y, z, -t % P)


def pt_equal(a, b):
    return (a[0] * b[2] - b[0] * a[2]) % P == 0 and (a[1] * b[2] - b[1] * a[2]) % P == 0


def recover_x(y, sign):
    """x from y and its sign bit (5.1.3), or None."""
    if y >= P:
        return None
    u, v = (y * y - 1) % P, (D * y * y + 1) % P
    x = u * pow(v, 3, P) * pow(u * pow(v, 7, P), (P - 5) // 8, P) % P
    if (v * x * x - u) % P != 0:
        if (v * x * x + u) % P != 0:
            return None
        x = x * SQRT_M1 % P
    if x == 0 and sign:
        return None
    if x & 1 != sign:
        x = P - x
    return x


def encode(pt):
    x, y, z, _ = pt
    zi = _inv(z)
    x, y = x * zi % P, y * zi % P
    return (y | (x & 1) << 255).to_bytes(32, "little")


def decode(b):
    if len(b) != 32:
        return None
    v = int.from_bytes(b, "little")
    y, sign = v & ((1 << 255) - 1), v >> 255
    x = recover_x(y, sign)
    if x is None:
        return None
    return (x, y, 1, x * y % P)


BASE = decode((4 * _inv(5) % P).to_bytes(32, "little"))


def _h(*parts):
    return int.from_bytes(hashlib.sha512(b"".join(parts)).digest(), "little")


def secret_expand(seed):
    if len(seed) != 32:
        raise ValueError("an Ed25519 secret key is 32 bytes")
    h = hashlib.sha512(seed).digest()
    a = int.from_bytes(h[:32], "little")
    a &= (1 << 254) - 8
    a |= 1 << 254
    return a, h[32:]


def public_key(seed):
    return encode(pt_mul(secret_expand(seed)[0], BASE))


def sign(seed, msg):
    a, prefix = secret_expand(seed)
    A = encode(pt_mul(a, BASE))
    r = _h(prefix, msg) % L
    R = encode(pt_mul(r, BASE))
    s = (r + _h(R, A, msg) * a) % L
    return R + s.to_bytes(32, "little")


def verify(pub, msg, sig):
    """Plain RFC 8032 check (cofactored), for mkpack's own round trip."""
    if len(sig) != 64:
        return False
    A, R = decode(pub), decode(sig[:32])
    s = int.from_bytes(sig[32:], "little")
    if A is None or R is None or s >= L:
        return False
    k = _h(sig[:32], pub, msg) % L
    lhs = pt_mul(8 * s, BASE)
    rhs = pt_add(pt_mul(8, R), pt_mul(8 * k, A))
    return pt_equal(lhs, rhs)


# ---- signature blocks (docs/decisions/006) ----
SIG_MAGIC = b"C2OSIG\0\1"
SIG_BLOCK = 80
DOMAIN_PACK = b"C2O-SIG-1 pack\0"
DOMAIN_INDEX = b"C2O-SIG-1 index\0"


def key_id(pub):
    return hashlib.sha512(b"C2O-KEYID-1\0" + pub).digest()[:8]


def sig_block(seed, domain, body, use_openssl=False):
    msg = domain + body
    sig = _openssl_sign(seed, msg) if use_openssl else sign(seed, msg)
    return SIG_MAGIC + key_id(public_key(seed)) + sig


def _openssl_sign(seed, msg):
    import os, subprocess, tempfile
    with tempfile.TemporaryDirectory() as tmp:   # created 0700
        key, m = os.path.join(tmp, "k.der"), os.path.join(tmp, "m.bin")
        fd = os.open(key, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(fd, "wb") as f:
            f.write(bytes.fromhex("302e020100300506032b657004220420") + seed)
        with open(m, "wb") as f:
            f.write(msg)
        sig = subprocess.run(["openssl", "pkeyutl", "-sign", "-keyform", "DER", "-inkey", key, "-rawin", "-in", m],
                             check=True, capture_output=True).stdout
    if len(sig) != 64 or not verify(public_key(seed), msg, sig):
        raise SystemExit("openssl produced a bad signature")
    return sig


# ---- the .c2pack container (format 1, little-endian) ----
PACK_MAGIC = b"C2OPACK\0"
HEADER_SIZE = 64
MANIFEST_FIXED = 72
DEP_SIZE = 48
FILE_SIZE = 216
ALIGN = 16
KIND = {"module": 1, "library": 2, "file": 3}
ARCH_ARM64 = 1


def _pad(b, n, nul=True):
    """A NUL-padded text field. The C checker needs room for the NUL, so a
    text may be at most n - 1 bytes (nul=False is for tests' raw fields)."""
    if len(b) > n - (1 if nul else 0):
        raise SystemExit("too long: %r (max %d bytes)" % (b, n - (1 if nul else 0)))
    return b + b"\0" * (n - len(b))


def _u(v, n):
    return int(v).to_bytes(n, "little")


def build_pack(seed, name, version, serial, files, deps=(), module_api=0, arch=ARCH_ARM64,
               raw=None, use_openssl=False):
    """files: list of (kind, path, data, mode). Returns the pack bytes.
    raw (tests only) may override fields to make deliberately broken packs:
    keys 'files' (list of (kind, path, offset, size, digest, mode)), 'reserved',
    'manifest_extra', 'header' (callable on the header bytes), 'nfiles', 'ndeps',
    'dep_reserved'."""
    raw = raw or {}
    payload = b""
    entries = []
    for kind, path, data, mode in files:
        off = len(payload)
        entries.append((KIND[kind] if isinstance(kind, str) else kind, path, off, len(data),
                        hashlib.sha512(data).digest(), mode))
        payload += data + b"\0" * (-len(data) % ALIGN)
    raw_paths = "files" in raw
    entries = raw.get("files", entries)
    m = _pad(name.encode(), 32) + _pad(version.encode(), 16) + _u(serial, 8) + _u(arch, 2)
    m += _u(raw.get("nfiles", len(entries)), 2) + _u(raw.get("ndeps", len(deps)), 2) + _u(0, 2)
    m += _u(module_api, 4) + _u(raw.get("reserved", 0), 4)
    for dname, dserial in deps:
        m += _pad(dname.encode(), 32) + _u(dserial, 8) + _u(raw.get("dep_reserved", 0), 8)
    for kind, path, off, size, digest, mode in entries:
        m += _u(kind, 2) + _u(mode, 2) + _u(0, 4) + _u(off, 8) + _u(size, 8) + digest
        m += _pad(path.encode(), 128, nul=not raw_paths)
    m += raw.get("manifest_extra", b"")
    payload_off = HEADER_SIZE + len(m) + (-len(m) % ALIGN)
    total = payload_off + len(payload) + SIG_BLOCK
    h = PACK_MAGIC + _u(1, 2) + _u(HEADER_SIZE, 2) + _u(len(m), 4) + _u(payload_off, 8)
    h += _u(len(payload), 8) + _u(total, 8) + _u(0, 4) + b"\0" * 20
    if "header" in raw:
        h = raw["header"](h)
    assert len(h) == HEADER_SIZE
    body = h + m + b"\0" * (payload_off - HEADER_SIZE - len(m)) + payload
    return body + sig_block(seed, DOMAIN_PACK, h + m, use_openssl)


def read_key(path):
    import os, stat
    st = os.stat(path)
    if st.st_mode & 0o077:
        raise SystemExit("%s can be read by others (mode %o): chmod 600 it" % (path, stat.S_IMODE(st.st_mode)))
    with open(path) as f:
        seed = bytes.fromhex(f.read().strip())
    if len(seed) != 32:
        raise SystemExit("%s does not hold a 32-byte Ed25519 secret key in hex" % path)
    return seed


def keygen(path):
    import os
    seed = os.urandom(32)
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)   # never overwrite a key
    with os.fdopen(fd, "w") as f:
        f.write(seed.hex() + "\n")
    return seed


def parse_pack(data):
    """Python-side reading of a pack (for `mkpack.py show`); the kernel's C
    checker is the authority."""
    if len(data) < HEADER_SIZE + SIG_BLOCK or data[:8] != PACK_MAGIC:
        raise SystemExit("not a .c2pack")
    msize = int.from_bytes(data[12:16], "little")
    m = data[HEADER_SIZE:HEADER_SIZE + msize]
    info = {
        "name": m[:32].rstrip(b"\0").decode(), "version": m[32:48].rstrip(b"\0").decode(),
        "serial": int.from_bytes(m[48:56], "little"), "module_api": int.from_bytes(m[64:68], "little"),
        "deps": [], "files": [],
    }
    nfiles, ndeps = int.from_bytes(m[58:60], "little"), int.from_bytes(m[60:62], "little")
    o = MANIFEST_FIXED
    for _ in range(ndeps):
        info["deps"].append((m[o:o + 32].rstrip(b"\0").decode(), int.from_bytes(m[o + 32:o + 40], "little")))
        o += DEP_SIZE
    for _ in range(nfiles):
        e = m[o:o + FILE_SIZE]
        info["files"].append({"kind": int.from_bytes(e[0:2], "little"), "mode": int.from_bytes(e[2:4], "little"),
                              "size": int.from_bytes(e[16:24], "little"), "path": e[88:].rstrip(b"\0").decode()})
        o += FILE_SIZE
    o = MANIFEST_FIXED + DEP_SIZE * ndeps
    poff = int.from_bytes(data[16:24], "little")
    info["payload"] = "good"
    for i in range(nfiles):
        e = m[o + FILE_SIZE * i:o + FILE_SIZE * (i + 1)]
        off, size = int.from_bytes(e[8:16], "little"), int.from_bytes(e[16:24], "little")
        if poff + off + size > len(data) - SIG_BLOCK or hashlib.sha512(data[poff + off:poff + off + size]).digest() != e[24:88]:
            info["payload"] = "BAD (file %d does not match its hash)" % i
    blk = data[-SIG_BLOCK:]
    info["key_id"] = blk[8:16].hex()
    info["signed"] = (data[:HEADER_SIZE], m, blk)
    return info


def main(argv=None):
    import argparse, os, sys
    ap = argparse.ArgumentParser(prog="mkpack.py", description="Make and sign C2O .c2pack support packs.")
    sub = ap.add_subparsers(dest="cmd", required=True)
    k = sub.add_parser("keygen", help="make a new signing key (a file only you can read)")
    k.add_argument("key")
    pk = sub.add_parser("pubkey", help="print a key's public half and key id")
    pk.add_argument("key")
    pk.add_argument("--c", action="store_true", help="as a C keyring entry")
    b = sub.add_parser("build", help="build and sign a pack")
    b.add_argument("--key", required=True)
    b.add_argument("--name", required=True)
    b.add_argument("--version", required=True)
    b.add_argument("--serial", required=True, type=int, help="must go up with every release of this pack")
    b.add_argument("--module", help="the kernel module (.o, ELF relocatable)")
    b.add_argument("--api", type=int, default=0, help="module API version the module needs")
    b.add_argument("--lib", action="append", default=[], metavar="SRC:PATH")
    b.add_argument("--file", action="append", default=[], metavar="SRC:PATH")
    b.add_argument("--exec", action="append", default=[], metavar="SRC:PATH", help="a file installed executable")
    b.add_argument("--dep", action="append", default=[], metavar="NAME:SERIAL")
    b.add_argument("--openssl", action="store_true", help="sign with `openssl pkeyutl`")
    b.add_argument("-o", "--out", required=True)
    s = sub.add_parser("show", help="print a pack's manifest and check its signature")
    s.add_argument("pack")
    s.add_argument("--pub", action="append", default=[], help="trusted public key (hex)")
    si = sub.add_parser("sign-index", help="write INDEX.sig for a download index")
    si.add_argument("--key", required=True)
    si.add_argument("--openssl", action="store_true")
    si.add_argument("index")
    a = ap.parse_args(argv)

    if a.cmd == "keygen":
        seed = keygen(a.key)
        print("public key %s, key id %s" % (public_key(seed).hex(), key_id(public_key(seed)).hex()))
    elif a.cmd == "pubkey":
        pub = public_key(read_key(a.key))
        if a.c:
            print("{ { %s } },   /* key id %s */" % (", ".join("0x%02x" % x for x in pub), key_id(pub).hex()))
        else:
            print("public key %s, key id %s" % (pub.hex(), key_id(pub).hex()))
    elif a.cmd == "build":
        seed = read_key(a.key)
        files = []
        if a.module:
            files.append(("module", "module.o", open(a.module, "rb").read(), 0o644))
        for kind, specs, mode in (("library", a.lib, 0o644), ("file", a.file, 0o644), ("file", a.exec, 0o755)):
            for spec in specs:
                src, _, path = spec.rpartition(":")
                if not path:
                    raise SystemExit("--%s wants SRC:PATH" % kind)
                files.append((kind, path, open(src, "rb").read(), mode))
        deps = []
        for d in a.dep:
            n, _, ser = d.partition(":")
            deps.append((n, int(ser or 0)))
        if a.module and not a.api:
            raise SystemExit("a pack with a module needs --api")
        data = build_pack(seed, a.name, a.version, a.serial, files, deps, a.api if a.module else 0,
                          use_openssl=a.openssl)
        with open(a.out, "wb") as f:
            f.write(data)
        print("%s: %d bytes, %d files, key id %s" % (a.out, len(data), len(files), key_id(public_key(seed)).hex()))
    elif a.cmd == "show":
        data = open(a.pack, "rb").read()
        info = parse_pack(data)
        h, m, blk = info.pop("signed")
        good = [p for p in a.pub if key_id(bytes.fromhex(p)).hex() == info["key_id"]
                and verify(bytes.fromhex(p), DOMAIN_PACK + h + m, blk[16:])]
        for k_, v in info.items():
            print("%s: %s" % (k_, v))
        print("signature: %s" % ("good" if good else "NOT checked (no matching --pub)" if not a.pub else "BAD"))
        print("(the kernel's checker in kernel/module/c2pack.c is the authority on structure)")
        if (a.pub and not good) or info["payload"] != "good":
            sys.exit(1)
    elif a.cmd == "sign-index":
        seed = read_key(a.key)
        body = open(a.index, "rb").read()
        fd = os.open(a.index + ".sig", os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o644)
        with os.fdopen(fd, "wb") as f:
            f.write(sig_block(seed, DOMAIN_INDEX, body, a.openssl))
        print("%s.sig written" % a.index)


if __name__ == "__main__":
    main()
