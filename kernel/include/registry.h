/* What the binary format and personality registries share (K7): one lock,
 * the owner of new entries, and per-module questions. Entries registered
 * while a module's init runs belong to that module (registry_set_owner,
 * called by the module loader); the kernel's own have owner 0. Each entry
 * counts its uses (personality_get/_put, binfmt_get/_put), and a module
 * may only be unloaded when none of its entries is in use. */
#ifndef C2O_REGISTRY_H
#define C2O_REGISTRY_H

#define REG_ENOENT (-1)   /* not registered */
#define REG_EBUSY  (-2)   /* in use */

struct kmodule;

void registry_set_owner(struct kmodule *m);
int registry_count(const struct kmodule *m);    /* entries m owns */
int registry_in_use(const struct kmodule *m);   /* uses of m's entries */
void registry_drop(const struct kmodule *m);    /* remove m's entries (m != 0) */
/* Unloading m: if none of its entries is in use, hide them from every
 * lookup (find and get) and return 0; else return the uses and change
 * nothing. registry_reopen ends it. One module at a time. */
int registry_close(const struct kmodule *m);
/* Hide m's entries (registered or about to be) from lookups unconditionally:
 * the loader does this around init, so nothing can use a module that may
 * still fail. registry_reopen ends it. */
void registry_hide(const struct kmodule *m);
void registry_reopen(void);
int registry_hidden(const struct kmodule *owner);   /* lock held: owner is closing */

/* For binfmt.c and personality.c. */
void registry_lock(void);
void registry_unlock(void);
struct kmodule *registry_owner(void);
#endif
