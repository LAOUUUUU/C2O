/* Shared state of the binfmt and personality registries (registry.h). Our
 * own code. One spinlock covers both tables, their owners and use counts;
 * it is held only for table walks (and format probes, which look at most
 * at 256 bytes), never across a load or a module's init. The owner of new
 * entries is set by the module loader, which loads one module at a time. */
#include "registry.h"

#ifdef C2O_KERNEL
#include "spinlock.h"
static struct spinlock lock = SPINLOCK_INIT("registry", LOCK_RANK_REGISTRY);
static uint64_t saved_daif;   /* the holder's, given back at unlock */
void registry_lock(void) {
    uint64_t f = spin_lock_irqsave(&lock);
    saved_daif = f;
}
void registry_unlock(void) {
    uint64_t f = saved_daif;
    spin_unlock_irqrestore(&lock, f);
}
#else
void registry_lock(void) {}
void registry_unlock(void) {}
#endif

/* In binfmt.c and personality.c (lock held). */
int binfmt_owned(const struct kmodule *m, int *uses);
void binfmt_drop(const struct kmodule *m);
int personality_owned(const struct kmodule *m, int *uses);
void personality_drop(const struct kmodule *m);

static struct kmodule *owner;

void registry_set_owner(struct kmodule *m) {
    registry_lock();
    owner = m;
    registry_unlock();
}

/* Read with the lock held (by binfmt.c and personality.c). */
struct kmodule *registry_owner(void) { return owner; }

int registry_count(const struct kmodule *m) {
    int uses = 0;
    registry_lock();
    int n = binfmt_owned(m, &uses) + personality_owned(m, &uses);
    registry_unlock();
    return n;
}

int registry_in_use(const struct kmodule *m) {
    int uses = 0;
    registry_lock();
    binfmt_owned(m, &uses);
    personality_owned(m, &uses);
    registry_unlock();
    return uses;
}

static const struct kmodule *closing;

int registry_close(const struct kmodule *m) {
    int uses = 0;
    registry_lock();
    binfmt_owned(m, &uses);
    personality_owned(m, &uses);
    if (!uses && m) closing = m;
    registry_unlock();
    return uses;
}

void registry_hide(const struct kmodule *m) {
    registry_lock();
    closing = m;
    registry_unlock();
}

void registry_reopen(void) {
    registry_lock();
    closing = 0;
    registry_unlock();
}

int registry_hidden(const struct kmodule *owner) { return owner && owner == closing; }

void registry_drop(const struct kmodule *m) {
    if (!m) return;   /* the kernel's own entries stay */
    registry_lock();
    binfmt_drop(m);
    personality_drop(m);
    registry_unlock();
}
