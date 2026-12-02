/* A pipe's ring of bytes (K9), plain data with no locks (host-tested:
 * tests/host/test_pipebuf.c). rd and wr count every byte ever taken and
 * put, so used = wr - rd and no byte is ever ambiguous. Data moves in
 * contiguous spans, so the pipe code can copy them straight to or from an
 * I/O buffer. */
#ifndef C2O_PIPEBUF_H
#define C2O_PIPEBUF_H
#include <stddef.h>
#include <stdint.h>

struct pipebuf {
    uint8_t *data;
    uint64_t size;               /* a power of two */
    uint64_t rd, wr;
};

void pipebuf_init(struct pipebuf *b, uint8_t *data, uint64_t size);
uint64_t pipebuf_used(const struct pipebuf *b);
uint64_t pipebuf_space(const struct pipebuf *b);
/* The longest run of readable bytes (*p, returned length; 0 if empty),
 * and taking n of them (n <= that length). */
uint64_t pipebuf_read_span(const struct pipebuf *b, const uint8_t **p);
void pipebuf_consume(struct pipebuf *b, uint64_t n);
/* The longest run of free space, and filling n of it. */
uint64_t pipebuf_write_span(const struct pipebuf *b, uint8_t **p);
void pipebuf_commit(struct pipebuf *b, uint64_t n);
#endif
