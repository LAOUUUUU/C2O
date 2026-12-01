/* The keys the kernel trusts for packs. Our own code. Release keys are
 * made offline by Lao; only their public halves go here (none yet).
 * Development builds (C2O_DEV_KEYS=1, the default) also trust the build's
 * own key (keys/dev.key, or build/keys/dev.key made once per build folder,
 * never committed) through the generated keyring.inc; it signs the boot
 * tests' packs. A release build (make C2O_DEV_KEYS=0) trusts only the
 * release keys and carries no test packs. */
#include "pack.h"

static const struct c2sig_key keys[] = {
    { { 0 } },   /* keeps the array non-empty; not counted (and no valid key) */
    /* release keys: none yet */
#if C2O_DEV_KEYS
#include "keyring.inc"
#endif
};
const struct c2sig_key *const pack_keys = keys + 1;
const int pack_nkeys = sizeof keys / sizeof keys[0] - 1;
