/* Inside c2o-cmd only. Our own code. */
#ifndef C2O_CMD_INTERNAL_H
#define C2O_CMD_INTERNAL_H
#include "cmd.h"

static inline size_t c_len(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
static inline int c_same(const char *a, const char *b) {
    while (*a && *a == *b) a++, b++;
    return *a == *b;
}
/* The first character of p[0..n), n > 0: its length and value; 0: the bytes
 * so far are fine, but more are needed; -1: the first byte isn't UTF-8. */
int cmd_utf8(const uint8_t *p, size_t n, uint32_t *cp);
/* A character no terminal may get as it is. */
int cmd_hidden(uint32_t cp);
void cmd_put_n(struct cmd_out *o, const char *s, size_t n);
/* A JSON string's inside. */
void cmd_json_text(struct cmd_out *o, const char *s);
/* "c2o net ping" */
void cmd_name(struct cmd_run *r, struct cmd_out *o, const struct cmd *c);
/* Word number i of s (words with one space between): its length, 0 past the end. */
size_t cmd_word(const char *s, int i, const char **at);
int cmd_words(const char *s);
/* Does c stand below up ("net ping" below "net", everything below "")? */
int cmd_below(const struct cmd *up, const struct cmd *c);
#endif
