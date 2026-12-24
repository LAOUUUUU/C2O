/* SipHash-2-4, a keyed pseudorandom function for short inputs, written from
 * Aumasson and Bernstein, "SipHash: a fast short-input PRF" (2012), section 2;
 * checked against the vector of its appendix A. Our own code. */
#include "internal.h"

static uint64_t le64(const uint8_t *p, size_t n)        /* n <= 8 bytes, low first */
{
    uint64_t v = 0;
    for (size_t i = 0; i < n; i++)
        v |= (uint64_t)p[i] << (8 * i);
    return v;
}

static uint64_t rotl(uint64_t x, unsigned b) { return x << b | x >> (64 - b); }

static void rounds(uint64_t v[4], int n)
{
    while (n--) {
        v[0] += v[1];               v[2] += v[3];
        v[1] = rotl(v[1], 13);      v[3] = rotl(v[3], 16);
        v[1] ^= v[0];               v[3] ^= v[2];
        v[0] = rotl(v[0], 32);
        v[2] += v[1];               v[0] += v[3];
        v[1] = rotl(v[1], 17);      v[3] = rotl(v[3], 21);
        v[1] ^= v[2];               v[3] ^= v[0];
        v[2] = rotl(v[2], 32);
    }
}

uint64_t net_siphash(const uint8_t key[16], const void *p, size_t n)
{
    const uint8_t *m = p;
    uint64_t k0 = le64(key, 8), k1 = le64(key + 8, 8);
    uint64_t v[4] = { k0 ^ 0x736f6d6570736575u, k1 ^ 0x646f72616e646f6du,
                      k0 ^ 0x6c7967656e657261u, k1 ^ 0x7465646279746573u };
    size_t left = n;
    for (;;) {
        /* The last word holds the bytes left over and the length modulo 256. */
        int last = left < 8;
        uint64_t w = last ? le64(m, left) | (uint64_t)(n & 0xff) << 56 : le64(m, 8);
        v[3] ^= w;
        rounds(v, 2);
        v[0] ^= w;
        if (last)
            break;
        m += 8;
        left -= 8;
    }
    v[2] ^= 0xff;
    rounds(v, 4);
    return v[0] ^ v[1] ^ v[2] ^ v[3];
}
