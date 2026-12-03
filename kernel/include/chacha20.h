/* ChaCha20 block function (RFC 8439 section 2.3), for the kernel's random
 * number generator (K10). Our own code. */
#ifndef C2O_CHACHA20_H
#define C2O_CHACHA20_H
#include <stdint.h>

/* One 64-byte keystream block for a 32-byte key, a 32-bit block counter
 * and a 12-byte nonce (both as RFC 8439 lays them out, little-endian). */
void chacha20_block(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12], uint8_t out[64]);
#endif
