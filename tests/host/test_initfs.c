/* Host tests for the initfs archive parser (kernel/fs/initfs.c): hand-made
 * archives, every kind of damage, the real build/initfs.img, then 300,000
 * mutated inputs under ASan/UBSan with every accepted entry checked
 * against the format's rules. Our own code. */
#define _POSIX_C_SOURCE 200809L   /* strtok_r */
#include "check.h"
#include <stdint.h>
#include <stdlib.h>
#include "c2o_abi.h"
#include "initfs.h"

static uint8_t buf[1 << 16];
static size_t blen;

static void put32(uint32_t v) { for (int i = 0; i < 4; i++) buf[blen++] = (uint8_t)(v >> (8 * i)); }
static void put64(uint64_t v) { put32((uint32_t)v); put32((uint32_t)(v >> 32)); }
static void pad(void) { while (blen % 8) buf[blen++] = 0; }
static void header(uint32_t n) { memcpy(buf, "C2OINIT1", 8); blen = 8; put32(2); put32(n); }
static void entry(uint32_t t, const char *name, const char *data, uint64_t size) {
    put32(t);
    put32((uint32_t)strlen(name));
    put64(size);
    memcpy(buf + blen, name, strlen(name));
    blen += strlen(name);
    pad();
    memcpy(buf + blen, data, size);
    blen += size;
    pad();
}

/* Count entries, -1 if damaged. */
static int walk(const void *b, size_t len) {
    struct initfs_iter it;
    struct initfs_entry e;
    if (initfs_open(&it, b, len)) return -1;
    int n = 0, r;
    while ((r = initfs_next(&it, &e)) == 1) n++;
    return r < 0 ? -1 : n;
}

static int one_name(const char *name) {
    header(1);
    entry(INITFS_FILE, name, "x", 1);
    return walk(buf, blen);
}

/* The rules, checked independently of the parser. */
static int name_ok(const char *s, size_t n) {
    char tmp[C2O_PATH_MAX + 1];
    if (n == 0 || n >= C2O_PATH_MAX || memchr(s, 0, n)) return 0;
    memcpy(tmp, s, n);
    tmp[n] = 0;
    if (tmp[0] == '/' || tmp[n - 1] == '/' || strstr(tmp, "//")) return 0;
    char *save = 0;
    for (char *t = strtok_r(tmp, "/", &save); t; t = strtok_r(0, "/", &save))
        if (strlen(t) > C2O_NAME_MAX || !strcmp(t, ".") || !strcmp(t, "..")) return 0;
    return 1;
}

static uint64_t rng = 0x2545f4914f6cdd1dull;
static uint64_t next(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }
static int accepted, rejected, links;

static void fuzz_one(const uint8_t *src, size_t len) {
    size_t n = len;
    if (next() % 4 == 0) n = next() % (len + 1);        /* cut short */
    uint8_t *b = malloc(n ? n : 1);                     /* exact size: ASan sees overreads */
    memcpy(b, src, n);
    int flips = 1 + (int)(next() % 6);
    for (int i = 0; i < flips && n; i++) {
        size_t at = next() % n;
        switch (next() % 4) {
        case 0: b[at] ^= (uint8_t)(1u << (next() % 8)); break;
        case 1: b[at] = (uint8_t)next(); break;
        case 2: b[at] = 0xff; break;
        default: b[at] = (uint8_t)(next() % 3); break;
        }
    }
    struct initfs_iter it;
    struct initfs_entry e;
    if (initfs_open(&it, b, n)) { rejected++; free(b); return; }
    int r;
    while ((r = initfs_next(&it, &e)) == 1) {
        CHECK(e.type == INITFS_FILE || e.type == INITFS_DIR || e.type == INITFS_LINK);
        CHECK(name_ok(e.name, e.name_len));
        CHECK((const uint8_t *)e.name >= b && (const uint8_t *)e.name + e.name_len <= b + n);
        CHECK(e.data >= b && e.size <= n && e.data + e.size <= b + n);
        CHECK(e.type != INITFS_DIR || e.size == 0);
        if (e.type == INITFS_LINK) {
            links++;
            CHECK(e.size > 0 && e.size < C2O_PATH_MAX && !memchr(e.data, 0, e.size));
        }
    }
    if (r == 0) accepted++;
    else rejected++;
    free(b);
}

int main(void) {
    /* --- good archives --- */
    header(0);
    CHECK(walk(buf, blen) == 0);
    header(3);
    entry(INITFS_DIR, "bin", "", 0);
    entry(INITFS_FILE, "bin/sh", "hello", 5);
    entry(INITFS_FILE, "empty", "", 0);
    CHECK(walk(buf, blen) == 3);
    {
        struct initfs_iter it;
        struct initfs_entry e;
        CHECK(initfs_open(&it, buf, blen) == 0);
        CHECK(initfs_next(&it, &e) == 1 && e.type == INITFS_DIR && e.name_len == 3 && !memcmp(e.name, "bin", 3));
        CHECK(initfs_next(&it, &e) == 1 && e.size == 5 && !memcmp(e.data, "hello", 5) && e.name_len == 6);
        CHECK(initfs_next(&it, &e) == 1 && e.size == 0);
        CHECK(initfs_next(&it, &e) == 0);
        CHECK(initfs_next(&it, &e) == 0);
    }
    /* A link: its data is the path it leads to. */
    header(2);
    entry(INITFS_FILE, "c2o", "x", 1);
    entry(INITFS_LINK, "ping", "c2o", 3);
    CHECK(walk(buf, blen) == 2);
    {
        struct initfs_iter it;
        struct initfs_entry e;
        CHECK(initfs_open(&it, buf, blen) == 0 && initfs_next(&it, &e) == 1 && initfs_next(&it, &e) == 1);
        CHECK(e.type == INITFS_LINK && e.name_len == 4 && !memcmp(e.name, "ping", 4));
        CHECK(e.size == 3 && !memcmp(e.data, "c2o", 3));
    }
    static char target[C2O_PATH_MAX + 1];
    memset(target, 't', sizeof target);
    header(1); entry(INITFS_LINK, "l", "", 0); CHECK(walk(buf, blen) == -1);          /* leads nowhere */
    header(1); entry(INITFS_LINK, "l", "a\0b", 3); CHECK(walk(buf, blen) == -1);      /* NUL inside */
    header(1); entry(INITFS_LINK, "l", "ab", 3); CHECK(walk(buf, blen) == -1);        /* and at the end */
    header(1); entry(INITFS_LINK, "l", target, C2O_PATH_MAX - 1); CHECK(walk(buf, blen) == 1);
    header(1); entry(INITFS_LINK, "l", target, C2O_PATH_MAX); CHECK(walk(buf, blen) == -1);
    header(1); entry(INITFS_LINK, "../l", "c2o", 3); CHECK(walk(buf, blen) == -1);
    header(1); entry(INITFS_LINK, "l", "c2o", 3); buf[blen - 1] = 1; CHECK(walk(buf, blen) == -1);  /* padding */

    header(3);
    entry(INITFS_DIR, "bin", "", 0);
    entry(INITFS_FILE, "bin/sh", "hello", 5);
    entry(INITFS_FILE, "empty", "", 0);
    size_t good = blen;

    /* --- damaged --- */
    CHECK(walk(buf, good - 1) == -1);              /* cut */
    CHECK(walk(buf, good + 8) == -1);              /* trailing bytes */
    CHECK(walk(buf, 15) == -1);
    CHECK(walk(0, 100) == -1);
    buf[0] = 'X'; CHECK(walk(buf, good) == -1); buf[0] = 'C';
    buf[8] = 1; CHECK(walk(buf, good) == -1);      /* the versions before and after ours */
    buf[8] = 3; CHECK(walk(buf, good) == -1); buf[8] = 2;
    buf[12] = 4; CHECK(walk(buf, good) == -1); buf[12] = 3;   /* count too high */
    buf[12] = 2; CHECK(walk(buf, good) == -1); buf[12] = 3;   /* too low: bytes left */
    CHECK(walk(buf, good) == 3);
    header(1); entry(4, "x", "a", 1); CHECK(walk(buf, blen) == -1);              /* type */
    header(1); entry(INITFS_DIR, "x", "ab", 2); CHECK(walk(buf, blen) == -1);   /* dir with data */
    header(1); entry(INITFS_FILE, "x", "ab", 2); buf[blen - 1] = 1; CHECK(walk(buf, blen) == -1);  /* padding */
    header(1); put32(1); put32(1); put64(~0ull); CHECK(walk(buf, blen) == -1);   /* size wraps */
    header(1); put32(1); put32(0xffffffffu); put64(0); CHECK(walk(buf, blen) == -1);
    header(1); entry(INITFS_FILE, "x", "", 0); buf[16 + 8] = 0xff; CHECK(walk(buf, blen) == -1);   /* size > len */

    /* --- names --- */
    CHECK(one_name("a") == 1);
    CHECK(one_name("a/b/c") == 1);
    CHECK(one_name("...") == 1);
    CHECK(one_name(".a") == 1);
    CHECK(one_name("/a") == -1);
    CHECK(one_name("a/") == -1);
    CHECK(one_name("a//b") == -1);
    CHECK(one_name(".") == -1);
    CHECK(one_name("..") == -1);
    CHECK(one_name("a/../b") == -1);
    CHECK(one_name("a/./b") == -1);
    static char nm[C2O_PATH_MAX + 8];
    memset(nm, 'n', sizeof nm);
    nm[C2O_NAME_MAX] = 0;
    CHECK(one_name(nm) == 1);
    nm[C2O_NAME_MAX] = 'n'; nm[C2O_NAME_MAX + 1] = 0;
    CHECK(one_name(nm) == -1);
    nm[C2O_NAME_MAX + 1] = 'n';
    for (int i = 10; i < (int)sizeof nm - 1; i += 11) nm[i] = '/';
    nm[C2O_PATH_MAX - 1] = 0; CHECK(one_name(nm) == 1);       /* K10: whole names under 4 KiB */
    nm[C2O_PATH_MAX - 1] = 'n'; nm[C2O_PATH_MAX] = 0; CHECK(one_name(nm) == -1);
    header(1); put32(1); put32(3); put64(0); memcpy(buf + blen, "a\0b", 3); blen += 3; pad();
    CHECK(walk(buf, blen) == -1);                  /* NUL inside */

    /* --- the real archive --- */
    static uint8_t real[8 << 20];
    size_t rlen = 0;
    FILE *f = fopen(INITFS_IMG, "rb");
    CHECK(f != 0);
    if (f) { rlen = fread(real, 1, sizeof real, f); fclose(f); }
    int files = walk(real, rlen);
    CHECK(files > 10);
    printf("initfs: %s has %d entries, %zu bytes\n", INITFS_IMG, files, rlen);

    /* --- fuzz --- */
    header(4);
    entry(INITFS_DIR, "bin", "", 0);
    entry(INITFS_FILE, "bin/sh", "hello", 5);
    entry(INITFS_LINK, "bin/ls", "sh", 2);
    entry(INITFS_FILE, "etc", "0123456789abcdef", 16);
    memcpy(nm, buf, blen);
    size_t sl = blen;
    for (int i = 0; i < 200000; i++) fuzz_one((const uint8_t *)nm, sl);
    size_t cut = rlen < 4096 ? rlen : 4096;        /* the real one's first entries */
    header(0);
    for (int i = 0; i < 100000 && rlen; i++) fuzz_one(real, i % 10 == 0 ? rlen : cut);
    printf("initfs fuzz: 300000 inputs, %d accepted, %d refused\n", accepted, rejected);
    CHECK(accepted > 1000 && rejected > 1000 && links > 1000);
    CHECK_DONE("initfs");
}
