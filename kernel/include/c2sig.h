/* C2O signature blocks: one 80-byte format for everything C2O signs
 * (support packs, the download indexes on getc2o.com). See
 * docs/decisions/005-modules-and-packs.md.
 *
 *   magic "C2OSIG\0\1" (8) | key id (8) | Ed25519 signature (64)
 *
 * The signed message is a domain string, then the object, so a signature
 * made for one kind of object never passes as another. The key id is the
 * first 8 bytes of SHA-512("C2O-KEYID-1\0" || public key); it only picks
 * which trusted key to try: the check always uses the full key. */
#ifndef C2O_C2SIG_H
#define C2O_C2SIG_H
#include <stdint.h>
#include "ed25519.h"

#define C2SIG_BLOCK 80
#define C2SIG_KEYID 8

enum c2sig_domain {
    C2SIG_PACK = 0,    /* "C2O-SIG-1 pack\0" || pack header || manifest */
    C2SIG_INDEX = 1,   /* "C2O-SIG-1 index\0" || index file bytes */
};

enum {
    C2SIG_OK = 0,
    C2SIG_EARG = -1,
    C2SIG_EBLOCK = -2,   /* not a signature block (magic) */
    C2SIG_EKEY = -3,     /* no trusted key has this key id */
    C2SIG_EBAD = -4,     /* the signature does not check out */
};

/* A trusted public key (the keyring is an array of these). */
struct c2sig_key {
    uint8_t pub[32];
};

void c2sig_key_id(const uint8_t pub[32], uint8_t id[C2SIG_KEYID]);
/* Check block over domain || pieces against the keyring. */
int c2sig_check(enum c2sig_domain domain, const struct ed25519_piece *pieces, int npieces,
                const uint8_t block[C2SIG_BLOCK], const struct c2sig_key *keys, int nkeys);
#endif
