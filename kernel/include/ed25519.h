/* Ed25519 signature checks (RFC 8032, verify only). Strict policy, see
 * docs/decisions/006: S < L, A and R canonical and not of small order, the
 * cofactored group equation. Every input is public, so the code is not
 * constant-time. */
#ifndef C2O_ED25519_H
#define C2O_ED25519_H
#include <stddef.h>
#include <stdint.h>

enum {
    ED25519_OK = 0,
    ED25519_EARG = -1,      /* a null pointer */
    ED25519_ESCALAR = -2,   /* S >= L */
    ED25519_EPOINT = -3,    /* A or R not a canonical point encoding */
    ED25519_ESMALL = -4,    /* A or R of small order */
    ED25519_EBAD = -5,      /* the equation does not hold: wrong key or message */
};

/* A message given in pieces (signed as their concatenation). */
struct ed25519_piece {
    const void *data;
    size_t len;
};

int ed25519_verify(const uint8_t sig[64], const void *msg, size_t len, const uint8_t pub[32]);
int ed25519_verify_pieces(const uint8_t sig[64], const uint8_t pub[32],
                          const struct ed25519_piece *pieces, int npieces);
#endif
