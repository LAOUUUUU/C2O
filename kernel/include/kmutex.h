/* Sleeping locks (K6): a thread that finds the lock taken blocks on a wait
 * queue instead of spinning, so it may be held across long work (copying a
 * file to user memory). Only threads may take one, never while holding a
 * spinlock (that panics). Not recursive. The host tests link stubs. */
#ifndef C2O_KMUTEX_H
#define C2O_KMUTEX_H
#include <stdint.h>
#ifdef C2O_KERNEL
#include "thread.h"
struct kmutex {
    volatile int locked;
    volatile int waiters;      /* threads between their check and waking: unlock skips the wakeup at 0 */
    struct thread *owner;
    struct waitq q;
    const char *name;
};
#define KMUTEX_INIT(nm) { 0, 0, 0, WAITQ_INIT, (nm) }
#else
struct kmutex { int locked; const char *name; };
#define KMUTEX_INIT(nm) { 0, (nm) }
#endif
void kmutex_lock(struct kmutex *m);
void kmutex_unlock(struct kmutex *m);
int kmutex_held(const struct kmutex *m);   /* by the calling thread */
#endif
