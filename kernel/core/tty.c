/* The console as a terminal (tty.h). Our own code.
 *
 * console_input runs in the UART's interrupt handler: it edits the line
 * under tty_lock, echoes outside it, and wakes readers when something
 * became readable. Readers use the wait queue's count to never miss that
 * wakeup (thread.h).
 *
 * A read takes the line out of the line discipline, then copies it to the
 * reader (K9: always a kernel buffer; the system call layer asks only for
 * as many bytes as the user buffer can take). A blocked reader is woken by
 * a signal or a kill (C2O_EINTR, K9). */
#include "c2o_abi.h"
#include "kernel.h"
#include "ldisc.h"
#include "spinlock.h"
#include "thread.h"
#include "tty.h"

static struct spinlock tty_lock = SPINLOCK_INIT("tty", LOCK_RANK_CONSOLE_IN);
static struct ldisc ld;
static struct waitq readers = WAITQ_INIT;

void console_input(char c) {
    char out[LDISC_ECHO_MAX];
    size_t n;
    uint64_t f = spin_lock_irqsave(&tty_lock);
    int ready = ldisc_input(&ld, c, out, &n);
    spin_unlock_irqrestore(&tty_lock, f);
    if (n) console_write(out, n);
    if (ready) waitq_wake_all(&readers);
}

long tty_read(const struct iobuf *io, size_t n) {
    char buf[LDISC_LINE];
    if (!n) return 0;
    if (n > sizeof buf) n = sizeof buf;
    if (io_check(io, n, 1)) return C2O_EFAULT;
    for (;;) {
        uint32_t seq = waitq_seq(&readers);
        uint64_t f = spin_lock_irqsave(&tty_lock);
        long r = ldisc_read(&ld, buf, n);
        spin_unlock_irqrestore(&tty_lock, f);
        if (r >= 0) {
            if (r && io_out(io, 0, buf, (size_t)r)) return C2O_EFAULT;
            return r;
        }
        if (waitq_wait_intr(&readers, seq) == SCHED_INTR) return C2O_EINTR;
    }
}

long tty_write(const struct iobuf *io, size_t n) {
    char chunk[256];
    if (io_check(io, n, 0)) return C2O_EFAULT;
    for (size_t done = 0; done < n;) {
        size_t k = n - done < sizeof chunk ? n - done : sizeof chunk;
        if (io_in(io, done, chunk, k)) return done ? (long)done : C2O_EFAULT;
        console_write(chunk, k);
        done += k;
    }
    return (long)n;
}

unsigned tty_ready(struct waitq **q) {
    *q = &readers;
    uint64_t f = spin_lock_irqsave(&tty_lock);
    int r = ldisc_ready(&ld);
    spin_unlock_irqrestore(&tty_lock, f);
    return C2O_WAIT_WRITE | (r ? C2O_WAIT_READ : 0);
}
