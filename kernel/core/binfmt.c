/* The binary format registry (binfmt.h). Our own code. Formats are tried in
 * the order they registered. K7: each entry records the module that owns
 * it and how many loads are using it, under the registry lock
 * (registry.c), so a module can't be unloaded while its loader runs. */
#include "binfmt.h"
#include "c2o_abi.h"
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

/* ---- K8: the kernel's own check of every image a format returns ---- */
#define PG 0x1000ull
static uint64_t pg_down(uint64_t a) { return a & ~(PG - 1); }
static uint64_t pg_up(uint64_t a) { return (a + PG - 1) & ~(PG - 1); }

int exec_image_check(const struct exec_image *img, size_t file_len, uint64_t slide, int need_entry) {
    if (!img || img->nseg < 1 || img->nseg > EXEC_MAX_SEGS) return EXEC_IMG_ENSEG;
    int named = 0;
    for (int i = 0; i < PERSONALITY_NAME_MAX && !named; i++) named = !img->personality[i];
    if (!named) return EXEC_IMG_ENAME;
    if (img->flags & ~(uint32_t)IMG_RELOC) return EXEC_IMG_EWX;
    if (img->flags & IMG_RELOC) {
        uint64_t a = img->align ? img->align : EXEC_ALIGN_DEFAULT;
        if (a < PG || (a & (a - 1)) || slide % a) return EXEC_IMG_EALIGN;
    } else if (slide) {
        return EXEC_IMG_EALIGN;
    }
    if (img->stack_size > EXEC_STACK_MAX || img->stack_commit > EXEC_STACK_MAX ||
        (img->stack_size && img->stack_commit > img->stack_size))
        return EXEC_IMG_EBIG;
    uint64_t total = 0;
    int mapped = 0, entry_ok = 0;
    for (int i = 0; i < img->nseg; i++) {
        const struct exec_seg *s = &img->seg[i];
        if (!s->memsz) return EXEC_IMG_ERANGE;
        if (s->filesz > s->memsz || s->offset > file_len || s->filesz > file_len - s->offset) return EXEC_IMG_EFILE;
        int reserve = (s->flags & SEG_RESERVE) != 0;
        if (reserve) {
            if (s->flags != SEG_RESERVE || s->filesz || s->maxflags) return EXEC_IMG_EWX;
        } else {
            unsigned rwx = SEG_R | SEG_W | SEG_X;
            if (!s->flags || (s->flags & ~rwx) || (s->maxflags & ~rwx) ||
                ((s->flags & SEG_W) && (s->flags & SEG_X)) || (s->maxflags && (s->flags & ~s->maxflags)))
                return EXEC_IMG_EWX;
        }
        uint64_t lo = s->vaddr + slide;
        if (lo < s->vaddr || s->memsz > USER_IMAGE_TOP || lo > USER_IMAGE_TOP - s->memsz) return EXEC_IMG_ERANGE;
        if (!reserve && lo < USER_MIN) return EXEC_IMG_ERANGE;
        uint64_t a0 = pg_down(s->vaddr), a1 = pg_up(s->vaddr + s->memsz);
        for (int j = 0; j < i; j++) {
            const struct exec_seg *t = &img->seg[j];
            uint64_t b0 = pg_down(t->vaddr), b1 = pg_up(t->vaddr + t->memsz);
            if (a0 < b1 && b0 < a1) return EXEC_IMG_EOVERLAP;
        }
        if (!reserve) {
            mapped = 1;
            total += s->memsz;   /* each under 2^47 (checked above): no wrap */
            if (total > USER_IMAGE_MAX) return EXEC_IMG_EBIG;
            if ((s->flags & SEG_X) && img->entry >= s->vaddr && img->entry - s->vaddr < s->memsz) entry_ok = 1;
        }
    }
    if (!mapped) return EXEC_IMG_ENSEG;
    if ((img->entry & 3) || (need_entry && !entry_ok)) return EXEC_IMG_EENTRY;
    return EXEC_IMG_OK;
}

int exec_image_span(const struct exec_image *img, uint64_t *lo, uint64_t *hi) {
    if (!img || img->nseg < 1 || img->nseg > EXEC_MAX_SEGS) return -1;
    uint64_t l = ~0ull, h = 0;
    for (int i = 0; i < img->nseg; i++) {
        uint64_t a = pg_down(img->seg[i].vaddr), b = pg_up(img->seg[i].vaddr + img->seg[i].memsz);
        if (a < l) l = a;
        if (b > h) h = b;
    }
    *lo = l;
    *hi = h;
    return 0;
}
