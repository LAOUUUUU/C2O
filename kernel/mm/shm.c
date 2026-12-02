/* Shared-memory objects (shm.h, K11a, decision 023). Our own code. Pure
 * apart from the table lock and one barrier, so the table, the limits and
 * the page lifetimes are host-tested (tests/host/test_shm.c). */
#include "c2o_abi.h"
#include "kmalloc.h"
#include "pmm.h"
#include "shm.h"

#ifdef C2O_KERNEL
#include "kernel.h"
#include "spinlock.h"
#include "vm.h"
static struct spinlock shm_lock = SPINLOCK_INIT("shm", LOCK_RANK_SHM);
#define LOCK()   uint64_t f_ = spin_lock_irqsave(&shm_lock)
#define UNLOCK() spin_unlock_irqrestore(&shm_lock, f_)
static void *kva(uint64_t pa) { return (void *)(uintptr_t)phys_to_virt(pa); }
#else
#include <stdlib.h>
#include <string.h>
#define LOCK()   do {} while (0)
#define UNLOCK() do {} while (0)
static void *kva(uint64_t pa) { return (void *)(uintptr_t)pa; }
static void panic(const char *msg, ...) {
    (void)msg;
    abort();
}
#endif

#define PAGE 0x1000ull

struct shm {
    uint32_t refs;               /* atomic */
    int slot;                    /* in table[] */
    int owner;                   /* the pid charged (0: the kernel) */
    uint64_t id;
    uint64_t npages;
    uint64_t base;               /* driver objects: the first page (contiguous); else 0 */
    void (*release)(void *arg);  /* driver objects */
    void *arg;
    uint64_t pa[];               /* own pages: one per page */
};

/* Under the lock. */
static struct shm *table[SHM_MAX_OBJECTS];
static uint64_t next_id = 1;
static uint64_t limit_bytes = C2O_SHM_PROC_BYTES;

#ifndef C2O_KERNEL
uint64_t shm_test_limit_bytes(uint64_t bytes) {
    uint64_t old = limit_bytes;
    if (bytes) limit_bytes = bytes;
    return old;
}
#endif

/* A free slot for o (id and slot set), checking the limits: 0 or
 * C2O_EAGAIN. Lock held. Process-owned objects (owner != 0) also stop at
 * their owner's limits, at SHM_KERNEL_SLOTS slots short of a full table
 * (so drivers can always make theirs), and at half the machine's RAM for
 * all of them together (so they can't starve the kernel's own memory). */
static int insert_locked(struct shm *o) {
    int slot = -1;
    uint64_t objs = 0, pages = 0, used = 0, user_pages = 0;
    for (int i = 0; i < SHM_MAX_OBJECTS; i++) {
        if (!table[i]) {
            if (slot < 0) slot = i;
            continue;
        }
        used++;
        if (table[i]->owner) user_pages += table[i]->npages;
        if (o->owner && table[i]->owner == o->owner) {
            objs++;
            pages += table[i]->npages;
        }
    }
    if (slot < 0) return C2O_EAGAIN;
    if (o->owner) {
        if (used + 1 > SHM_MAX_OBJECTS - SHM_KERNEL_SLOTS) return C2O_EAGAIN;
        if (objs + 1 > C2O_SHM_PROC_OBJECTS || (pages + o->npages) * PAGE > limit_bytes) return C2O_EAGAIN;
        if (user_pages + o->npages > pmm_total_pages() / 2) return C2O_EAGAIN;
    }
    o->slot = slot;
    o->id = next_id++;
    table[slot] = o;
    return 0;
}

static void remove_slot(struct shm *o) {
    LOCK();
    if (table[o->slot] != o) {
        UNLOCK();
        panic("shm: object %p not in its slot", (void *)o);
    }
    table[o->slot] = 0;
    UNLOCK();
}

static void free_pages(struct shm *o, uint64_t n) {
    for (uint64_t i = 0; i < n; i++) pmm_free(o->pa[i], 0);
}

int shm_create(uint64_t size, int owner, struct shm **out) {
    *out = 0;
    if (!size || size > C2O_SHM_SIZE_MAX) return C2O_EINVAL;
    uint64_t n = (size + PAGE - 1) / PAGE;
    struct shm *o = kmalloc(sizeof *o + n * sizeof o->pa[0]);
    if (!o) return C2O_ENOMEM;
    o->refs = 1;
    o->owner = owner < 0 ? 0 : owner;
    o->npages = n;
    o->base = 0;
    o->release = 0;
    o->arg = 0;
    /* The slot and the charge first, so two creates can't both pass a
     * limit; the pages after, outside the lock. */
    LOCK();
    int r = insert_locked(o);
    UNLOCK();
    if (r) {
        kfree(o);
        return r;
    }
    for (uint64_t i = 0; i < n; i++) {
        uint64_t pa = pmm_alloc(0);
        if (!pa) {
            free_pages(o, i);
            remove_slot(o);
            kfree(o);
            return C2O_ENOMEM;
        }
        memset(kva(pa), 0, PAGE);
        o->pa[i] = pa;
    }
    /* The zeros reach every CPU before any mapping of the object can. */
#ifdef C2O_KERNEL
    __asm__ volatile("dsb ishst" : : : "memory");
#endif
    *out = o;
    return 0;
}

int shm_create_phys(uint64_t pa, uint64_t npages, void (*release)(void *arg), void *arg, struct shm **out) {
    *out = 0;
    if (!pa || pa % PAGE || !npages || npages > C2O_SHM_SIZE_MAX / PAGE || pa + npages * PAGE < pa) return C2O_EINVAL;
    struct shm *o = kmalloc(sizeof *o);
    if (!o) return C2O_ENOMEM;
    o->refs = 1;
    o->owner = 0;
    o->npages = npages;
    o->base = pa;
    o->release = release;
    o->arg = arg;
    LOCK();
    int r = insert_locked(o);
    UNLOCK();
    if (r) {
        kfree(o);
        return r;
    }
    *out = o;
    return 0;
}

void shm_get(struct shm *o) {
    if (!__atomic_fetch_add(&o->refs, 1, __ATOMIC_RELAXED)) panic("shm: reference to a freed object %p", (void *)o);
}

void shm_put(struct shm *o) {
    uint32_t old = __atomic_fetch_sub(&o->refs, 1, __ATOMIC_ACQ_REL);
    if (!old) panic("shm: object %p put too often", (void *)o);
    if (old != 1) return;
    remove_slot(o);
    if (o->base) {
        if (o->release) o->release(o->arg);
    } else {
        free_pages(o, o->npages);
    }
    kfree(o);
}

uint64_t shm_pages(const struct shm *o) { return o->npages; }
uint64_t shm_id(const struct shm *o) { return o->id; }
int shm_owner(const struct shm *o) { return o->owner; }

uint64_t shm_page(const struct shm *o, uint64_t index) {
    if (index >= o->npages) return 0;
    return o->base ? o->base + index * PAGE : o->pa[index];
}

void shm_usage(int owner, uint64_t *objects, uint64_t *bytes) {
    uint64_t n = 0, pages = 0;
    LOCK();
    for (int i = 0; i < SHM_MAX_OBJECTS; i++)
        if (table[i] && table[i]->owner == owner) {
            n++;
            pages += table[i]->npages;
        }
    UNLOCK();
    *objects = n;
    *bytes = pages * PAGE;
}

void shm_totals(uint64_t *objects, uint64_t *pages) {
    uint64_t n = 0, p = 0;
    LOCK();
    for (int i = 0; i < SHM_MAX_OBJECTS; i++)
        if (table[i]) {
            n++;
            p += table[i]->npages;
        }
    UNLOCK();
    *objects = n;
    *pages = p;
}
