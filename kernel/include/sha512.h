/* SHA-512 (FIPS 180-4). Used by Ed25519 signature checks and to hash pack
 * payloads. Pure code: no allocation, any length up to 2^64 - 1 bytes. */
#ifndef C2O_SHA512_H
#define C2O_SHA512_H
#include <stddef.h>
#include <stdint.h>

#define SHA512_DIGEST 64
#define SHA512_BLOCK 128

struct sha512 {
    uint64_t h[8];
    uint64_t len;              /* bytes hashed so far */
    uint8_t buf[SHA512_BLOCK];
    unsigned fill;             /* bytes waiting in buf */
};

void sha512_init(struct sha512 *c);
void sha512_update(struct sha512 *c, const void *data, size_t n);
void sha512_final(struct sha512 *c, uint8_t out[SHA512_DIGEST]);
void sha512(const void *data, size_t n, uint8_t out[SHA512_DIGEST]);
#endif
