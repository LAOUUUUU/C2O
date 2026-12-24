/* c2o-auth: what its files share. */
#ifndef C2O_AUTH_INTERNAL_H
#define C2O_AUTH_INTERNAL_H
#include "auth.h"

/* The only two functions that come from outside. */
void *memcpy(void *restrict, const void *restrict, size_t);
void *memset(void *, int, size_t);

/* Hides a value's history from the compiler, so that it can't turn
 * arithmetic on a secret back into a branch. */
static inline uint32_t auth_i_opaque(uint32_t v) {
    __asm__("" : "+r"(v));
    return v;
}

/* ---- writing text ---- */
struct auth_out { char *p; size_t cap, n; };   /* n > cap: it didn't fit */
void auth_i_putc(struct auth_out *o, char c);
void auth_i_puts(struct auth_out *o, const char *s);
void auth_i_putn(struct auth_out *o, const char *s, size_t n);
void auth_i_dec(struct auth_out *o, uint64_t v);
void auth_i_hex(struct auth_out *o, const uint8_t *b, size_t n);
/* Printable ASCII stays; space, '%' and every other byte become %XX. */
void auth_i_escape(struct auth_out *o, const void *data, size_t n);

/* ---- reading text: each takes the exact text of one value ---- */
int auth_i_undec(const char *s, size_t n, uint64_t max, uint64_t *v);
int auth_i_unhex(const char *s, size_t n, uint8_t *b, size_t nb);
int auth_i_unescape(const char *s, size_t n, void *buf, size_t cap, size_t *len);

struct auth_in { const char *p, *end; };
struct auth_span { const char *p; size_t n; };
/* The fixed text s comes next: steps over it, else 0. */
int auth_i_skip(struct auth_in *in, const char *s);
/* Everything up to the stop character or the end; the stop stays. */
struct auth_span auth_i_until(struct auth_in *in, char stop);
/* The next line without its newline. 0: nothing is left. *whole: 0 when the
 * newline is missing. */
int auth_i_line(struct auth_in *in, struct auth_span *line, int *whole);

size_t auth_i_strlen(const char *s);
int auth_i_same(const char *a, size_t na, const char *b, size_t nb);
/* Strict UTF-8: the length of the character at s, or 0. */
size_t auth_i_utf8(const char *s, size_t n, uint32_t *cp);

/* ---- Argon2 in steps ---- */
/* Segments of one slice can be filled in any order (later: by threads).
 * The other two types exist for RFC 9106's test vectors. */
enum { AUTH_I_ARGON2D, AUTH_I_ARGON2I, AUTH_I_ARGON2ID };
struct auth_i_argon2 {
    struct auth_block *b;
    uint32_t p, t, type, blocks, lane_len, seg_len, outlen;
    uint8_t h0[64 + 8];
};
int auth_i_argon2_start(struct auth_i_argon2 *a, uint32_t type, const struct auth_argon2 *in,
                        struct auth_block *mem, size_t nblocks, uint32_t outlen);
void auth_i_argon2_segment(const struct auth_i_argon2 *a, uint32_t pass, uint32_t slice, uint32_t lane);
void auth_i_argon2_finish(struct auth_i_argon2 *a, void *out);
#endif
