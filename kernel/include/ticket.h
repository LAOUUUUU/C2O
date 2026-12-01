/* Ticket lock core: take a number, wait until it's served. FIFO, so no CPU
 * waits forever while others keep taking the lock. Pure C11 atomics (our
 * own code), shared by the kernel's spinlock and the host tests. */
#ifndef C2O_TICKET_H
#define C2O_TICKET_H
#include <stdint.h>

struct ticket {
    uint16_t owner;   /* the number being served */
    uint16_t next;    /* the next number to hand out */
};

static inline uint16_t ticket_take(struct ticket *t) {
    return __atomic_fetch_add(&t->next, 1, __ATOMIC_RELAXED);
}

/* Acquire: once true, the previous holder's writes are visible. */
static inline int ticket_is_mine(struct ticket *t, uint16_t me) {
    return __atomic_load_n(&t->owner, __ATOMIC_ACQUIRE) == me;
}

/* Only the holder writes owner, so a plain read is enough before the
 * release store. */
static inline void ticket_release(struct ticket *t) {
    __atomic_store_n(&t->owner, (uint16_t)(t->owner + 1), __ATOMIC_RELEASE);
}

static inline int ticket_locked(struct ticket *t) {
    return __atomic_load_n(&t->owner, __ATOMIC_RELAXED) != __atomic_load_n(&t->next, __ATOMIC_RELAXED);
}
#endif
