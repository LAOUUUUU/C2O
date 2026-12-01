/* The keys the kernel trusts for packs. Our own code. Release keys are
 * made offline by Lao; only their public halves go here (none yet). The
 * build adds its own key (keys/dev.key, or build/keys/dev.key made once
 * per build folder, never committed) through the generated keyring.inc,
 * which is what the boot tests' packs are signed with. */
#include "pack.h"

const struct c2sig_key pack_keys[] = {
    /* release keys: none yet */
#include "keyring.inc"
};
const int pack_nkeys = sizeof pack_keys / sizeof pack_keys[0];
