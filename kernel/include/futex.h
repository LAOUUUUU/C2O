/* Waits on user addresses (K9, kernel/core/futex.c): a thread sleeps while
 * a value in its process's memory still holds what it expects, until
 * another thread of the process wakes that address, a timeout or a
 * signal. Private to a process (shared ones come with shared memory). */
#ifndef C2O_FUTEX_H
#define C2O_FUTEX_H
#include <stdint.h>

struct process;

/* 0 (woken; possibly early: re-check), C2O_EAGAIN (the value differed),
 * C2O_ETIMEDOUT, C2O_EINTR, C2O_EFAULT, C2O_EINVAL (size not 1, 2, 4 or 8,
 * addr not aligned to it or not a user address). timeout_ns:
 * C2O_FUTEX_FOREVER, or 0 to only compare. */
int futex_wait(struct process *p, uint64_t addr, uint64_t expected, unsigned size, uint64_t timeout_ns);
/* Wake at most n threads of p waiting on addr: how many (n < 0: C2O_EINVAL). */
int futex_wake(struct process *p, uint64_t addr, long n);
/* K11b: for wait_many. 1 if the value at addr isn't expected, 0 if it is,
 * or C2O_EFAULT/C2O_EINVAL as above. */
int futex_differs(struct process *p, uint64_t addr, uint64_t expected, unsigned size);
struct waitq;
struct waitq *futex_queue(struct process *p, uint64_t addr);   /* keyed by {p, addr} */
#endif
