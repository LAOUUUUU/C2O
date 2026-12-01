/* Loaded kernel modules (K7 part 2): an object linked by module.h's loader
 * into the module window (vm.h), its code made read-only and executable,
 * then its init run. Entries it registers in the binfmt and personality
 * registries belong to it (registry.h); it can only be unloaded while none
 * of them is in use. */
#ifndef C2O_KMODULE_H
#define C2O_KMODULE_H
#include <stddef.h>
#include <stdint.h>
#include "module.h"

#define KMODULE_MAX 16

struct kmodule {
    char name[MODULE_NAME_MAX];
    uint64_t base, size;              /* its piece of the module window */
    uint64_t run[MOD_NREGIONS];       /* where text, rodata and data are */
    uint64_t text_size;
    int (*init)(void);
    void (*exit)(void);
    int used;                          /* the slot is taken */
};

/* Load the relocatable object obj (len bytes) and run its init. want_name
 * and want_api, if given (non-0), must match its descriptor (a pack's name
 * and module API). Returns 0 and *out, or a C2O_E* error: C2O_ENOEXEC (the
 * loader refused it, or the descriptor doesn't match), C2O_ENOMEM,
 * C2O_EBUSY (a module of that name is loaded), C2O_EINVAL (init failed).
 * The kernel log says why. */
int kmodule_load(const void *obj, size_t len, const char *want_name, uint32_t want_api, struct kmodule **out);
/* Run its exit and free it: 0, or C2O_EBUSY while one of its formats or
 * personalities is in use (nothing is changed then). */
int kmodule_unload(struct kmodule *m);
struct kmodule *kmodule_find(const char *name);
int kmodule_count(void);

/* The table modules link against (exports.c). */
extern const struct ksym kernel_exports[];
extern const int kernel_nexports;
#endif
