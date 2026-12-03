/* Spinlocks: ticket locks (ticket.h) that mask interrupts while held and
 * check lock ranks (lockrank.h) on every acquire: taking a lock whose rank
 * isn't above every lock this CPU holds panics with both names. Hold times
 * must be short: a waiter spins. */
#ifndef C2O_SPINLOCK_H
#define C2O_SPINLOCK_H
#include <stdint.h>
#include "ticket.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Ranks, lowest first: a path may only nest a higher rank inside a lower. */
enum {
    LOCK_RANK_TEST_LOW = 1,     /* c2o.test=lock-order */
    LOCK_RANK_TEST_HIGH = 2,
    LOCK_RANK_SMP_TEST = 5,     /* c2o.test=smp-lock */
    LOCK_RANK_IRQ = 10,         /* the handler table */
    LOCK_RANK_PROC = 20,        /* process slots, pids, ASIDs */
    LOCK_RANK_REGISTRY = 25,    /* binfmt + personality tables, owners, use counts (K7) */
    LOCK_RANK_VM = 30,          /* kernel page tables, stack slots, ioremap */
    LOCK_RANK_KMALLOC = 35,     /* the kernel heap's class lists */
    LOCK_RANK_BCACHE = 38,      /* disk lane D3: a buffer cache's table (no allocation under it; wakes inside) */
    LOCK_RANK_PMM = 40,         /* page allocator */
    LOCK_RANK_SHM = 42,         /* K11a: the shared-memory object table and limits; nests nothing */
    LOCK_RANK_CHAN = 43,        /* K11b: channel queues; wakes (sched 50) inside */
    LOCK_RANK_SCHED = 50,       /* run queue, sleep queue, thread states */
    LOCK_RANK_GIC = 60,         /* distributor/redistributor read-modify-writes */
    LOCK_RANK_RANDOM = 65,      /* K10: the random pool and generator; inside virtio 45, holds only the console */
    LOCK_RANK_CONSOLE_IN = 70,  /* the console's line discipline (tty.c) */
    LOCK_RANK_CONSOLE_OUT = 250 /* kprintf: may print while holding anything */
};

struct spinlock {
    struct ticket t;
    uint8_t rank;
    volatile int16_t cpu;       /* holder, -1 if free (for reports) */
    const char *name;
};

#define SPINLOCK_INIT(nm, rk) { { 0, 0 }, (rk), -1, (nm) }

/* Mask IRQs and FIQs, check the rank, take the lock. Returns the DAIF value
 * to give back to spin_unlock_irqrestore. */
uint64_t spin_lock_irqsave(struct spinlock *l);
void spin_unlock_irqrestore(struct spinlock *l, uint64_t daif);
/* Release without touching DAIF (the scheduler hands its lock across a
 * context switch). */
void spin_unlock_only(struct spinlock *l);
int spin_held_here(const struct spinlock *l);   /* by this CPU */

#ifdef __cplusplus
}
#endif
#endif
