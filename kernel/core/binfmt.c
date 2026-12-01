/* The binary format registry (binfmt.h). Our own code. Formats are tried in
 * the order they registered. K7: each entry records the module that owns
 * it and how many loads are using it, under the registry lock
 * (registry.c), so a module can't be unloaded while its loader runs. */
#include "binfmt.h"
#include "registry.h"

#ifdef C2O_KERNEL
#include "kernel.h"
#endif

static struct {
    const struct binfmt *fmt;
    struct kmodule *owner;
    int uses;
} formats[BINFMT_MAX];
static int nformats;

int binfmt_register(const struct binfmt *fmt) {
    if (!fmt || !fmt->name || !fmt->probe || !fmt->load) return -1;
    registry_lock();
    int r = nformats == BINFMT_MAX ? -1 : 0;
    for (int i = 0; i < nformats && !r; i++)
        if (formats[i].fmt == fmt) r = -1;
    if (!r) {
        formats[nformats].fmt = fmt;
        formats[nformats].owner = registry_owner();
        formats[nformats++].uses = 0;
    }
    registry_unlock();
    return r;
}

/* The first format whose probe accepts the head (lock held). */
static int find(const void *head, size_t len) {
    if (!head) return -1;
    if (len > BINFMT_PROBE_BYTES) len = BINFMT_PROBE_BYTES;
    for (int i = 0; i < nformats; i++)
        if (!registry_hidden(formats[i].owner) && formats[i].fmt->probe(head, len)) return i;
    return -1;
}

const struct binfmt *binfmt_find(const void *head, size_t len) {
    registry_lock();
    int i = find(head, len);
    const struct binfmt *f = i < 0 ? 0 : formats[i].fmt;
    registry_unlock();
    return f;
}

const struct binfmt *binfmt_get(const void *head, size_t len) {
    registry_lock();
    int i = find(head, len);
    const struct binfmt *f = 0;
    if (i >= 0) {
        formats[i].uses++;
        f = formats[i].fmt;
    }
    registry_unlock();
    return f;
}

void binfmt_put(const struct binfmt *fmt) {
    registry_lock();
    int done = 0;
    for (int i = 0; i < nformats && !done; i++)
        if (formats[i].fmt == fmt && formats[i].uses > 0) {
            formats[i].uses--;
            done = 1;
        }
    registry_unlock();
#ifdef C2O_KERNEL
    if (!done) kprintf("c2o: binfmt_put: %s wasn't in use\n", fmt ? fmt->name : "(null)");
#endif
}

/* Remove entry i, keeping the order of the rest (lock held). */
static void remove_at(int i) {
    for (int k = i; k + 1 < nformats; k++) formats[k] = formats[k + 1];
    nformats--;
}

int binfmt_unregister(const struct binfmt *fmt) {
    registry_lock();
    int r = REG_ENOENT;
    for (int i = 0; i < nformats; i++)
        if (formats[i].fmt == fmt) {
            r = formats[i].uses ? REG_EBUSY : 0;
            if (!r) remove_at(i);
            break;
        }
    registry_unlock();
    return r;
}

/* For registry.c, lock held. */
int binfmt_owned(const struct kmodule *m, int *uses) {
    int n = 0;
    for (int i = 0; i < nformats; i++)
        if (formats[i].owner == m) {
            n++;
            *uses += formats[i].uses;
        }
    return n;
}

void binfmt_drop(const struct kmodule *m) {
    for (int i = nformats - 1; i >= 0; i--)
        if (formats[i].owner == m) remove_at(i);
}

void binfmt_reset(void) { nformats = 0; }
