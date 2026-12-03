/* The personality registry (personality.h). Our own code. K7: each entry
 * records the module that owns it and how many processes use it, under
 * the registry lock (registry.c), so a module can't be unloaded while a
 * process speaks its ABI. */
#include "personality.h"
#include "registry.h"

#ifdef C2O_KERNEL
#include "kernel.h"
#include "vfs.h"
#endif

static struct {
    const struct personality *p;
    struct kmodule *owner;
    int uses;
} table[PERSONALITY_MAX];
static int count;

static int same_name(const char *a, const char *b) {
    while (*a && *a == *b) a++, b++;
    return *a == *b;
}

/* K8: hooks of the version this kernel speaks, a known return convention,
 * and a way to map errors if it reports them through the carry flag. */
static int ops_ok(const struct pers_ops *o) {
    if (!o) return 1;
    if (o->version < 1 || o->version > PERS_OPS_VERSION || o->reserved || (o->flags & ~(uint32_t)PERS_TPIDRRO_CPU)) return 0;
    if (o->ret != PERS_RET_NATIVE && o->ret != PERS_RET_CARRY) return 0;
    return o->ret != PERS_RET_CARRY || o->map_error;
}

int personality_register(const struct personality *p) {
    if (!p || !p->name || !p->name[0] || !p->dispatch || p->nr_reg > 30 || !ops_ok(p->ops)) return -1;
    registry_lock();
    int r = count == PERSONALITY_MAX ? -1 : 0;
    for (int i = 0; i < count && !r; i++)
        if (table[i].p == p || table[i].p->svc_imm == p->svc_imm || same_name(table[i].p->name, p->name))
            r = -1;
    if (!r) {
        table[count].p = p;
        table[count].owner = registry_owner();
        table[count++].uses = 0;
    }
    registry_unlock();
    return r;
}

static int find(const char *name) {
    if (!name || !name[0]) return -1;
    for (int i = 0; i < count; i++)
        if (!registry_hidden(table[i].owner) && same_name(table[i].p->name, name)) return i;
    return -1;
}

const struct personality *personality_find(const char *name) {
    registry_lock();
    int i = find(name);
    const struct personality *p = i < 0 ? 0 : table[i].p;
    registry_unlock();
    return p;
}

const struct personality *personality_get(const char *name) {
    registry_lock();
    int i = find(name);
    const struct personality *p = 0;
    if (i >= 0) {
        table[i].uses++;
        p = table[i].p;
    }
    registry_unlock();
    return p;
}

void personality_put(const struct personality *p) {
    registry_lock();
    int done = 0;
    for (int i = 0; i < count && !done; i++)
        if (table[i].p == p && table[i].uses > 0) {
            table[i].uses--;
            done = 1;
        }
    registry_unlock();
#ifdef C2O_KERNEL
    if (!done) kprintf("c2o: personality_put: %s wasn't in use\n", p ? p->name : "(null)");
#endif
}

static void remove_at(int i) {
    for (int k = i; k + 1 < count; k++) table[k] = table[k + 1];
    count--;
}

int personality_unregister(const struct personality *p) {
    registry_lock();
    int r = REG_ENOENT;
    for (int i = 0; i < count; i++)
        if (table[i].p == p) {
            r = table[i].uses ? REG_EBUSY : 0;
            if (!r) remove_at(i);
            break;
        }
    registry_unlock();
#ifdef C2O_KERNEL
    if (!r) vfs_overlay_drop(p);        /* K10: its path overlays (after the spinlock: a sleeping lock) */
#endif
    return r;
}

/* For registry.c, lock held. */
int personality_owned(const struct kmodule *m, int *uses) {
    int n = 0;
    for (int i = 0; i < count; i++)
        if (table[i].owner == m) {
            n++;
            *uses += table[i].uses;
        }
    return n;
}

void personality_drop(const struct kmodule *m) {
    for (int i = count - 1; i >= 0; i--)
        if (table[i].owner == m) remove_at(i);
}

void personality_reset(void) { count = 0; }

int (*pers_fault_hook(const struct personality *p))(struct process *, struct trap_frame *, const struct pers_fault *) {
    return p && p->ops && p->ops->version >= 2 ? p->ops->fault : 0;
}

int (*pers_signal_hook(const struct personality *p))(struct process *, struct trap_frame *, const struct pers_signal *) {
    return p && p->ops && p->ops->version >= 2 ? p->ops->signal : 0;
}
