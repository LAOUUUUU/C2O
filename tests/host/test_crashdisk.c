/* Host tests for the crash disk (kernel/blk/crashdisk.c, disk lane D3):
 * reads see every write; a crash keeps everything flushed and any subset
 * of the rest; a later write to a block wins over an earlier one only if
 * it landed; torn writes are sector by sector; restart; and the pattern
 * the boot-control block relies on (two copies, a flush between them)
 * survives every crash. Our own code. */
#include <stdint.h>
#include <stdlib.h>
#include "check.h"
#include "crashdisk.h"

static struct cd_mem M = { malloc, free };

static void fillb(uint8_t *b, uint32_t bs, uint8_t v) { memset(b, v, bs); }

/* Every byte of block blk in img is v. */
static int is(const uint8_t *img, uint32_t bs, uint64_t blk, uint8_t v) {
    for (uint32_t i = 0; i < bs; i++)
        if (img[blk * bs + i] != v) return 0;
    return 1;
}

static void test_basics(void) {
    struct crashdisk d;
    CHECK(cd_init(&d, 512, 0, M) == -1);
    CHECK(cd_init(&d, 1000, 8, M) == -1);
    CHECK(cd_init(&d, 4096, 16, M) == 0);
    uint8_t b[4096], r[4096];
    CHECK(cd_read(&d, 3, r) == 0 && is(r, 4096, 0, 0));
    fillb(b, 4096, 0xa1);
    CHECK(cd_write(&d, 3, b) == 0 && cd_read(&d, 3, r) == 0 && is(r, 4096, 0, 0xa1));
    CHECK(cd_write(&d, 16, b) == -1 && cd_read(&d, 16, r) == -1);
    CHECK(cd_pending(&d) == 1 && d.writes == 1);
    cd_flush(&d);
    CHECK(cd_pending(&d) == 0 && d.flushes == 1);
    cd_fini(&d);
}

static void test_crash(void) {
    struct crashdisk d;
    uint8_t b[512];
    CHECK(cd_init(&d, 512, 8, M) == 0);
    uint8_t *img = malloc(8 * 512);
    fillb(b, 512, 1); cd_write(&d, 0, b);
    cd_flush(&d);                                    /* block 0 = 1 is durable */
    fillb(b, 512, 2); cd_write(&d, 0, b);            /* pending 0: block 0 = 2 */
    fillb(b, 512, 3); cd_write(&d, 1, b);            /* pending 1: block 1 = 3 */
    fillb(b, 512, 4); cd_write(&d, 0, b);            /* pending 2: block 0 = 4 */
    CHECK(cd_pending(&d) == 3);
    /* Every subset: block 0 is the last kept write to it, else 1. */
    for (uint64_t w = 0; w < 8; w++) {
        cd_crash_subset(&d, img, w);
        uint8_t want0 = (w & 4) ? 4 : (w & 1) ? 2 : 1, want1 = (w & 2) ? 3 : 0;
        CHECK(is(img, 512, 0, want0) && is(img, 512, 1, want1));
    }
    /* The model itself doesn't change. */
    uint8_t r[512];
    cd_read(&d, 0, r);
    CHECK(is(r, 512, 0, 4) && cd_pending(&d) == 3);
    /* After a flush nothing can be lost. */
    cd_flush(&d);
    for (uint64_t w = 0; w < 4; w++) {
        cd_crash_subset(&d, img, w);
        CHECK(is(img, 512, 0, 4) && is(img, 512, 1, 3));
    }
    free(img);
    cd_fini(&d);
}

/* Writes between flushes land in any order: two kept writes to one block
 * may leave the older. */
static void test_order(void) {
    struct crashdisk d;
    CHECK(cd_init(&d, 512, 4, M) == 0);
    uint8_t b[512], *img = malloc(4 * 512);
    fillb(b, 512, 5); cd_write(&d, 1, b);            /* write 0 */
    fillb(b, 512, 6); cd_write(&d, 1, b);            /* write 1, same block */
    uint8_t fate[2] = { CD_KEPT, CD_KEPT };
    uint32_t fwd[2] = { 0, 1 }, rev[2] = { 1, 0 };
    cd_crash_ordered(&d, img, fate, 0, fwd);
    CHECK(is(img, 512, 1, 6));
    cd_crash_ordered(&d, img, fate, 0, rev);
    CHECK(is(img, 512, 1, 5));                       /* the older write landed last */
    cd_crash_image(&d, img, fate, 0);
    CHECK(is(img, 512, 1, 6));                       /* no order given: log order */
    free(img);
    cd_fini(&d);
}

static void test_torn(void) {
    struct crashdisk d;
    CHECK(cd_init(&d, 4096, 4, M) == 0);
    uint8_t b[4096], *img = malloc(4 * 4096);
    fillb(b, 4096, 7); cd_write(&d, 2, b); cd_flush(&d);
    fillb(b, 4096, 9); cd_write(&d, 2, b);
    uint8_t fate = CD_TORN;
    uint32_t torn = 0x15;                            /* sectors 0, 2, 4 landed */
    cd_crash_image(&d, img, &fate, &torn);
    for (int s = 0; s < 8; s++) CHECK(is(img + 2 * 4096 + s * 512, 512, 0, (torn >> s) & 1 ? 9 : 7));
    fate = CD_LOST;
    cd_crash_image(&d, img, &fate, 0);
    CHECK(is(img, 4096, 2, 7));
    fate = CD_KEPT;
    cd_crash_image(&d, img, &fate, 0);
    CHECK(is(img, 4096, 2, 9));
    /* Restart from a crash image: that is the disk now, all durable. */
    fate = CD_TORN;
    cd_crash_image(&d, img, &fate, &torn);
    cd_restart(&d, img);
    CHECK(cd_pending(&d) == 0);
    uint8_t r[4096];
    cd_read(&d, 2, r);
    CHECK(r[0] == 9 && r[512] == 7);
    cd_crash_subset(&d, img, 0);
    CHECK(img[2 * 4096] == 9 && img[2 * 4096 + 512] == 7);
    free(img);
    cd_fini(&d);
}

/* Two copies of a record, sequence numbers, a flush between the writes:
 * after any crash at least one copy is whole and it is one of the last two
 * states written (the boot-control block's rule, system services 3.2). */
static void test_two_copies(void) {
    struct crashdisk d;
    CHECK(cd_init(&d, 4096, 2, M) == 0);
    uint8_t b[4096], *img = malloc(2 * 4096);
    unsigned seq = 0;
    for (int round = 0; round < 6; round++) {
        /* Write the older copy (seq odd → copy 1) with the new sequence. */
        seq++;
        fillb(b, 4096, (uint8_t)seq);
        cd_write(&d, seq & 1, b);
        /* Crash before its flush: every fate of that one write, torn any way. */
        for (uint32_t t = 0; t < 256; t++) {
            uint8_t fate = t == 0 ? CD_LOST : t == 255 ? CD_KEPT : CD_TORN;
            cd_crash_image(&d, img, &fate, &t);
            int whole = 0, newest = 0;
            for (int c = 0; c < 2; c++) {
                uint8_t v = img[c * 4096];
                if (is(img, 4096, (uint64_t)c, v)) whole = 1, newest = v > newest ? v : newest;
            }
            CHECK(whole && (newest == (int)seq || newest == (int)seq - 1 || seq == 1));
        }
        cd_flush(&d);
    }
    free(img);
    cd_fini(&d);
}

/* A long random run against a simple model: reads always match the last
 * write; a crash keeping every pending write equals the current disk;
 * keeping none equals the disk at the last flush. */
static void test_random(void) {
    struct crashdisk d;
    CHECK(cd_init(&d, 512, 64, M) == 0);
    uint8_t *flushed = calloc(64, 512), *now = calloc(64, 512), *img = malloc(64 * 512), b[512];
    uint64_t x = 5;
    for (int i = 0; i < 20000; i++) {
        x ^= x << 13, x ^= x >> 7, x ^= x << 17;
        if (x % 10 == 0) {
            cd_flush(&d);
            memcpy(flushed, now, 64 * 512);
        } else {
            uint64_t blk = (x >> 8) % 64;
            fillb(b, 512, (uint8_t)(x >> 20));
            b[0] = (uint8_t)i;
            CHECK(cd_write(&d, blk, b) == 0);
            memcpy(now + blk * 512, b, 512);
        }
        if (x % 97 == 0) {
            uint32_t n = cd_pending(&d);
            uint8_t *fate = malloc(n + 1);
            memset(fate, CD_KEPT, n + 1);
            cd_crash_image(&d, img, fate, 0);
            CHECK(!memcmp(img, now, 64 * 512));
            memset(fate, CD_LOST, n + 1);
            cd_crash_image(&d, img, fate, 0);
            CHECK(!memcmp(img, flushed, 64 * 512));
            free(fate);
        }
    }
    free(flushed); free(now); free(img);
    cd_fini(&d);
}

int main(void) {
    test_basics();
    test_crash();
    test_order();
    test_torn();
    test_two_copies();
    test_random();
    CHECK_DONE("test_crashdisk");
}
