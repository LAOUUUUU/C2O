/* A pipe's ring of bytes (pipebuf.h). Our own code. */
#include "pipebuf.h"

void pipebuf_init(struct pipebuf *b, uint8_t *data, uint64_t size) {
    b->data = data;
    b->size = size;
    b->rd = b->wr = 0;
}

uint64_t pipebuf_used(const struct pipebuf *b) { return b->wr - b->rd; }
uint64_t pipebuf_space(const struct pipebuf *b) { return b->size - (b->wr - b->rd); }

uint64_t pipebuf_read_span(const struct pipebuf *b, const uint8_t **p) {
    uint64_t at = b->rd & (b->size - 1), used = pipebuf_used(b), run = b->size - at;
    *p = b->data + at;
    return used < run ? used : run;
}

void pipebuf_consume(struct pipebuf *b, uint64_t n) { b->rd += n; }

uint64_t pipebuf_write_span(const struct pipebuf *b, uint8_t **p) {
    uint64_t at = b->wr & (b->size - 1), space = pipebuf_space(b), run = b->size - at;
    *p = b->data + at;
    return space < run ? space : run;
}

void pipebuf_commit(struct pipebuf *b, uint64_t n) { b->wr += n; }
