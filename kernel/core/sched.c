/* Kernel threads and the scheduler (see thread.h). Our own code.
 *
 * One lock (sched_lock) guards the run queue, the sleep queue and every
 * thread's state. A context switch happens with it held: the thread that
 * switches in releases it. So no other CPU can pick a thread up until the
 * CPU leaving it is off its stack. */
#include "irq.h"
#include "kernel.h"
#include "percpu.h"
#include "process.h"
#include "spinlock.h"
#include "sysreg.h"
#include "thread.h"
#include "timer.h"
#include "uthread.h"
#include "vm.h"

#define URGENT_WINDOW_MS 16

#define container_of(p, type, member) ((type *)((char *)(p) - __builtin_offsetof(type, member)))

void cpu_switch(struct context *from, struct context *to);
void thread_entry(void);
__attribute__((noreturn)) void thread_start(struct thread *t);

static struct spinlock sched_lock = SPINLOCK_INIT("sched", LOCK_RANK_SCHED);
static struct runq rq[2];               /* by class: THREAD_NORMAL, THREAD_URGENT */
static struct sleepq sq;
static struct wakearm warm;             /* K11b: whose timer is armed for sq's first deadline */
static volatile uint32_t idle_mask;    /* CPUs waiting in the idle loop */
static int next_id = 1;
static int running;
static struct thread boot_thread;

int sched_running(void) { return __atomic_load_n(&running, __ATOMIC_ACQUIRE); }

struct thread *thread_current(void) {
    uint64_t daif;
    __asm__ volatile("mrs %0, daif\n msr daifset, #2" : "=r"(daif) : : "memory");
    struct thread *t = this_cpu()->current;
    __asm__ volatile("msr daif, %0" : : "r"(daif) : "memory");
    return t;
}

static void set_name(struct thread *t, const char *name) {
    size_t i = 0;
    for (; name[i] && i + 1 < sizeof t->name; i++) t->name[i] = name[i];
    t->name[i] = 0;
}

static uint64_t window(void) { return counter_freq() / 1000 * URGENT_WINDOW_MS; }

static int can_run(const struct thread *t, unsigned cpu) { return t->rq.pin < 0 || (unsigned)t->rq.pin == cpu; }

/* Urgent time c has left, counting the thread it runs. Lock held. */
static uint64_t left_now(const struct cpu *c, uint64_t now, uint64_t w) {
    struct urgent_budget b = c->ub;
    if (c->urgent_since && c->urgent_since < now) ub_charge(&b, w, c->urgent_since, now);
    return ub_left(&b, w, now);
}

static void make_look(struct cpu *c) {
    c->need_resched = 1;
    irq_send_ipi(c->id, SGI_WAKE);                     /* also to this CPU: taken once interrupts are on */
}

/* t is in its queue and no CPU was told. Urgent: make a CPU that runs a
 * normal thread look again, best one with urgent time left. Normal: make
 * one look whose urgent thread has had its share (or isn't being timed,
 * as nobody was waiting). Lock held. */
static void preempt_for(const struct thread *t) {
    unsigned self = this_cpu()->id, idle = 0;
    uint64_t now = counter_now(), w = window();
    struct cpu *best = 0;
    uint64_t best_left = 0;
    for (unsigned i = 0; i < MAX_CPUS; i++) {
        struct cpu *c = cpu_by_id(i);
        if (!c->online || !c->current || !can_run(t, i)) continue;
        if (c->current == c->idle) {                   /* about to look: this CPU, or one already told */
            if (i == self) c->need_resched = 1;
            idle++;
            continue;
        }
        uint64_t left = left_now(c, now, w);
        if (t->cls == THREAD_NORMAL) {
            if (c->current->cls == THREAD_URGENT && (!left || !c->budget_at)) best = c;
        } else if (c->current->cls == THREAD_NORMAL && (!best || (left && (!best_left || i == self)))) {
            best = c;
            best_left = left;
        }
    }
    /* Each idle CPU takes one; there may be more of them than that. */
    if (t->cls == THREAD_URGENT ? idle >= rq[THREAD_URGENT].count : idle != 0) return;
    if (best) make_look(best);                         /* none: its turn comes */
}

/* Tell an idle CPU there's work: 1 if one was told. Lock held. */
static int kick(struct thread *t) {
    unsigned self = this_cpu()->id;
    uint32_t idle = __atomic_load_n(&idle_mask, __ATOMIC_ACQUIRE);
    int target = -1;
    if (t->rq.pin >= 0) {
        if ((unsigned)t->rq.pin != self && (idle & (1u << t->rq.pin))) target = t->rq.pin;
    } else {
        for (unsigned i = 0; i < MAX_CPUS; i++)
            if (i != self && (idle & (1u << i))) { target = (int)i; break; }
    }
    if (target < 0) return 0;
    __atomic_and_fetch(&idle_mask, ~(1u << target), __ATOMIC_RELEASE);   /* one kick is enough */
    irq_send_ipi((unsigned)target, SGI_WAKE);
    return 1;
}

/* Lock held, after adding to the sleep queue: if the first deadline is
 * now earlier than any CPU's timer is armed for, arm this CPU's. */
static void arm_head(void) {
    struct cpu *c = this_cpu();
    if (wakearm_want(&warm, sleepq_next_deadline(&sq), (int)c->id, &c->wake_at)) timer_program();
}

static int urgent_running(void) {
    for (unsigned i = 0; i < MAX_CPUS; i++)
        if (cpu_by_id(i)->urgent_since) return 1;
    return 0;
}

static void make_ready(struct thread *t) {
    t->state = T_READY;
    runq_push(&rq[t->cls], &t->rq);
    if (!kick(t) && (t->cls == THREAD_URGENT || rq[THREAD_URGENT].count || urgent_running())) preempt_for(t);
}

/* Count the urgent thread running here up to now. Lock held. */
static void charge(struct cpu *c, uint64_t now) {
    if (!c->urgent_since) return;
    ub_charge(&c->ub, window(), c->urgent_since, now);
    c->urgent_since = now;
}

/* When this CPU, running t, must look at the queues between ticks: an
 * urgent thread's time ends, or comes back while one waits. Lock held. */
static void look_again(struct cpu *c, const struct thread *t, uint64_t now, uint64_t w, uint64_t left) {
    if (t->cls == THREAD_URGENT) c->budget_at = left ? now + left : 0;
    else c->budget_at = runq_has_for(&rq[THREAD_URGENT], (int)c->id) ? ub_end(&c->ub, w, now) : 0;
}

/* Pick the next thread for this CPU and switch to it. Lock held, IRQs
 * masked. A running thread goes to the back of the queue; one that is
 * sleeping, blocked or dead doesn't. Returns when the caller runs again. */
static void schedule_locked(void) {
    struct cpu *c = this_cpu();
    struct thread *cur = c->current;
    /* Switching away while holding another lock would leave it held. */
    if (c->ranks.n != 1 || c->ranks.lock[0] != &sched_lock)
        panic("thread %s switches holding %u locks (top: %s)", cur->name, c->ranks.n,
              ((const struct spinlock *)c->ranks.lock[c->ranks.n - 1])->name);
    if (cur->state == T_RUNNING && cur != c->idle) {
        cur->state = T_READY;
        runq_push(&rq[cur->cls], &cur->rq);
    }
    /* Urgent threads first while this CPU has urgent time left; after
     * that only if no normal thread wants it. */
    uint64_t now = counter_now(), w = window(), old_at = c->budget_at;
    charge(c, now);
    uint64_t left = ub_left(&c->ub, w, now);
    struct rq_node *n = left ? runq_pop_for(&rq[THREAD_URGENT], (int)c->id) : 0;
    if (!n) n = runq_pop_for(&rq[THREAD_NORMAL], (int)c->id);
    if (!n) n = runq_pop_for(&rq[THREAD_URGENT], (int)c->id);
    struct thread *next = n ? container_of(n, struct thread, rq) : c->idle;
    c->need_resched = 0;
    c->slice = SCHED_SLICE_TICKS;
    next->state = T_RUNNING;
    next->cpu = (int)c->id;
    c->urgent_since = next->cls == THREAD_URGENT ? now : 0;
    look_again(c, next, now, w, left);
    if (c->budget_at != old_at) timer_program();
    if (next == cur) return;
    c->current = next;
    c->switches = c->switches + 1;
    if (cur->proc || next->proc) proc_switch(cur, next);
    cpu_switch(&cur->ctx, &next->ctx);
}

void thread_start(struct thread *t) {
    spin_unlock_only(&sched_lock);     /* taken by whoever switched to us */
    irq_enable_local();
    thread_exit(t->fn(t->arg));
}

static void init_thread(struct thread *t, const char *name, int (*fn)(void *), void *arg, int pin,
                        uintptr_t top, int slot) {
    memset(t, 0, sizeof *t);
    set_name(t, name);
    t->fn = fn;
    t->arg = arg;
    t->rq.pin = pin;
    t->slot = slot;
    t->stack_top = top;
    t->stack_bottom = top - STACK_SIZE;
    t->ctx.sp = (uintptr_t)t;          /* the stack starts just below the struct */
    t->ctx.lr = (uintptr_t)thread_entry;
    t->ctx.x19_x28[0] = (uintptr_t)t;
    t->id = __atomic_fetch_add(&next_id, 1, __ATOMIC_RELAXED);
}

/* A fresh stack slot with the struct thread at its top. */
static struct thread *new_thread(const char *name, int (*fn)(void *), void *arg, int pin) {
    int slot;
    uintptr_t top = vm_stack_alloc(&slot);
    if (!top) return 0;
    struct thread *t = (struct thread *)((top - sizeof(struct thread)) & ~15ull);
    init_thread(t, name, fn, arg, pin, top, slot);
    return t;
}

struct thread *thread_create_proc(const char *name, int (*fn)(void *), void *arg, int cpu,
                                  struct process *proc, struct uthread *ut) {
    if (!sched_running() || !fn) return 0;
    if (cpu != THREAD_ANY_CPU && (cpu < 0 || cpu >= MAX_CPUS || !cpu_by_id((unsigned)cpu)->online))
        return 0;
    struct thread *t = new_thread(name, fn, arg, cpu);
    if (!t) return 0;
    if (proc) {
        t->proc = proc;
        t->ut = ut;
        if (ut) __atomic_store_n(&ut->t, t, __ATOMIC_RELEASE);   /* K9: before it can run */
        t->ctx.sp = (uintptr_t)THREAD_USER_FRAME(t);   /* kernel code stays below the EL0 frame */
    }
    uint64_t f = spin_lock_irqsave(&sched_lock);
    make_ready(t);
    spin_unlock_irqrestore(&sched_lock, f);
    return t;
}

struct thread *thread_create(const char *name, int (*fn)(void *), void *arg, int cpu) {
    return thread_create_proc(name, fn, arg, cpu, 0, 0);
}

void thread_exit(int code) {
    spin_lock_irqsave(&sched_lock);    /* never released here: the next thread does */
    struct thread *cur = this_cpu()->current;
    if (cur == this_cpu()->idle || cur == &boot_thread) panic("thread %s may not exit", cur->name);
    cur->exit_code = code;
    cur->state = T_DEAD;
    if (cur->joiner) make_ready(cur->joiner);
    schedule_locked();
    panic("dead thread %s ran again", cur->name);
}

int thread_join(struct thread *t, int *code) {
    uint64_t f = spin_lock_irqsave(&sched_lock);
    struct thread *cur = this_cpu()->current;
    if (!t || t == cur || (t->joiner && t->joiner != cur) || t->slot < 0) {
        spin_unlock_irqrestore(&sched_lock, f);
        return -1;
    }
    t->joiner = cur;
    while (t->state != T_DEAD) {
        cur->state = T_BLOCKED;
        schedule_locked();
        cur = this_cpu()->current;     /* we may be on another CPU now */
    }
    spin_unlock_irqrestore(&sched_lock, f);
    /* t switched away for good before the lock came back to us. */
    if (code) *code = t->exit_code;
    vm_stack_free(t->slot);
    return 0;
}

int thread_set_class(int cls) {
    uint64_t f = spin_lock_irqsave(&sched_lock);
    struct thread *t = this_cpu()->current;
    int old = t->cls;
    charge(this_cpu(), counter_now());
    t->cls = (uint8_t)(cls == THREAD_URGENT);
    this_cpu()->urgent_since = t->cls == THREAD_URGENT ? counter_now() : 0;
    make_look(this_cpu());                              /* the timer and the queues */
    spin_unlock_irqrestore(&sched_lock, f);
    return old;
}

void thread_yield(void) {
    uint64_t f = spin_lock_irqsave(&sched_lock);
    schedule_locked();
    spin_unlock_irqrestore(&sched_lock, f);
}

void thread_sleep_ms(uint64_t ms) {
    uint64_t until = counter_now() + ms * counter_freq() / 1000;
    uint64_t f = spin_lock_irqsave(&sched_lock);
    struct thread *cur = this_cpu()->current;
    if (cur == this_cpu()->idle) panic("the idle thread may not sleep");
    cur->state = T_SLEEPING;
    cur->timed = 1;
    sleepq_add(&sq, &cur->sl, until);
    arm_head();
    schedule_locked();
    spin_unlock_irqrestore(&sched_lock, f);
}

/* Lock held: take t off the wait queue it is on (a singly linked list). */
static void wq_unlink(struct thread *t) {
    struct waitq *q = t->wq_on;
    if (!q) return;
    for (struct thread **pp = &q->head; *pp; pp = &(*pp)->wq_next)
        if (*pp == t) {
            *pp = t->wq_next;
            break;
        }
    t->wq_next = 0;
    t->wq_on = 0;
}

/* Lock held: end t's block for reason why. */
static void unblock(struct thread *t, int why) {
    wq_unlink(t);
    if (t->timed) {
        sleepq_remove(&sq, &t->sl);
        t->timed = 0;
    }
    t->woke = (uint8_t)why;
    t->intr = 0;
    make_ready(t);
}

uint32_t waitq_seq(struct waitq *q) { return __atomic_load_n(&q->seq, __ATOMIC_ACQUIRE); }

int sched_block(struct waitq *q, uint32_t seq, uint64_t deadline, int intr) {
    uint64_t f = spin_lock_irqsave(&sched_lock);
    struct thread *cur = this_cpu()->current;
    if (cur == this_cpu()->idle) panic("the idle thread may not block");
    int r = SCHED_WOKEN;
    if (intr && cur->attn) {
        r = SCHED_INTR;
    } else if (q->seq == seq) {
        if (deadline && deadline <= counter_now()) {
            r = SCHED_TIMEOUT;
        } else {
            cur->state = T_BLOCKED;
            cur->wq_next = 0;                  /* at the tail: first come, first woken */
            struct thread **tail = &q->head;
            while (*tail) tail = &(*tail)->wq_next;
            *tail = cur;
            cur->wq_on = q;
            cur->intr = (uint8_t)(intr != 0);
            cur->woke = SCHED_WOKEN;
            if (deadline) {
                cur->timed = 1;
                sleepq_add(&sq, &cur->sl, deadline);
                arm_head();
            }
            schedule_locked();             /* back once woken, timed out or interrupted */
            cur = this_cpu()->current;
            r = cur->woke;
        }
    }
    spin_unlock_irqrestore(&sched_lock, f);
    return r;
}

void waitq_wait(struct waitq *q, uint32_t seq) { sched_block(q, seq, 0, 0); }

int waitq_wait_intr(struct waitq *q, uint32_t seq) { return sched_block(q, seq, 0, 1); }

int thread_sleep_intr(uint64_t ms) {
    uint64_t until = counter_now() + ms * counter_freq() / 1000;
    uint64_t f = spin_lock_irqsave(&sched_lock);
    struct thread *cur = this_cpu()->current;
    if (cur == this_cpu()->idle) panic("the idle thread may not sleep");
    int r = SCHED_INTR;
    if (!cur->attn) {
        cur->state = T_SLEEPING;
        cur->timed = 1;
        cur->intr = 1;
        cur->woke = SCHED_TIMEOUT;
        sleepq_add(&sq, &cur->sl, until);
        arm_head();
        schedule_locked();
        r = this_cpu()->current->woke;
    }
    spin_unlock_irqrestore(&sched_lock, f);
    return r;
}

static void wake_plain(struct waitq *q) {
    __atomic_store_n(&q->seq, q->seq + 1, __ATOMIC_RELEASE);
    while (q->head) unblock(q->head, SCHED_WOKEN);
}

/* Lock held. A watch's target has no watches of its own. */
static void wake_all_locked(struct waitq *q) {
    wake_plain(q);
    for (struct wq_watch *w = q->watch; w; w = w->next) wake_plain(w->to);
}

void waitq_watch(struct wq_watch *w, struct waitq *on, struct waitq *to) {
    uint64_t f = spin_lock_irqsave(&sched_lock);
    w->on = on;
    w->to = to;
    w->next = on->watch;
    on->watch = w;
    spin_unlock_irqrestore(&sched_lock, f);
}

void waitq_unwatch(struct wq_watch *w) {
    uint64_t f = spin_lock_irqsave(&sched_lock);
    if (w->on) {
        for (struct wq_watch **pp = &w->on->watch; *pp; pp = &(*pp)->next)
            if (*pp == w) {
                *pp = w->next;
                break;
            }
        w->on = 0;
    }
    spin_unlock_irqrestore(&sched_lock, f);
}

void waitq_wake_all(struct waitq *q) {
    uint64_t f = spin_lock_irqsave(&sched_lock);
    wake_all_locked(q);
    spin_unlock_irqrestore(&sched_lock, f);
}

void sched_timer_set(struct sched_timer *t, uint64_t deadline) {
    uint64_t f = spin_lock_irqsave(&sched_lock);
    if (t->queued) sleepq_remove(&sq, &t->sl);
    t->queued = deadline != ~0ull;
    t->sl.timer = 1;
    if (t->queued) {
        sleepq_add(&sq, &t->sl, deadline);
        arm_head();
    }
    spin_unlock_irqrestore(&sched_lock, f);
}

int waitq_wake_key(struct waitq *q, uint64_t k0, uint64_t k1, int n) {
    int woken = 0;
    uint64_t f = spin_lock_irqsave(&sched_lock);
    __atomic_store_n(&q->seq, q->seq + 1, __ATOMIC_RELEASE);
    struct thread *t = q->head;
    while (t && woken < n) {
        struct thread *next = t->wq_next;
        if (t->wkey[0] == k0 && t->wkey[1] == k1) {
            unblock(t, SCHED_WOKEN);
            woken++;
        }
        t = next;
    }
    for (struct wq_watch *w = q->watch; w; w = w->next)
        if (!w->keyed || (w->k0 == k0 && w->k1 == k1)) wake_plain(w->to);
    spin_unlock_irqrestore(&sched_lock, f);
    return woken;
}

void thread_interrupt(struct thread *t) {
    uint64_t f = spin_lock_irqsave(&sched_lock);
    t->attn = 1;
    if (t->intr && (t->state == T_BLOCKED || t->state == T_SLEEPING))
        unblock(t, SCHED_INTR);
    else if (t->state == T_RUNNING && (unsigned)t->cpu != this_cpu()->id)
        irq_send_ipi((unsigned)t->cpu, SGI_WAKE);   /* the interrupt brings it into the kernel */
    spin_unlock_irqrestore(&sched_lock, f);
}

uint64_t sched_deadline_ns(uint64_t ns) {
    if (ns == ~0ull) return ~0ull;
    uint64_t hz = counter_freq(), now = counter_now();
    uint64_t secs = ns / 1000000000ull, rest = ns % 1000000000ull;
    if (secs > (~0ull - now) / hz) return ~0ull;
    uint64_t d = now + secs * hz + rest * hz / 1000000000ull;
    return d < now ? ~0ull : d;
}

/* Timer interrupt, every CPU: wake sleepers that are due, and (on a tick)
 * ask for a switch when the slice is used up and someone else can run
 * here. K11b: it also comes at a sleeper's deadline between ticks; the
 * timer driver programs the next one (timer_program) afterwards. */
void sched_tick(int ticked) {
    if (!sched_running()) return;
    struct cpu *c = this_cpu();
    uint64_t f = spin_lock_irqsave(&sched_lock);
    uint64_t now = counter_now();
    int owner = wakearm_fired(&warm, now, (int)c->id, &c->wake_at);
    for (struct sleep_node *s; (s = sleepq_pop_due(&sq, now));) {
        if (s->timer) {
            struct sched_timer *tm = container_of(s, struct sched_timer, sl);
            tm->queued = 0;
            wake_all_locked(tm->q);
            continue;
        }
        struct thread *t = container_of(s, struct thread, sl);
        t->timed = 0;
        wq_unlink(t);                       /* a timed block on a queue: off it too */
        t->woke = SCHED_TIMEOUT;
        t->intr = 0;
        make_ready(t);
    }
    if (owner) wakearm_want(&warm, sleepq_next_deadline(&sq), (int)c->id, &c->wake_at);
    int normal = runq_has_for(&rq[THREAD_NORMAL], (int)c->id), urgent = runq_has_for(&rq[THREAD_URGENT], (int)c->id);
    uint64_t w = window(), left;
    charge(c, now);
    left = ub_left(&c->ub, w, now);
    int end = 0;                            /* the slice is used up */
    if (ticked) {
        end = c->slice <= 1;
        if (!end) c->slice--;
    }
    if (c->current == c->idle) {
        if (normal || urgent) c->need_resched = 1;
    } else if (c->current->cls == THREAD_URGENT) {
        if ((normal && !left) || (end && urgent)) c->need_resched = 1;
        else if (end) c->slice = SCHED_SLICE_TICKS;
    } else {
        if ((urgent && left) || (end && normal)) c->need_resched = 1;
        else if (end) c->slice = SCHED_SLICE_TICKS;
    }
    if (c->current != c->idle) look_again(c, c->current, now, w, left);
    spin_unlock_irqrestore(&sched_lock, f);
}

void sched_irq_exit(void) {
    struct cpu *c = this_cpu();
    if (!sched_running() || !c->need_resched || !c->current) return;
    uint64_t f = spin_lock_irqsave(&sched_lock);
    schedule_locked();
    spin_unlock_irqrestore(&sched_lock, f);
}

/* Each CPU's idle thread. A pending interrupt ends WFI even while masked,
 * so checking the queue and sleeping can't miss a kick. */
static int idle_loop(void *unused) {
    (void)unused;
    for (;;) {
        struct cpu *c = this_cpu();
        uint64_t f = spin_lock_irqsave(&sched_lock);
        if (runq_has_for(&rq[THREAD_NORMAL], (int)c->id) || runq_has_for(&rq[THREAD_URGENT], (int)c->id)) {
            schedule_locked();
            spin_unlock_irqrestore(&sched_lock, f);
            continue;
        }
        __atomic_or_fetch(&idle_mask, 1u << c->id, __ATOMIC_RELEASE);
        spin_unlock_only(&sched_lock);          /* IRQs stay masked until after WFI */
        wfi();
        __atomic_and_fetch(&idle_mask, ~(1u << c->id), __ATOMIC_RELEASE);
        __asm__ volatile("msr daif, %0" : : "r"(f) : "memory");
        irq_enable_local();                     /* take what woke us */
    }
    return 0;
}

void sched_init(void) {
    struct cpu *c = this_cpu();
    extern char __stack_top[];
    init_thread(&boot_thread, "boot", 0, 0, 0, (uintptr_t)__stack_top, -1);
    boot_thread.state = T_RUNNING;
    c->current = &boot_thread;
    runq_init(&rq[THREAD_NORMAL]);
    runq_init(&rq[THREAD_URGENT]);
    sleepq_init(&sq);
    wakearm_init(&warm);
    c->idle = new_thread("idle0", idle_loop, 0, 0);
    if (!c->idle) panic("no stack for the idle thread");
    c->idle->state = T_RUNNING;
    c->slice = SCHED_SLICE_TICKS;
    c->online = 1;
    __atomic_store_n(&running, 1, __ATOMIC_RELEASE);
}

struct thread *sched_new_idle(unsigned cpu) {
    char name[8] = "idle";
    name[4] = (char)('0' + cpu % 10);
    name[5] = 0;
    struct thread *t = new_thread(name, idle_loop, 0, (int)cpu);
    if (t) t->state = T_RUNNING;
    return t;
}

/* A secondary CPU, on its idle thread's stack: become that thread. */
void sched_cpu_run(void) {
    struct cpu *c = this_cpu();
    c->current = c->idle;
    c->slice = SCHED_SLICE_TICKS;
    irq_enable_local();
    idle_loop(0);
    panic("idle loop returned");
}
