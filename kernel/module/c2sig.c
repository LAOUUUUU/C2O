/* C2O signature blocks (c2sig.h). Our own code: the block layout, domain
 * strings and key ids are C2O's own design (decision 005); the signature
 * is RFC 8032 Ed25519 (kernel/lib/crypto/ed25519.c). */
#include "c2sig.h"
#include "sha512.h"

#ifdef C2O_KERNEL
#include "kernel.h"
#else
#include <string.h>
#endif

static const uint8_t MAGIC[8] = { 'C', '2', 'O', 'S', 'I', 'G', 0, 1 };

/* Domain strings, each ending in a NUL so no domain is a prefix of an
 * object of another. */
static const char DOMAIN_PACK[] = "C2O-SIG-1 pack";     /* + its NUL: 15 bytes */
static const char DOMAIN_INDEX[] = "C2O-SIG-1 index";   /* 16 bytes */
static const char KEYID_PREFIX[] = "C2O-KEYID-1";       /* 12 bytes */

void c2sig_key_id(const uint8_t pub[32], uint8_t id[C2SIG_KEYID]) {
    struct sha512 h;
    uint8_t d[SHA512_DIGEST];
    sha512_init(&h);
    sha512_update(&h, KEYID_PREFIX, sizeof KEYID_PREFIX);
    sha512_update(&h, pub, 32);
    sha512_final(&h, d);
    memcpy(id, d, C2SIG_KEYID);
}

#define MAX_PIECES 8

int c2sig_check(enum c2sig_domain domain, const struct ed25519_piece *pieces, int npieces,
                const uint8_t block[C2SIG_BLOCK], const struct c2sig_key *keys, int nkeys) {
    if (!block || nkeys < 0 || (nkeys && !keys) || npieces < 0 || npieces > MAX_PIECES - 1 ||
        (npieces && !pieces))
        return C2SIG_EARG;
    struct ed25519_piece all[MAX_PIECES];
    if (domain == C2SIG_PACK) all[0] = (struct ed25519_piece){ DOMAIN_PACK, sizeof DOMAIN_PACK };
    else if (domain == C2SIG_INDEX) all[0] = (struct ed25519_piece){ DOMAIN_INDEX, sizeof DOMAIN_INDEX };
    else return C2SIG_EARG;
    for (int i = 0; i < npieces; i++) all[i + 1] = pieces[i];

    if (memcmp(block, MAGIC, sizeof MAGIC) != 0) return C2SIG_EBLOCK;
    int tried = 0;
    for (int k = 0; k < nkeys; k++) {
        uint8_t id[C2SIG_KEYID];
        c2sig_key_id(keys[k].pub, id);
        if (memcmp(id, block + 8, C2SIG_KEYID) != 0) continue;
        tried = 1;
        int r = ed25519_verify_pieces(block + 16, keys[k].pub, all, npieces + 1);
        if (r == ED25519_OK) return C2SIG_OK;
        if (r == ED25519_EARG) return C2SIG_EARG;
    }
    return tried ? C2SIG_EBAD : C2SIG_EKEY;
}
