/* Installed support packs (K7 part 2): see docs/modules/modules-packs.md.
 * install checks a .c2pack against the kernel's keyring, its serial
 * against the highest seen for its name (anti-rollback), its dependencies,
 * writes its files under /packs/<name>/ and loads its module; remove undoes
 * that (refused while its module is in use or another pack needs it). */
#ifndef C2O_PACK_H
#define C2O_PACK_H
#include <stddef.h>
#include "c2o_abi.h"
#include "c2pack.h"

#define PACK_MAX 32
#define PACK_ROOT "/packs"

/* path relative to cwd. 0 or a negative C2O_E* error. */
int pack_install(const char *cwd, const char *path);
int pack_remove(const char *name);
/* Fill out[0..max) (kernel memory); returns how many packs are known. */
int pack_list(struct c2o_packinfo *out, int max);
/* D6: keep packs under root (a directory on a disk; PACK_ROOT links to
 * it): load the serials, install the saved packs again. How many came
 * back, or a negative error. */
int pack_boot(const char *root);

/* Stop keeping packs on the disk (tests, before /data is unmounted). */
void pack_detach(void);

/* The keyring (keyring.c): release keys plus this build's key. */
extern const struct c2sig_key *const pack_keys;
extern const int pack_nkeys;
#endif
