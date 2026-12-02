/* Host tests for the pipe ring (kernel/fs/pipebuf.c, K9): spans at every
 * position, wrap-around, full and empty, and 500,000 random puts and takes
 * against a byte-by-byte model. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pipebuf.h"

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static uint64_t rng = 0x2545f4914f6cdd1dull;
static uint64_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

/* Put up to n bytes from src through the spans; returns how many. */
static uint64_t put(struct pipebuf *b, const uint8_t *src, uint64_t n) {
    uint64_t done = 0;
    while (done < n) {
        uint8_t *p;
        uint64_t k = pipebuf_write_span(b, &p);
        if (!k) break;
        if (k > n - done) k = n - done;
        memcpy(p, src + done, k);
        pipebuf_commit(b, k);
        done += k;
    }
    return done;
}

static uint64_t get(struct pipebuf *b, uint8_t *dst, uint64_t n) {
    uint64_t done = 0;
    while (done < n) {
        const uint8_t *p;
        uint64_t k = pipebuf_read_span(b, &p);
        if (!k) break;
        if (k > n - done) k = n - done;
        memcpy(dst + done, p, k);
        pipebuf_consume(b, k);
        done += k;
    }
    return done;
}

static void test_basic(void) {
    uint8_t mem[16], out[32];
    struct pipebuf b;
    pipebuf_init(&b, mem, sizeof mem);
    const uint8_t *rp;
    uint8_t *wp;
    CHECK(pipebuf_used(&b) == 0 && pipebuf_space(&b) == 16 && pipebuf_read_span(&b, &rp) == 0);
    CHECK(pipebuf_write_span(&b, &wp) == 16 && wp == mem);
    CHECK(put(&b, (const uint8_t *)"abcdefghij", 10) == 10 && pipebuf_used(&b) == 10 && pipebuf_space(&b) == 6);
    CHECK(get(&b, out, 4) == 4 && !memcmp(out, "abcd", 4));
    /* free space wraps: the first span runs to the end, the second from the start */
    CHECK(pipebuf_write_span(&b, &wp) == 6 && wp == mem + 10);
    CHECK(put(&b, (const uint8_t *)"0123456789", 10) == 10 && pipebuf_space(&b) == 0);
    CHECK(pipebuf_write_span(&b, &wp) == 0);
    CHECK(put(&b, (const uint8_t *)"x", 1) == 0);
    CHECK(pipebuf_read_span(&b, &rp) == 12 && rp == mem + 4);
    CHECK(get(&b, out, 32) == 16 && !memcmp(out, "efghij0123456789", 16));
    CHECK(pipebuf_used(&b) == 0 && pipebuf_read_span(&b, &rp) == 0);
}

static void test_random(void) {
    enum { SIZE = 64, MODEL = 1 << 20 };
    uint8_t mem[SIZE];
    static uint8_t model[MODEL], buf[3 * SIZE];
    uint64_t mh = 0, mt = 0;   /* model head (next to read), tail */
    struct pipebuf b;
    pipebuf_init(&b, mem, SIZE);
    uint8_t next = 0;
    for (int i = 0; i < 500000 && mt + 3 * SIZE < MODEL; i++) {
        uint64_t n = rnd() % (2 * SIZE);
        if (rnd() & 1) {
            for (uint64_t k = 0; k < n; k++) buf[k] = next++;
            uint64_t want = n < SIZE - (mt - mh) ? n : SIZE - (mt - mh);
            uint64_t got = put(&b, buf, n);
            CHECK(got == want);
            memcpy(model + mt, buf, got);
            next = (uint8_t)(next - (n - got));
            mt += got;
        } else {
            uint64_t want = n < mt - mh ? n : mt - mh;
            uint64_t got = get(&b, buf, n);
            CHECK(got == want && !memcmp(buf, model + mh, got));
            mh += got;
        }
        CHECK(pipebuf_used(&b) == mt - mh && pipebuf_space(&b) == SIZE - (mt - mh));
        if (mh == mt && mt > MODEL / 2) mh = mt = 0;   /* keep the model small */
        if (fails > 20) return;
    }
}

int main(void) {
    test_basic();
    test_random();
    printf("test_pipebuf: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
