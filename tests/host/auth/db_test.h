/* Builds user databases for the tests, with every checksum right: what a
 * careful attacker or a buggy writer could produce, not just line noise. */
#ifndef C2O_AUTH_DB_TEST_H
#define C2O_AUTH_DB_TEST_H
#include "auth_test.h"

static inline void sum16(const char *p, size_t n, char out[17]) {
    struct auth_sha256 c;
    uint8_t d[32];
    auth_sha256_init(&c);
    auth_sha256_update(&c, p, n);
    auth_sha256_final(&c, d);
    for (int i = 0; i < 8; i++) snprintf(out + 2 * i, 3, "%02x", d[i]);
}

/* Takes a text and gives every line except the first a fresh sum in place
 * of an old one. An end line also gets a fresh "file" sum over everything
 * before it; a bare "end" gets the highest `next` there is. */
static inline size_t find_in(const char *s, size_t n, const char *word) {
    size_t w = strlen(word), i = 0;
    while (i + w <= n && memcmp(s + i, word, w)) i++;
    return i + w <= n ? i : n;
}
static inline size_t seal(const char *in, size_t n, char *out, size_t cap) {
    size_t o = 0, line = 0;
    char s[17];
    for (size_t i = 0; i < n; line++) {
        size_t len = find_in(in + i, n - i, "\n"), start = o, body = find_in(in + i, len, " sum=");
        int bare = body == 3 && !memcmp(in + i, "end", 3), end = body >= 9 && !memcmp(in + i, "end next=", 9);
        if (end) body = find_in(in + i, body, " file=");
        if (o + body + 80 > cap) abort();
        memcpy(out + o, in + i, body);
        o += body;
        if (line && bare) o += (size_t)snprintf(out + o, 20, " next=2147483647");
        if (line && (bare || end)) {
            sum16(out, o, s);
            o += (size_t)snprintf(out + o, 24, " file=%s", s);
        }
        if (line) {
            sum16(out + start, o - start, s);
            o += (size_t)snprintf(out + o, 24, " sum=%s", s);
        }
        out[o++] = '\n';
        i += len + 1;
    }
    return o;
}

#define T_SALT "$gZiV/M1gPc22ElAH/Jh1Hw"
#define T_HASH "$CWOrkoo7oJBQ/iyh7uJ0LO2aLEfrHwTWllSAxT0zRno"
#define T_PHC "$argon2id$v=19$m=8,t=1,p=1" T_SALT T_HASH
#define T_NETD "user name=netd uid=5 gid=5 groups= display= home=/ shell=/bin/none disabled=no hash=!"
#define T_ANNA "user name=anna uid=1000 gid=1000 groups=10 display=Anna%20Example home=/home/anna shell=/bin/sh disabled=no hash=" T_PHC
#define T_BO "user name=bo-2_x uid=1001 gid=1001 groups=20,1000 display=B%C3%B6 home=/home/bo-2_x shell=/bin/sh disabled=no hash=" T_PHC
#endif
