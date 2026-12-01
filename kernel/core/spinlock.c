/* Spinlocks (see spinlock.h). Our own code. */
#include "kernel.h"
#include "percpu.h"
#include "spinlock.h"
#include "timer.h"

#define STUCK_SECONDS 10   /* a lock held this long is a bug: report it */

uint64_t spin_lock_irqsave(struct spinlock *l) {
    uint64_t daif;
    __asm__ volatile("mrs %0, daif\n msr daifset, #3" : "=r"(daif) : : "memory");
    struct cpu *c = this_cpu();
    int conflict;
    int r = lockrank_acquire(&c->ranks, l->rank, l, &conflict);
    if (r == -1) {
        const struct spinlock *held = c->ranks.lock[conflict];
        panic("lock order violation: cpu %u takes %s (rank %u) while holding %s (rank %u)",
              c->id, l->name, l->rank, held->name, held->rank);
    }
    if (r == -2) panic("cpu %u holds too many locks taking %s", c->id, l->name);
    uint16_t me = ticket_take(&l->t);
    uint64_t start = 0;
    for (uint32_t spins = 1; !ticket_is_mine(&l->t, me); spins++) {
        __asm__ volatile("yield");
        if (spins % 4096) continue;
        if (!start) start = counter_now();
        else if (counter_now() - start > STUCK_SECONDS * counter_freq())
            panic("cpu %u stuck on lock %s held by cpu %d", c->id, l->name, l->cpu);
    }
    l->cpu = (int16_t)c->id;
    return daif;
}

void spin_unlock_only(struct spinlock *l) {
    struct cpu *c = this_cpu();
    if (l->cpu != (int16_t)c->id || lockrank_release(&c->ranks, l))
        panic("cpu %u releases %s, which it doesn't hold", c->id, l->name);
    l->cpu = -1;
    ticket_release(&l->t);
}

void spin_unlock_irqrestore(struct spinlock *l, uint64_t daif) {
    spin_unlock_only(l);
    __asm__ volatile("msr daif, %0" : : "r"(daif) : "memory");
}

int spin_held_here(const struct spinlock *l) {
    return l->cpu == (int16_t)this_cpu()->id && l->t.owner != l->t.next;
}
