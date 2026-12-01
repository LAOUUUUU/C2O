/* Lock ranks: every lock has a rank, and a CPU may only take a lock whose
 * rank is higher than every lock it already holds. Two code paths can then
 * never take the same two locks in opposite orders (a deadlock). Checked
 * at runtime on every acquire. Pure bookkeeping; spinlock.c uses it per CPU. */
#ifndef C2O_LOCKRANK_H
#define C2O_LOCKRANK_H
#include <stdint.h>

#define LOCKRANK_DEPTH 8

struct lockrank {
    uint8_t n;                          /* locks held */
    uint8_t rank[LOCKRANK_DEPTH];       /* strictly increasing */
    const void *lock[LOCKRANK_DEPTH];
};

/* 0: recorded. -1: order violation (rank not above the highest held, which
 * includes taking a held lock again); *conflict = index of the held entry
 * in the way. -2: too many locks held. Nothing is recorded on failure. */
int lockrank_acquire(struct lockrank *s, uint8_t rank, const void *lock, int *conflict);
/* 0, or -1 if this lock isn't held. Any order. */
int lockrank_release(struct lockrank *s, const void *lock);
/* Highest rank held, 0 if none. */
uint8_t lockrank_highest(const struct lockrank *s);
#endif
