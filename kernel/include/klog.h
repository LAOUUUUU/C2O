/* The kernel log ring: the last KLOG_SIZE bytes of kprintf output, so a
 * panic report can carry the lines before the panic. Our own code.
 *
 * Writers never block (one atomic add per byte). The reader takes no lock
 * either, so the panic path can read it while another CPU, stopped in the
 * middle of a kprintf or holding the console lock, can't help. */
#ifndef C2O_KLOG_H
#define C2O_KLOG_H
#include <stddef.h>
#include <stdint.h>

#define KLOG_SIZE 16384u            /* a power of two */

void klog_putc(char c);
uint64_t klog_head(void);           /* bytes written since boot */

/* Copy the bytes written before `end` (an earlier klog_head()), oldest
 * first: at most max, at most what the ring still holds. *whole is set to
 * 1 if the copy starts at the first byte ever written. A byte another CPU
 * overwrote while we copied is dropped from the front; a byte whose write
 * was still in flight at `end` may be stale. Returns the count. */
size_t klog_read(uint64_t end, char *dst, size_t max, int *whole);

#ifndef C2O_KERNEL
void klog_reset(void);              /* host tests only */
#endif
#endif
