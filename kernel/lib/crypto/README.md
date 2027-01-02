# kernel/lib/crypto/

Our own cryptography: SHA-512 and the Ed25519 signature check (K7), and
the ChaCha20 block function behind the random number generator (K10). The
signature check is verify only: it holds no secret, so it is plain code, not
constant-time. Written from the specs (FIPS 180-4, RFC 8032, RFC 8439), no
library code. Linked into the kernel by the root Makefile.

## Files
| File | What |
|---|---|
| [sha512.c](sha512.c) | SHA-512 (`sha512.h`): `sha512_init/update/final` and one-shot `sha512`. Constants derived from the primes with exact integer roots. |
| [ed25519.c](ed25519.c) | Ed25519 signature check (`ed25519.h`): field arithmetic in five 51-bit limbs, extended coordinates, point decoding (RFC 8032 5.1.3), strict policy (S < L, canonical and not-small-order A and R, cofactored equation); `ed25519_verify` and `ed25519_verify_pieces`. Constants (d, sqrt(-1), the base point) are computed from their definitions. |
| [chacha20.c](chacha20.c) | K10: the ChaCha20 block function (`chacha20.h`, RFC 8439 section 2.3) for the kernel's random number generator. Tested with the RFC's vectors. |
