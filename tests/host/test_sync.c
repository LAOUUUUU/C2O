/* Host tests for the SMP building blocks: the ticket lock core (ticket.h),
 * lock-rank bookkeeping (lockrank.c) and the GICv3 SGI register value
 * (gic_sgi.h). Our own code. */
#include "check.h"
#include <pthread.h>
#include <stdint.h>
#include "gic_sgi.h"
#include "lockrank.h"
#include "ticket.h"

#define THREADS 4
#define ROUNDS 200000

static struct ticket lock;
static volatile uint64_t shared;   /* plain read-modify-write: only the lock protects it */

static void *hammer(void *arg) {
    (void)arg;
    for (int i = 0; i < ROUNDS; i++) {
        uint16_t me = ticket_take(&lock);
        while (!ticket_is_mine(&lock, me)) {}
        shared = shared + 1;
        ticket_release(&lock);
    }
    return 0;
}

/* Tickets are served in the order they were taken (FIFO fairness). */
static void fifo_check(void) {
    struct ticket t = {0, 0};
    uint16_t a = ticket_take(&t), b = ticket_take(&t), c = ticket_take(&t);
    CHECK(ticket_is_mine(&t, a) && !ticket_is_mine(&t, b) && !ticket_is_mine(&t, c));
    ticket_release(&t);
    CHECK(!ticket_is_mine(&t, a) && ticket_is_mine(&t, b) && !ticket_is_mine(&t, c));
    ticket_release(&t);
    CHECK(ticket_is_mine(&t, c));
    ticket_release(&t);
    CHECK(!ticket_locked(&t));
    /* The 16-bit counters wrap without breaking the order. */
    struct ticket w = {0xfffe, 0xfffe};
    uint16_t x = ticket_take(&w), y = ticket_take(&w), z = ticket_take(&w);
    CHECK(x == 0xfffe && y == 0xffff && z == 0);
    CHECK(ticket_locked(&w) && ticket_is_mine(&w, x));
    ticket_release(&w);
    ticket_release(&w);
    CHECK(ticket_is_mine(&w, z));
    ticket_release(&w);
    CHECK(!ticket_locked(&w));
}

static void rank_check(void) {
    struct lockrank s = {0};
    int lk[10], conflict = -1;
    CHECK(lockrank_acquire(&s, 10, &lk[0], &conflict) == 0);
    CHECK(lockrank_acquire(&s, 20, &lk[1], &conflict) == 0);
    /* Lower or equal rank while holding a higher one: violation, nothing
     * recorded, and the blocking entry is reported. */
    CHECK(lockrank_acquire(&s, 15, &lk[2], &conflict) == -1 && conflict == 1);
    CHECK(lockrank_acquire(&s, 20, &lk[3], &conflict) == -1 && conflict == 1);
    CHECK(lockrank_acquire(&s, 20, &lk[1], &conflict) == -1);   /* recursion */
    CHECK(s.n == 2);
    CHECK(lockrank_acquire(&s, 30, &lk[4], &conflict) == 0);
    /* Out-of-order release is fine; the order rule follows what's left. */
    CHECK(lockrank_release(&s, &lk[1]) == 0);
    CHECK(s.n == 2 && s.rank[0] == 10 && s.rank[1] == 30);
    CHECK(lockrank_release(&s, &lk[1]) == -1);                  /* not held */
    CHECK(lockrank_acquire(&s, 25, &lk[5], &conflict) == -1 && conflict == 1);
    CHECK(lockrank_release(&s, &lk[4]) == 0);
    CHECK(lockrank_acquire(&s, 25, &lk[5], &conflict) == 0);
    CHECK(lockrank_highest(&s) == 25);
    CHECK(lockrank_release(&s, &lk[5]) == 0 && lockrank_release(&s, &lk[0]) == 0);
    CHECK(s.n == 0 && lockrank_highest(&s) == 0);
    /* Too deep is reported, not overflowed. */
    for (int i = 0; i < LOCKRANK_DEPTH; i++)
        CHECK(lockrank_acquire(&s, (uint8_t)(i + 1), &lk[i % 10], &conflict) == 0);
    CHECK(lockrank_acquire(&s, 200, &lk[9], &conflict) == -2);
    CHECK(s.n == LOCKRANK_DEPTH);
}

static void sgi_check(void) {
    /* MPIDR Aff3 0x01, Aff2 0x02, Aff1 0x03, Aff0 5; INTID 1. */
    uint64_t mpidr = 0x0000000181020305ull;
    uint64_t want = (1ull << 48) | (2ull << 32) | (3ull << 16) | (1ull << 24) | (1u << 5);
    CHECK(gic_sgi1r_value(mpidr, 1) == want);
    CHECK(gic_sgi1r_value(0x80000000ull, 15) == ((15ull << 24) | 1));   /* cpu 0, U/MT bits ignored */
    CHECK(gic_sgi1r_value(0x10, 1) == 0);                   /* Aff0 16: needs range selector */
    CHECK(gic_sgi1r_value(3, 16) == 0);                     /* INTID 16 isn't an SGI */
    CHECK(gic_sgi1r_others(2) == ((1ull << 40) | (2ull << 24)));
}

int main(void) {
    pthread_t t[THREADS];
    for (int i = 0; i < THREADS; i++) pthread_create(&t[i], 0, hammer, 0);
    for (int i = 0; i < THREADS; i++) pthread_join(t[i], 0);
    CHECK(shared == (uint64_t)THREADS * ROUNDS);
    CHECK(!ticket_locked(&lock));
    fifo_check();
    rank_check();
    sgi_check();
    CHECK_DONE("sync");
}
