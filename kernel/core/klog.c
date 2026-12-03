/* Kernel log ring. Our own code.
 *
 * `head` counts every byte ever written; byte i lives in ring[i % KLOG_SIZE].
 * A writer reserves its slot with one atomic add, then stores the byte, so
 * writers on several CPUs (or the panicking CPU next to a CPU that hasn't
 * stopped yet) never lose their place and never wait. The reader copies
 * without a lock and then rereads head: anything a writer could have
 * reached in the meantime is dropped from the front of the copy. */
#include "klog.h"

static char ring[KLOG_SIZE];
static uint64_t head;

_Static_assert((KLOG_SIZE & (KLOG_SIZE - 1)) == 0, "KLOG_SIZE must be a power of two");

void klog_putc(char c) {
    uint64_t p = __atomic_fetch_add(&head, 1, __ATOMIC_RELAXED);
    __atomic_store_n(&ring[p & (KLOG_SIZE - 1)], c, __ATOMIC_RELEASE);
}

uint64_t klog_head(void) { return __atomic_load_n(&head, __ATOMIC_ACQUIRE); }

size_t klog_read(uint64_t end, char *dst, size_t max, int *whole) {
    uint64_t now = klog_head();
    if (end > now) end = now;
    uint64_t span = end < KLOG_SIZE ? end : KLOG_SIZE;
    if (span > max) span = max;
    uint64_t start = end - span;
    for (uint64_t i = 0; i < span; i++)
        dst[i] = __atomic_load_n(&ring[(start + i) & (KLOG_SIZE - 1)], __ATOMIC_ACQUIRE);
    /* Slots below after - KLOG_SIZE may have been rewritten while we copied. */
    uint64_t after = klog_head();
    uint64_t drop = 0;
    if (after > KLOG_SIZE && after - KLOG_SIZE > start) drop = after - KLOG_SIZE - start;
    if (drop > span) drop = span;
    for (uint64_t i = drop; i < span; i++) dst[i - drop] = dst[i];
    if (whole) *whole = start == 0 && drop == 0;
    return (size_t)(span - drop);
}

#ifndef C2O_KERNEL
void klog_reset(void) { __atomic_store_n(&head, 0, __ATOMIC_RELEASE); }
#endif
