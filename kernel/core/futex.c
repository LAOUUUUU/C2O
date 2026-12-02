/* Waits on user addresses (futex.h). Our own code.
 *
 * 64 buckets, each a wait queue (an eventcount, thread.h); a waiter is
 * keyed by (process, address). The waiter reads the bucket's count before
 * it reads the user value, so a wake that comes between the read and the
 * sleep moves the count and the sleep doesn't happen. A wake for another
 * address of the same bucket moves the count too, so a wait can end early
 * with 0: callers re-check their condition (as WaitOnAddress callers do). */
#include "c2o_abi.h"
#include "futex.h"
#include "kernel.h"
#include "process.h"
#include "thread.h"
#include "uaccess.h"

#define BUCKETS 64

static struct waitq buckets[BUCKETS];

static struct waitq *bucket(const struct process *p, uint64_t addr) {
    uint64_t h = ((uint64_t)(uintptr_t)p >> 4) ^ (addr >> 2);
    h ^= h >> 17;
    h *= 0x9e3779b97f4a7c15ull;
    return &buckets[h >> 58];
}

struct waitq *futex_queue(struct process *p, uint64_t addr) { return bucket(p, addr); }

int futex_differs(struct process *p, uint64_t addr, uint64_t expected, unsigned size) {
    if ((size != 1 && size != 2 && size != 4 && size != 8) || addr % size || addr >= USER_TOP) return C2O_EINVAL;
    uint64_t v = 0, mask = size == 8 ? ~0ull : (1ull << (8 * size)) - 1;
    if (copy_from_user(&p->vm.pt, &v, addr, size)) return C2O_EFAULT;   /* little-endian: the low bytes */
    return v != (expected & mask);
}

int futex_wait(struct process *p, uint64_t addr, uint64_t expected, unsigned size, uint64_t timeout_ns) {
    struct waitq *q = bucket(p, addr);
    uint32_t seq = waitq_seq(q);
    int d = futex_differs(p, addr, expected, size);
    if (d) return d < 0 ? d : C2O_EAGAIN;
    if (!timeout_ns) return C2O_ETIMEDOUT;
    uint64_t deadline = timeout_ns == C2O_FUTEX_FOREVER ? 0 : sched_deadline_ns(timeout_ns);
    if (deadline == ~0ull) deadline = 0;   /* too far to tell from forever */
    struct thread *t = thread_current();
    t->wkey[0] = (uint64_t)(uintptr_t)p;
    t->wkey[1] = addr;
    int r = sched_block(q, seq, deadline, 1);
    t->wkey[0] = t->wkey[1] = 0;
    return r == SCHED_TIMEOUT ? C2O_ETIMEDOUT : r == SCHED_INTR ? C2O_EINTR : 0;
}

int futex_wake(struct process *p, uint64_t addr, long n) {
    if (n < 0) return C2O_EINVAL;
    if (n > 0x7fffffff) n = 0x7fffffff;
    return waitq_wake_key(bucket(p, addr), (uint64_t)(uintptr_t)p, addr, (int)n);
}
