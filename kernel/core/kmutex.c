/* Sleeping locks (kmutex.h) on top of wait queues. Our own code. */
#include "kernel.h"
#include "kmutex.h"
#include "percpu.h"
#include "thread.h"

void kmutex_lock(struct kmutex *m) {
    uint64_t daif;
    __asm__ volatile("mrs %0, daif\n msr daifset, #2" : "=r"(daif) : : "memory");
    unsigned held = this_cpu()->ranks.n;
    __asm__ volatile("msr daif, %0" : : "r"(daif) : "memory");
    if (held) panic("kmutex %s taken while holding %u spinlock(s)", m->name, held);
    struct thread *me = thread_current();
    if (m->owner == me) panic("kmutex %s taken twice by %s", m->name, me->name);
    if (__atomic_exchange_n(&m->locked, 1, __ATOMIC_ACQUIRE)) {
        /* Count ourselves in before the re-check, so an unlock that
         * releases between the check and the wait sees us and wakes. */
        __atomic_fetch_add(&m->waiters, 1, __ATOMIC_SEQ_CST);
        for (;;) {
            uint32_t seq = waitq_seq(&m->q);
            if (!__atomic_exchange_n(&m->locked, 1, __ATOMIC_SEQ_CST)) break;
            waitq_wait(&m->q, seq);
        }
        __atomic_fetch_sub(&m->waiters, 1, __ATOMIC_RELAXED);
    }
    m->owner = me;
}

void kmutex_unlock(struct kmutex *m) {
    if (m->owner != thread_current()) panic("kmutex %s released by a thread that doesn't hold it", m->name);
    m->owner = 0;
    __atomic_store_n(&m->locked, 0, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&m->waiters, __ATOMIC_SEQ_CST)) waitq_wake_all(&m->q);
}

int kmutex_held(const struct kmutex *m) { return m->locked && m->owner == thread_current(); }
