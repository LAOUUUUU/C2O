/* Host tests for Ed25519 signature checks (kernel/lib/crypto/ed25519.c):
 * the RFC 8032 section 7.1 vectors (checked against OpenSSL on the box),
 * every single-bit change refused, the strict rules of our policy (S < L,
 * canonical and not-small-order A and R, cofactored equation), signatures
 * made by OpenSSL, and edge cases made by tools/mkpack.py's own Python
 * Ed25519 (ed25519_vectors.h). Our own code. */
#include "check.h"
#include <stdint.h>
#include <stdlib.h>
#include "ed25519.h"
#include "ed25519_vectors.h"
#include "sha512.h"

static void unhex(const char *h, uint8_t *out, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned v;
        sscanf(h + 2 * i, "%2x", &v);
        out[i] = (uint8_t)v;
    }
}

struct rfcvec { const char *pk, *msg, *sig; };
/* RFC 8032 7.1: TEST 1, 2, 3, SHA(abc). */
static const struct rfcvec rfc[] = {
    { "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", "",
      "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
      "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b" },
    { "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c", "72",
      "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da"
      "085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00" },
    { "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025", "af82",
      "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac"
      "18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a" },
    { "ec172b93ad5e563bf4932c70e1245034c35467ef2efd4d64ebf819683467e2bf",
      "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
      "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f",
      "dc2a4459e7369633a52b1bf277839a00201009a3efbf3ecb69bea2186c26b589"
      "09351fc9ac90b3ecfdfbc7c66431e0303dca179c138ac17ad9bef1177331a704" },
};

/* L = 2^252 + 27742317777372353535851937790883648493, little-endian. */
static const uint8_t L[32] = {
    0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x10,
};

/* s += L (s < L, so no carry out of 256 bits). */
static void add_l(uint8_t *s) {
    unsigned c = 0;
    for (int i = 0; i < 32; i++) {
        c += s[i] + L[i];
        s[i] = (uint8_t)c;
        c >>= 8;
    }
}

static void rfc_vectors(void) {
    for (size_t v = 0; v < sizeof rfc / sizeof rfc[0]; v++) {
        uint8_t pk[32], sig[64], msg[65] = { 0 };   /* one spare byte for the "longer" check */
        size_t n = strlen(rfc[v].msg) / 2;
        unhex(rfc[v].pk, pk, 32);
        unhex(rfc[v].sig, sig, 64);
        unhex(rfc[v].msg, msg, n);
        CHECK(ed25519_verify(sig, msg, n, pk) == ED25519_OK);

        /* Every single-bit change of signature, key or message fails. */
        for (int bit = 0; bit < 512; bit++) {
            sig[bit / 8] ^= (uint8_t)(1u << (bit % 8));
            CHECK(ed25519_verify(sig, msg, n, pk) != ED25519_OK);
            sig[bit / 8] ^= (uint8_t)(1u << (bit % 8));
        }
        for (int bit = 0; bit < 256; bit++) {
            pk[bit / 8] ^= (uint8_t)(1u << (bit % 8));
            CHECK(ed25519_verify(sig, msg, n, pk) != ED25519_OK);
            pk[bit / 8] ^= (uint8_t)(1u << (bit % 8));
        }
        for (size_t bit = 0; bit < 8 * n; bit++) {
            msg[bit / 8] ^= (uint8_t)(1u << (bit % 8));
            CHECK(ed25519_verify(sig, msg, n, pk) != ED25519_OK);
            msg[bit / 8] ^= (uint8_t)(1u << (bit % 8));
        }
        /* A longer or shorter message fails. */
        CHECK(ed25519_verify(sig, msg, n + 1, pk) != ED25519_OK);
        if (n) CHECK(ed25519_verify(sig, msg, n - 1, pk) != ED25519_OK);

        /* S + L satisfies the group equation but is refused (S >= L). */
        uint8_t big[64];
        memcpy(big, sig, 64);
        add_l(big + 32);
        CHECK(ed25519_verify(big, msg, n, pk) == ED25519_ESCALAR);

        /* The same message in pieces verifies the same way. */
        struct ed25519_piece pc[3] = { { msg, n / 2 }, { 0, 0 }, { msg + n / 2, n - n / 2 } };
        CHECK(ed25519_verify_pieces(sig, pk, pc, 3) == ED25519_OK);
        pc[1].len = 1, pc[1].data = msg;
        CHECK(ed25519_verify_pieces(sig, pk, pc, 3) != ED25519_OK);
    }
}

/* Encodings refused as keys whatever the signature. */
static void bad_keys(void) {
    uint8_t pk[32], sig[64], msg[2] = { 0xaf, 0x82 };
    unhex(rfc[2].sig, sig, 64);

    memset(pk, 0, 32); pk[0] = 1;                       /* identity (0, 1): small order */
    CHECK(ed25519_verify(sig, msg, 2, pk) == ED25519_ESMALL);
    pk[31] = 0x80;                                      /* x = 0 with the sign bit set */
    CHECK(ed25519_verify(sig, msg, 2, pk) == ED25519_EPOINT);
    memset(pk, 0xff, 32); pk[0] = 0xec; pk[31] = 0x7f;  /* (0, -1): order 2 */
    CHECK(ed25519_verify(sig, msg, 2, pk) == ED25519_ESMALL);
    pk[31] = 0xff;                                      /* again with the sign bit */
    CHECK(ed25519_verify(sig, msg, 2, pk) == ED25519_EPOINT);
    memset(pk, 0xff, 32); pk[0] = 0xed; pk[31] = 0x7f;  /* y = p: not canonical */
    CHECK(ed25519_verify(sig, msg, 2, pk) == ED25519_EPOINT);
    pk[0] = 0xee;                                       /* y = p + 1 (would be the identity) */
    CHECK(ed25519_verify(sig, msg, 2, pk) == ED25519_EPOINT);
    memset(pk, 0xff, 32); pk[31] = 0x7f;                /* y = 2^255 - 1 */
    CHECK(ed25519_verify(sig, msg, 2, pk) == ED25519_EPOINT);
    memset(pk, 0, 32); pk[0] = 2;                       /* y = 2: no x on the curve */
    CHECK(ed25519_verify(sig, msg, 2, pk) == ED25519_EPOINT);
    CHECK(ed25519_verify(0, msg, 2, pk) == ED25519_EARG);
    CHECK(ed25519_verify(sig, 0, 2, pk) == ED25519_EARG);
    CHECK(ed25519_verify(sig, 0, 0, pk) != ED25519_EARG);   /* empty message, no pointer */
}

/* Generated cases: OpenSSL signatures and our Python edge cases. */
static void generated(void) {
    int ok = 0, bad = 0;
    for (size_t v = 0; v < sizeof ed_vectors / sizeof ed_vectors[0]; v++) {
        uint8_t pk[32], sig[64];
        size_t n = strlen(ed_vectors[v].msg) / 2;
        uint8_t *msg = malloc(n ? n : 1);
        unhex(ed_vectors[v].pk, pk, 32);
        unhex(ed_vectors[v].sig, sig, 64);
        unhex(ed_vectors[v].msg, msg, n);
        int r = ed25519_verify(sig, msg, n, pk);
        if (r != ed_vectors[v].want)
            fprintf(stderr, "vector %zu (%s): got %d, want %d\n", v, ed_vectors[v].what, r, ed_vectors[v].want);
        CHECK(r == ed_vectors[v].want);
        if (r == ED25519_OK) ok++; else bad++;
        free(msg);
    }
    printf("generated vectors: %d good, %d refused\n", ok, bad);
}

int main(void) {
    rfc_vectors();
    bad_keys();
    generated();
    CHECK_DONE("test_ed25519");
}
