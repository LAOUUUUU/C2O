/* A small zlib compressor (RFC 1950 wrapper around one RFC 1951 deflate
 * block, fixed or dynamic Huffman, whichever is shorter). Our own code,
 * written from the RFCs. For the panic QR code: no heap, no locks, static
 * scratch (one caller at a time), deterministic output. Any zlib inflater
 * (a browser's DecompressionStream("deflate"), Python's zlib) reads it. */
#ifndef C2O_DEFLATE_H
#define C2O_DEFLATE_H
#include <stddef.h>
#include <stdint.h>

#define DEFLATE_MAX_IN 20480    /* largest input; the window covers all of it */

/* Compress in[0..n) into out[0..cap). Returns the stream's length, or -1
 * if n > DEFLATE_MAX_IN or the stream would not fit in cap. */
long zlib_compress(const uint8_t *in, size_t n, uint8_t *out, size_t cap);

uint32_t adler32(const uint8_t *p, size_t n);
#endif
