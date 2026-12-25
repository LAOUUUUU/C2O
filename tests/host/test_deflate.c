/* Host tests for the zlib compressor (kernel/lib/deflate.c). Our own code.
 * Every stream is inflated by Python's zlib (the real zlib library) and
 * must give the input back. The compressor's source is included so its
 * tables and Huffman limits can be checked directly too (a lenient
 * inflater would accept some wrong forms, e.g. length 258 as code 284). */
#include "check.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "../../kernel/lib/deflate.c"

#ifndef QR_TMP
#define QR_TMP "build/host/qr-tmp"
#endif
#define DIR QR_TMP "/deflate"

static uint32_t rng = 777;
static uint32_t rnd(void) { rng = rng * 1103515245u + 12345u; return rng >> 8; }

static uint8_t in[DEFLATE_MAX_IN + 16], out[DEFLATE_MAX_IN * 2], again[DEFLATE_MAX_IN * 2];
static int nfiles, nfixed, ndynamic;
static long text_in, text_out;

static void save(const char *kind, int i, const void *p, size_t n) {
    char path[256];
    snprintf(path, sizeof path, DIR "/%d.%s", i, kind);
    FILE *f = fopen(path, "wb");
    if (!f) { CHECK(!"can't write"); return; }
    if (n) fwrite(p, 1, n, f);
    fclose(f);
}

static void one(size_t n, int is_text) {
    long z = zlib_compress(in, n, out, sizeof out);
    CHECK(z > 6);
    if (z <= 6) return;
    CHECK(out[0] == 0x78 && ((out[0] << 8) | out[1]) % 31 == 0);
    int btype = (out[2] >> 1) & 3;
    CHECK(btype == 1 || btype == 2);
    nfixed += btype == 1;
    ndynamic += btype == 2;
    /* Deterministic, and exactly-sized output buffers suffice; one byte
     * less is refused (ASan watches for writes past the end). */
    long z2 = zlib_compress(in, n, again, sizeof again);
    CHECK(z2 == z && !memcmp(out, again, (size_t)z));
    uint8_t *exact = malloc((size_t)z);
    CHECK(zlib_compress(in, n, exact, (size_t)z) == z);
    CHECK(!memcmp(exact, out, (size_t)z));
    CHECK(zlib_compress(in, n, exact, (size_t)z - 1) == -1);
    free(exact);
    if (is_text) { text_in += (long)n; text_out += z; }
    save("raw", nfiles, in, n);
    save("z", nfiles, out, (size_t)z);
    nfiles++;
}

/* RFC 1951 3.2.5: every length 3-258 and distance 1-32768 has exactly one
 * code whose base and extra bits cover it; 258 is code 285 alone. */
static void table_tests(void) {
    for (unsigned len = 3; len <= 258; len++) {
        int c = len_code(len);
        CHECK(c >= 0 && c < 29 && len >= len_base[c] && len - len_base[c] < (1u << len_extra[c]));
        if (c < 28) CHECK(len < len_base[c + 1]);
        CHECK((c == 28) == (len == 258));
    }
    for (unsigned d = 1; d <= 32768; d++) {
        int c = dist_code(d);
        CHECK(c >= 0 && c < 30 && d >= dist_base[c] && d - dist_base[c] < (1u << dist_extra[c]));
        if (c < 29) CHECK(d < dist_base[c + 1]);
    }
    CHECK(len_base[8] == 11 && len_extra[8] == 1 && len_base[27] == 227 && len_extra[27] == 5);
    CHECK(dist_base[29] + (1u << dist_extra[29]) - 1 == 32768);
    static const uint8_t order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    CHECK(!memcmp(cl_order, order, 19));
}

/* Lengths stay within the limit, and the code is complete (Kraft sum 1). */
static void limit_case(const uint32_t *f, int n, int maxbits) {
    uint8_t lens[MAX_SYMS];
    code_lengths(f, n, maxbits, lens);
    uint64_t kraft = 0;
    int worst = 0;
    for (int i = 0; i < n; i++) {
        CHECK((lens[i] == 0) == (f[i] == 0) || (lens[i] && !f[i]));   /* a lone code gets a partner */
        if (lens[i]) kraft += 1ull << (15 - lens[i]);
        if (lens[i] > worst) worst = lens[i];
    }
    CHECK(worst <= maxbits);
    CHECK(kraft == 1ull << 15);
    /* Canonical codes: prefix-free, in symbol order within a length. */
    uint16_t codes[MAX_SYMS];
    canonical(lens, n, codes);
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++) {
            if (!lens[i] || !lens[j]) continue;
            int a = lens[i] < lens[j] ? i : j, b = a == i ? j : i;
            CHECK((codes[b] >> (lens[b] - lens[a])) != codes[a]);
            if (lens[i] == lens[j]) CHECK(codes[i] < codes[j]);
        }
}

static void huffman_tests(void) {
    uint32_t f[MAX_SYMS];
    CHECK(CL_MAX_BITS == 7 && LL_MAX_BITS == 15);   /* what the 3- and 4-bit fields hold */
    /* Fibonacci weights make the deepest possible tree. */
    for (int n = 2; n <= 19; n++) {
        uint32_t a = 1, b = 1;
        for (int i = 0; i < n; i++) { f[i] = a; uint32_t t = a + b; a = b; b = t; }
        limit_case(f, n, CL_MAX_BITS);
    }
    for (int i = 0; i < 286; i++) f[i] = i < 30 ? 1u << i : 1;
    limit_case(f, 286, LL_MAX_BITS);
    memset(f, 0, sizeof f);
    f[5] = 9;
    limit_case(f, 30, 15);              /* one symbol */
    f[7] = 1;
    limit_case(f, 30, 15);              /* two */
}

static const char *const words[] = { "c2o: ", "sched: ", "cpu ", "thread ", "pid ", "init ", "mmu ", "0x",
                                     "ffff0000", "page ", "fault ", "ok\n", "\n", "vfs: ", "ramfs ", "test: " };

int main(void) {
    mkdir(QR_TMP, 0755);
    mkdir(DIR, 0755);
    table_tests();
    huffman_tests();
    CHECK(zlib_compress(in, DEFLATE_MAX_IN + 1, out, sizeof out) == -1);
    CHECK(zlib_compress(0, 5, out, sizeof out) == -1);
    CHECK(zlib_compress(in, 5, 0, 10) == -1);
    CHECK(adler32((const uint8_t *)"Wikipedia", 9) == 0x11E60398);   /* RFC 1950's algorithm, a known value */

    one(0, 0);
    in[0] = 'a';
    one(1, 0);
    memset(in, 'a', 1000);
    one(1000, 0);
    memset(in, 0, DEFLATE_MAX_IN);
    one(DEFLATE_MAX_IN, 0);                       /* long runs: 258-byte matches */
    for (int i = 0; i < 256; i++) in[i] = (uint8_t)i;
    one(256, 0);
    for (int t = 0; t < 60; t++) {                /* random bytes, some sizes */
        size_t n = t < 20 ? (size_t)t + 2 : rnd() % DEFLATE_MAX_IN + 1;
        int alphabet = 1 + (int)(rnd() % 256);
        for (size_t i = 0; i < n; i++) in[i] = (uint8_t)(rnd() % (uint32_t)alphabet);
        one(n, 0);
    }
    for (int t = 0; t < 40; t++) {                /* log-like text */
        size_t n = t == 0 ? DEFLATE_MAX_IN : rnd() % DEFLATE_MAX_IN + 1, i = 0;
        while (i < n) {
            const char *w = words[rnd() % 16];
            for (size_t k = 0; w[k] && i < n; k++) in[i++] = (uint8_t)w[k];
            if (rnd() % 3 == 0 && i < n) in[i++] = (uint8_t)('0' + rnd() % 10);
        }
        one(n, 1);
    }
    for (int t = 0; t < 10; t++) {                /* distances near 32 KiB's limit */
        size_t n = DEFLATE_MAX_IN;
        for (size_t i = 0; i < 300; i++) in[i] = (uint8_t)rnd();
        for (size_t i = 300; i < n; i++) in[i] = (i > n - 300) ? in[i - (n - 300)] : (uint8_t)rnd();
        one(n, 0);
    }
    CHECK(nfixed > 0 && ndynamic > 0);
    printf("test_deflate: %d streams (%d fixed, %d dynamic), log-like text to %ld%%\n", nfiles, nfixed,
           ndynamic, text_in ? text_out * 100 / text_in : 0);

    char cmd[4096];                             /* the script and a path of any sensible length */
    int len = snprintf(cmd, sizeof cmd,
             "python3 -I -c 'import sys,zlib\n"
             "d,n=sys.argv[1],int(sys.argv[2]); bad=0\n"
             "for i in range(n):\n"
             "  raw=open(f\"{d}/{i}.raw\",\"rb\").read(); z=open(f\"{d}/{i}.z\",\"rb\").read()\n"
             "  o=zlib.decompressobj()\n"
             "  try:\n"
             "    got=o.decompress(z)+o.flush()\n"
             "  except zlib.error as e:\n"
             "    print(i,e); bad+=1; continue\n"
             "  if got!=raw or o.unused_data or not o.eof: print(i,\"differs\"); bad+=1\n"
             "print(\"python zlib:\",n-bad,\"of\",n,\"streams inflate to their input\"); sys.exit(1 if bad else 0)' %s %d",
             DIR, nfiles);
    CHECK(len > 0 && (size_t)len < sizeof cmd);
    CHECK(system(cmd) == 0);
    CHECK_DONE("test_deflate");
}
