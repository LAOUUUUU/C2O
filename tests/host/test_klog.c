/* Host tests for the kernel log ring (kernel/core/klog.c). Our own code. */
#include "check.h"
#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include "klog.h"

static char buf[KLOG_SIZE + 64];
static const char pat[] = "0123456789\n";     /* 11 bytes; 16384 % 11 != 0 */

static void put(const char *s) { while (*s) klog_putc(*s++); }

static volatile int stop;
static void *writer(void *arg) {
    (void)arg;
    for (uint64_t i = 0; !stop; i++) klog_putc(pat[i % 11]);
    return 0;
}

int main(void) {
    int whole = -1;
    klog_reset();
    CHECK(klog_head() == 0);
    CHECK(klog_read(0, buf, sizeof buf, &whole) == 0 && whole == 1);

    put("hello\nworld\n");
    CHECK(klog_head() == 12);
    size_t n = klog_read(klog_head(), buf, sizeof buf, &whole);
    CHECK(n == 12 && !memcmp(buf, "hello\nworld\n", 12) && whole == 1);
    n = klog_read(6, buf, sizeof buf, &whole);             /* a mark in the past */
    CHECK(n == 6 && !memcmp(buf, "hello\n", 6) && whole == 1);
    n = klog_read(klog_head(), buf, 5, &whole);             /* the newest 5 */
    CHECK(n == 5 && !memcmp(buf, "orld\n", 5) && whole == 0);
    n = klog_read(1000, buf, sizeof buf, &whole);           /* past the head: clamped */
    CHECK(n == 12);

    /* Wrap around: only the newest KLOG_SIZE bytes remain. */
    klog_reset();
    for (uint64_t i = 0; i < 3 * KLOG_SIZE + 7; i++) klog_putc(pat[i % 11]);
    uint64_t h = klog_head();
    n = klog_read(h, buf, sizeof buf, &whole);
    CHECK(n == KLOG_SIZE && whole == 0);
    int bad = 0;
    for (size_t i = 0; i < n; i++) bad += buf[i] != pat[(h - n + i) % 11];
    CHECK(bad == 0);
    /* A mark whose bytes were overwritten since gives nothing, and isn't
     * "whole" even when it was near the very start. */
    whole = -1;
    CHECK(klog_read(h - KLOG_SIZE - 10, buf, sizeof buf, &whole) == 0 && whole == 0);
    whole = -1;
    CHECK(klog_read(100, buf, sizeof buf, &whole) == 0 && whole == 0);
    /* A mark still inside the ring gives what's left of it. */
    n = klog_read(h - 100, buf, sizeof buf, &whole);
    CHECK(n == KLOG_SIZE - 100);
    bad = 0;
    for (size_t i = 0; i < n; i++) bad += buf[i] != pat[(h - 100 - n + i) % 11];
    CHECK(bad == 0);

    /* A writer racing the reader: every copy is a slice of the pattern, but
     * for the newest byte (its write may still be in flight). */
    klog_reset();
    pthread_t t;
    pthread_create(&t, 0, writer, 0);
    int reads = 0, torn = 0;
    while (reads < 3000) {
        uint64_t end = klog_head();
        n = klog_read(end, buf, sizeof buf, &whole);
        if (!n) continue;
        reads++;
        for (size_t i = 0; i + 1 < n; i++)
            if (buf[i] != pat[(end - n + i) % 11]) { torn++; break; }
    }
    stop = 1;
    pthread_join(t, 0);
    CHECK(torn == 0);
    printf("test_klog: %d racing reads, %d torn\n", reads, torn);
    CHECK_DONE("test_klog");
}
