/* Per-CPU data. Each CPU's struct cpu sits at the top of its exception
 * stack slot (see the linker script's .stacks), and TPIDR_EL1 points at it:
 * this_cpu() is one register read, and the exception stack grows down from
 * the struct. */
#ifndef C2O_PERCPU_H
#define C2O_PERCPU_H
#include <stdint.h>
#include "lockrank.h"
#include "runq.h"
#ifdef __cplusplus
extern "C" {
#endif

#define MAX_CPUS 8                 /* matches the linker script's .stacks */
#define STACK_SLOT 0x8000ull       /* every kernel stack: 16 KiB guard + 16 KiB stack */
#define STACK_SIZE 0x4000ull
#define CPU_AREA 1024              /* bytes reserved for struct cpu at the slot top */

struct thread;

struct cpu {
    struct lockrank ranks;         /* locks this CPU holds (spinlock.c) */
    struct thread *current;
    struct thread *idle;
    uint32_t id;                   /* 0 = boot CPU */
    uint64_t mpidr;                /* affinity bits only */
    volatile uint32_t online;
    volatile uint32_t need_resched;
    uint32_t slice;                /* ticks left for current */
    uintptr_t gicr;                /* this CPU's GIC redistributor */
    uint64_t next_deadline;        /* timer: the next tick */
    struct urgent_budget ub;       /* K11b, with the two below under sched_lock: urgent time used here */
    uint64_t urgent_since;         /* current is urgent, and charged up to here; 0 = it isn't */
    uint64_t budget_at;            /* when to look again: the budget ends, or comes back; 0 = no need */
    uint64_t wake_at;              /* K11b: a sleeper this CPU's timer is armed for, 0 = none (under sched_lock) */
    volatile uint64_t timer_irqs;
    volatile uint64_t switches;    /* context switches */
    volatile uint64_t ipis;        /* wake-up IPIs received */
};

_Static_assert(sizeof(struct cpu) <= CPU_AREA, "struct cpu must fit CPU_AREA");

/* Interrupts must be masked, or the caller must not care about moving to
 * another CPU right after: the value can be stale once preemption runs. */
static inline struct cpu *this_cpu(void) {
    struct cpu *c;
    __asm__ volatile("mrs %0, tpidr_el1" : "=r"(c));
    return c;
}

struct cpu *cpu_by_id(unsigned id);     /* any slot, online or not */
unsigned cpus_online(void);
int cpu_id(void);                       /* this CPU's id (interrupts masked inside) */

#ifdef __cplusplus
}
#endif
#endif
