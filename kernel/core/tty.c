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
 * a signal or a kill (C2O_EINTR, K9).
 *
 * Ctrl-C ends the program in front (the shell says which: the console's
 * TTY_FOREGROUND devctl), and with it the lines typed at it that it never
 * read. With no program in front it only clears the line. */
#include "c2o_abi.h"
#include "kernel.h"
#include "ldisc.h"
#include "process.h"
#include "signal.h"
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
    if (ready & LDISC_READY) waitq_wake_all(&readers);
    if ((ready & LDISC_INTR) && signal_foreground_live()) {
        f = spin_lock_irqsave(&tty_lock);        /* first, so a program that catches INT reads nothing stale */
        ldisc_flush(&ld);
        spin_unlock_irqrestore(&tty_lock, f);
        signal_foreground_interrupt();
    }
}

long tty_devctl(uint32_t op, const struct iobuf *io, uint64_t len) {
    int32_t pid;
    if (op != C2O_DEVCTL_TTY_FOREGROUND) return C2O_ENOSYS;
    if (len != sizeof pid) return C2O_EINVAL;
    if (io_check(io, len, 0) || io_in(io, 0, &pid, sizeof pid)) return C2O_EFAULT;
    return signal_foreground_set(process_current(), pid);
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
