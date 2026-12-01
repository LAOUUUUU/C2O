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
