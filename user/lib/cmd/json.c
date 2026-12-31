/* c2o-cmd's JSON writer (RFC 8259): straight to the output, no memory. Our
 * own code. */
#include "internal.h"

static void escape(struct cmd_out *o, uint32_t c) {
    static const char hex[] = "0123456789abcdef";
    char b[7] = { '\\', 'u', hex[c >> 12 & 15], hex[c >> 8 & 15], hex[c >> 4 & 15], hex[c & 15], 0 };
    cmd_put(o, b);
}

void cmd_json_text(struct cmd_out *o, const char *s) {
    const uint8_t *p = (const uint8_t *)s;
    size_t n = c_len(s);
    for (size_t i = 0; i < n;) {
        uint32_t c;
        int len = cmd_utf8(p + i, n - i, &c);
        if (len <= 0) {
            len = 1;
            cmd_put(o, "\\ufffd");
        } else if (c == '"' || c == '\\') {
            char b[3] = { '\\', (char)c, 0 };
            cmd_put(o, b);
        } else if (c == '\n' || c == '\t') {
            cmd_put(o, c == '\n' ? "\\n" : "\\t");
        } else if (cmd_hidden(c)) {
            if (c > 0xffff) {                     /* in two halves */
                escape(o, 0xd800 + ((c - 0x10000) >> 10));
                c = 0xdc00 + (c & 0x3ff);
            }
            escape(o, c);
        } else {
            cmd_put_n(o, s + i, (size_t)len);
        }
        i += (size_t)len;
    }
}

static void quoted(struct cmd_out *o, const char *s) {
    cmd_put(o, "\"");
    cmd_json_text(o, s);
    cmd_put(o, "\"");
}

/* The comma and the key in front of a member. */
static void member(struct cmd_json *j, const char *key) {
    uint32_t bit = 1u << j->depth;
    if (j->some & bit) cmd_put(j->o, ",");
    j->some |= bit;
    if (j->list & bit) return;
    quoted(j->o, key ? key : "");
    cmd_put(j->o, ":");
}

static void down(struct cmd_json *j, int list) {
    cmd_put(j->o, list ? "[" : "{");
    uint32_t bit = 1u << ++j->depth;
    j->some &= ~bit;
    j->list = list ? j->list | bit : j->list & ~bit;
}

void cmd_json_start(struct cmd_json *j, struct cmd_out *o, const char *schema) {
    *j = (struct cmd_json){ o, 0, 0, 0 };
    down(j, 0);
    cmd_json_str(j, "schema", schema);
}
void cmd_json_object(struct cmd_json *j, const char *key) { member(j, key); down(j, 0); }
void cmd_json_list(struct cmd_json *j, const char *key) { member(j, key); down(j, 1); }
void cmd_json_close(struct cmd_json *j) {
    if (!j->depth) return;
    cmd_put(j->o, j->list & 1u << j->depth ? "]" : "}");
    j->depth--;
}
void cmd_json_str(struct cmd_json *j, const char *key, const char *s) { member(j, key); quoted(j->o, s); }
void cmd_json_num(struct cmd_json *j, const char *key, uint64_t v) { member(j, key); cmd_num(j->o, v); }
void cmd_json_bool(struct cmd_json *j, const char *key, int v) { member(j, key); cmd_put(j->o, v ? "true" : "false"); }
void cmd_json_null(struct cmd_json *j, const char *key) { member(j, key); cmd_put(j->o, "null"); }
void cmd_json_end(struct cmd_json *j) {
    while (j->depth) cmd_json_close(j);
    cmd_put(j->o, "\n");
}
