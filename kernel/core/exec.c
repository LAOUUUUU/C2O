/* Building a program's address space (exec.h). Our own code, written from
 * the exec_image contract (binfmt.h), the personality hooks
 * (personality.h) and the Arm ARM's cache maintenance for new code
 * (D7.5: DC CVAU through the kernel's alias, then IC IALLUIS).
 *
 * One build runs in the caller's thread with interrupts on (reading the
 * file sleeps). The space it fills belongs to nobody yet, so it needs no
 * lock and no TLB maintenance; the caller (process.c) commits it. */
#include "c2o_abi.h"
#include "exec.h"
#include "kernel.h"
#include "kmalloc.h"
#include "personality.h"
#include "process.h"
#include "random.h"
#include "uthread.h"
#include "uvm.h"
#include "vfs.h"
#include "vm.h"
#include "xbuild.h"

#define EXEC_FILE_MAX (256ull << 20)   /* a program file, read into the view window */

#define PAGE 0x1000ull
#define STACK_GUARD 0x10000ull           /* unmapped for good under every stack */
#define EXTRA_IMAGES 8                   /* exec_load_image calls per build */

static uint64_t page_up(uint64_t a) { return (a + PAGE - 1) & ~(PAGE - 1); }

int exec_strings_check(const char *s, size_t len, size_t max_len, int max_count) {
    if (len > max_len) return C2O_E2BIG;
    if (!len) return 0;
    if (s[len - 1]) return C2O_EINVAL;   /* every string ends with a NUL */
    int n = 0;
    for (size_t i = 0; i < len; i++) n += !s[i];
    return n > max_count ? C2O_E2BIG : n;
}

/* The build behind a context, if it is one being built right now and the
 * step allows the call. */
static struct exec_build *live(struct exec_ctx *x, int min_stage) {
    struct exec_build *b = (struct exec_build *)x;
    if (!b || b->magic != XBUILD_MAGIC || b->stage < min_stage) return 0;
    return b;
}

/* ---- placing and mapping one image ---- */

/* Every segment's slid range is free in the space. */
static int fits(const struct uvm *vm, const struct exec_image *img, uint64_t slide) {
    for (int i = 0; i < img->nseg; i++) {
        const struct exec_seg *s = &img->seg[i];
        uint64_t a = (s->vaddr & ~(PAGE - 1)) + slide, e = page_up(s->vaddr + s->memsz) + slide;
        if (!uvm_is_free(vm, a, e, 0, USER_IMAGE_TOP)) return 0;
    }
    return 1;
}

static int usable(const struct uvm *vm, const struct exec_image *img, size_t len, uint64_t slide, int need_entry) {
    return exec_image_check(img, len, slide, need_entry) == EXEC_IMG_OK && fits(vm, img, slide);
}

/* Choose a slide: the one asked for (want, if valid), else any place the
 * kernel finds. A fixed image has only slide 0. */
static int choose_slide(const struct uvm *vm, const struct exec_image *img, size_t len, uint64_t want,
                        int need_entry, uint64_t *slide) {
    if (!(img->flags & IMG_RELOC)) {
        *slide = 0;
        return usable(vm, img, len, 0, need_entry) ? 0 : C2O_ENOEXEC;
    }
    uint64_t align = img->align ? img->align : EXEC_ALIGN_DEFAULT, lo, hi;
    if (exec_image_span(img, &lo, &hi) || exec_image_check(img, len, 0, need_entry) == EXEC_IMG_EALIGN)
        return C2O_ENOEXEC;
    if (!(want % align) && usable(vm, img, len, want, need_entry)) {
        *slide = want;
        return 0;
    }
    /* A free range for the span from its aligned-down start: the slide
     * between the two aligned starts is then a multiple of align. Only at
     * or above the linked address: slides are never negative. */
    uint64_t lo_al = lo & ~(align - 1), base, from = lo_al > USER_MIN ? lo_al : USER_MIN;
    /* K10: below the space's random top first (placement randomness),
     * then anywhere. */
    if (uvm_find_free(vm, hi - lo_al, align, from, uvm_top(vm), &base) &&
        uvm_find_free(vm, hi - lo_al, align, from, USER_IMAGE_TOP, &base))
        return C2O_ENOMEM;
    *slide = base - lo_al;
    return usable(vm, img, len, *slide, need_entry) ? 0 : C2O_ENOEXEC;
}

/* Map every segment at slide: fresh pages with the file's bytes, zeros
 * after them; reservations as guard regions. */
static int map_image(struct uvm *vm, const uint8_t *file, const struct exec_image *img, uint64_t slide) {
    for (int i = 0; i < img->nseg; i++) {
        const struct exec_seg *s = &img->seg[i];
        uint64_t a = (s->vaddr & ~(PAGE - 1)) + slide, e = page_up(s->vaddr + s->memsz) + slide;
        if (s->flags & SEG_RESERVE) {
            if (uvm_reserve(vm, a, e - a, UVM_GUARD)) return C2O_ENOMEM;
            continue;
        }
        if (uvm_map_anon(vm, a, e - a, s->flags, s->maxflags)) return C2O_ENOMEM;
        if (s->filesz && uvm_poke(vm, s->vaddr + slide, file + s->offset, s->filesz)) return C2O_ENOMEM;
    }
    return 0;
}

/* U1: a program needs its x bit. Windows programs come from systems that
 * have none: for them being readable is enough. */
static int runnable(const void *file, size_t len, int run) {
    const char *h = file;
    return run && !(len >= 2 && h[0] == 'M' && h[1] == 'Z') ? run : 0;
}

/* Read a program file whole into fresh pages of the view window (part b:
 * no 4 MiB heap block; up to EXEC_FILE_MAX). free_file gives them back. *run: 0, or why its
 * mode doesn't let the caller run it. */
static int read_file(const char *cwd, const char *path, void **file, size_t *len, int *run) {
    struct file *f;
    int r = vfs_open(cwd, path, strlen(path), C2O_O_READ, &f);
    if (r) return r;
    *run = vfs_may_run(f);
    struct c2o_stat st;
    vfs_fstat(f, &st);
    uint64_t size = st.size, view = 0;
    if (st.type == C2O_T_DIR) r = C2O_EISDIR;
    else if (st.type != C2O_T_FILE) r = C2O_ENOEXEC;   /* a device */
    else if (size > EXEC_FILE_MAX) r = C2O_E2BIG;
    else if (!(view = vm_view_alloc(page_up(size ? size : 1)))) r = C2O_ENOMEM;
    uint64_t done = 0;
    while (!r && done < size) {
        struct iobuf io = IOBUF_KERNEL((uint8_t *)(uintptr_t)view + done);
        long got = vfs_pread(f, done, &io, size - done);
        if (got <= 0) break;   /* it got shorter meanwhile: the rest reads as zeros */
        done += (uint64_t)got;
    }
    vfs_close(f);
    if (r) {
        if (view) vm_view_free(view, page_up(size ? size : 1));
        return r;
    }
    *file = (void *)(uintptr_t)view;
    *len = (size_t)size;
    return 0;
}

static void free_file(void *file, size_t len) {
    if (file) vm_view_free((uint64_t)(uintptr_t)file, page_up(len ? len : 1));
}

/* Load a file into img through its format, which is returned held (the
 * caller runs its fixup, then binfmt_put). */
static int load(const void *file, size_t len, const char *path, struct exec_image *img, const struct binfmt **fmt) {
    *fmt = binfmt_get(file, len);
    if (!*fmt) return C2O_ENOEXEC;
    if ((*fmt)->load(file, len, img)) {
        kprintf("c2o: proc: %s: %s loader refused it\n", path, (*fmt)->name);
        binfmt_put(*fmt);
        *fmt = 0;
        return C2O_ENOEXEC;
    }
    return 0;
}

/* Place, map and fix up one loaded image. */
static int place(struct exec_build *b, const void *file, size_t len, const char *path, const struct exec_image *img,
                 const struct binfmt *fmt, uint64_t want, int need_entry, uint64_t *slide) {
    int r = choose_slide(&b->vm, img, len, want, need_entry, slide);
    if (r) {
        kprintf("c2o: proc: %s: the image doesn't fit the address space (%d)\n", path,
                exec_image_check(img, len, *slide, need_entry));
        return r == C2O_ENOMEM ? C2O_ENOMEM : C2O_ENOEXEC;
    }
    if ((r = map_image(&b->vm, file, img, *slide))) return r;
    if (fmt->fixup && (r = fmt->fixup(&b->x, file, len, img, *slide))) {
        kprintf("c2o: proc: %s: %s fixup failed (%d)\n", path, fmt->name, r);
        return r == C2O_ENOMEM ? C2O_ENOMEM : C2O_ENOEXEC;
    }
    return 0;
}

/* ---- services for hooks and fixups ---- */

int exec_map(struct exec_ctx *x, uint64_t *va, uint64_t size, unsigned prot, unsigned how) {
    struct exec_build *b = live(x, XB_SETUP);
    if (!b || !va || !size || size % PAGE || (how & ~(unsigned)EXEC_MAP_FIXED)) return C2O_EINVAL;
    if ((prot & ~(unsigned)(SEG_R | SEG_W | SEG_X)) || ((prot & SEG_W) && (prot & SEG_X))) return C2O_EINVAL;
    uint64_t at = *va;
    if (!(how & EXEC_MAP_FIXED) && (!at || at % PAGE || !uvm_is_free(&b->vm, at, at + size, USER_MIN, USER_IMAGE_TOP)) &&
        uvm_find_free(&b->vm, size, EXEC_ALIGN_DEFAULT, USER_MIN, uvm_top(&b->vm), &at) &&   /* K10: random top first */
        uvm_find_free(&b->vm, size, EXEC_ALIGN_DEFAULT, USER_MIN, USER_IMAGE_TOP, &at))
        return C2O_ENOMEM;
    if (at % PAGE || !uvm_is_free(&b->vm, at, at + size, USER_MIN, USER_TOP)) return C2O_EINVAL;
    if (uvm_map_anon(&b->vm, at, size, prot, 0)) return C2O_ENOMEM;
    *va = at;
    return 0;
}

int exec_reserve(struct exec_ctx *x, uint64_t va, uint64_t size) {
    struct exec_build *b = live(x, XB_SETUP);
    if (!b || !size || (va | size) % PAGE) return C2O_EINVAL;
    return uvm_reserve(&b->vm, va, size, UVM_GUARD) ? C2O_EINVAL : 0;
}

int exec_write(struct exec_ctx *x, uint64_t va, const void *src, uint64_t len) {
    struct exec_build *b = live(x, XB_FIXUP);
    if (!b || (len && !src)) return C2O_EFAULT;
    return uvm_poke(&b->vm, va, src, len) ? C2O_EFAULT : 0;
}

int exec_read(struct exec_ctx *x, uint64_t va, void *dst, uint64_t len) {
    struct exec_build *b = live(x, XB_FIXUP);
    if (!b || (len && !dst)) return C2O_EFAULT;
    return uvm_peek(&b->vm, va, dst, len) ? C2O_EFAULT : 0;
}

int exec_push(struct exec_ctx *x, const void *data, uint64_t len, uint64_t *va) {
    struct exec_build *b = live(x, XB_STACK);
    if (!b || !va || (len && !data)) return C2O_EINVAL;
    uint64_t floor = x->stack_top - b->commit;
    if (x->sp < floor || x->sp > x->stack_top || len > x->sp - floor) return C2O_E2BIG;
    uint64_t at = (x->sp - len) & ~15ull;
    if (at < floor) return C2O_E2BIG;
    if (uvm_poke(&b->vm, at, data, len)) return C2O_EFAULT;
    x->sp = at;
    *va = at;
    return 0;
}

int exec_load_image(struct exec_ctx *x, const char *path, uint64_t hint, struct exec_loaded *out) {
    struct exec_build *b = live(x, XB_SETUP);
    if (!b || !path || !out || b->stage != XB_SETUP) return C2O_EINVAL;
    if (b->extra == EXTRA_IMAGES) return C2O_E2BIG;
    b->extra++;
    void *file;
    size_t len;
    int run, r = read_file("/", path, &file, &len, &run);
    if (r) return r;
    struct exec_image *img = kmalloc(sizeof *img);
    const struct binfmt *fmt = 0;
    if ((r = runnable(file, len, run))) {
    } else if (!img) r = C2O_ENOMEM;
    else r = load(file, len, path, img, &fmt);
    uint64_t slide = 0, lo = 0, hi = 0;
    if (!r) {
        /* The hint names where the image's lowest page should go. */
        exec_image_span(img, &lo, &hi);
        uint64_t a = img->align ? img->align : EXEC_ALIGN_DEFAULT;
        uint64_t want = hint > lo ? ((hint - lo) + a - 1) & ~(a - 1) : 0;
        r = place(b, file, len, path, img, fmt, want, 1, &slide);
    }
    if (fmt) binfmt_put(fmt);
    if (!r) *out = (struct exec_loaded){ img->entry + slide, slide, lo + slide, hi + slide };
    kfree(img);
    free_file(file, len);
    return r;
}

/* ---- the stack ---- */

/* The native layout: the strings at the top (arguments, then the
 * environment), argv[] (NULL-terminated) and envp[] (NULL-terminated)
 * under them, sp at argv; x0 = argc, x1 = argv, x2 = envp. */
static int native_stack(struct exec_build *b) {
    struct exec_ctx *x = &b->x;
    uint64_t slen = x->args_len + x->env_len, nptr = (uint64_t)x->argc + x->envc + 2;
    uint64_t strs = (x->stack_top - slen) & ~15ull;
    uint64_t vec = (strs - nptr * 8) & ~15ull;
    if (vec < x->stack_top - b->commit) return C2O_E2BIG;
    if (uvm_poke(&b->vm, strs, x->args, x->args_len) ||
        uvm_poke(&b->vm, strs + x->args_len, x->env, x->env_len))
        return C2O_ENOMEM;
    uint64_t at = vec, s = strs;
    for (int part = 0; part < 2; part++) {
        const char *p = part ? x->env : x->args;
        uint64_t n = part ? x->env_len : x->args_len;
        for (uint64_t i = 0; i < n; i++)
            if (i == 0 || !p[i - 1]) {
                uint64_t ptr = s + i;
                if (uvm_poke(&b->vm, at, &ptr, 8)) return C2O_ENOMEM;
                at += 8;
            }
        uint64_t null = 0;
        if (uvm_poke(&b->vm, at, &null, 8)) return C2O_ENOMEM;
        at += 8;
        if (!part) x->reg[2] = at;   /* envp starts after argv's NULL */
        s += n;
    }
    x->reg[0] = x->argc;
    x->reg[1] = vec;
    x->sp = vec;
    return 0;
}

/* The bytes the native layout needs, so the default stack can hold them. */
static uint64_t native_need(const struct exec_ctx *x) {
    return x->args_len + x->env_len + ((uint64_t)x->argc + x->envc + 2) * 8 + 64;
}

static int map_stack(struct exec_build *b) {
    struct exec_ctx *x = &b->x;
    uint64_t size = page_up(x->stack_size), commit = page_up(x->stack_commit ? x->stack_commit : x->stack_size);
    if (!size || size > EXEC_STACK_MAX || commit > size || !commit) return C2O_EINVAL;
    uint64_t top = x->stack_top, lo = top - size;
    if (uvm_map_anon(&b->vm, top - commit, commit, SEG_R | SEG_W, SEG_R | SEG_W)) return C2O_ENOMEM;
    if (size > commit && uvm_reserve(&b->vm, lo, size - commit, UVM_RESERVED)) return C2O_ENOMEM;
    if (uvm_reserve(&b->vm, lo - STACK_GUARD, STACK_GUARD, UVM_GUARD)) return C2O_ENOMEM;
    b->commit = commit;
    b->stack_lo = lo;
    x->stack_size = size;
    x->stack_commit = commit;
    return 0;
}

/* ---- the whole build ---- */

static void stage(struct exec_build *b, int s) { b->stage = s; }

int exec_build(struct exec_build *b, const struct spawn_req *req, struct process *proc, struct process *caller,
               uint32_t flags) {
    memset(b, 0, sizeof *b);
    struct exec_ctx *x = &b->x;
    x->version = EXEC_CTX_VERSION;
    x->flags = flags;
    x->path = req->path;
    x->proc = proc;
    x->caller = caller;
    if (caller && caller == process_current()) {
        uthread_current()->building++;   /* services refuse to end it mid-build (K9: per thread) */
        b->counted = 1;
    }
    x->args = req->args;
    x->args_len = req->args_len;
    x->env = req->env;
    x->env_len = req->env_len;
    x->startup = req->startup;
    x->startup_len = req->startup_len;
    int r = exec_strings_check(x->args, x->args_len, C2O_ARGSX_MAX, C2O_ARGCX_MAX);
    if (r <= 0) return r ? r : C2O_EINVAL;
    x->argc = (uint32_t)r;
    if ((r = exec_strings_check(x->env, x->env_len, C2O_ARGSX_MAX, C2O_ARGCX_MAX)) < 0) return r;
    x->envc = (uint32_t)r;
    if (req->startup_len > C2O_STARTUP_MAX || (req->startup_len && !req->startup)) return C2O_E2BIG;

    const struct binfmt *fmt = 0;
    struct cwd *cw = caller ? process_cwd_get(caller) : 0;   /* K10: another thread may chdir */
    int run;
    r = read_file(cwd_str(cw), req->path, &b->file, &b->len, &run);
    cwd_put(cw);
    if (r) return r;
    if ((r = runnable(b->file, b->len, run))) {
    } else if (!(b->img = kmalloc(sizeof *b->img))) r = C2O_ENOMEM;
    else r = load(b->file, b->len, req->path, b->img, &fmt);
    if (!r && exec_image_check(b->img, b->len, 0, 0) == EXEC_IMG_ENAME) r = C2O_ENOEXEC;
    if (!r && !(x->pers = personality_get(b->img->personality))) {
        kprintf("c2o: proc: %s: no personality '%s'\n", req->path, b->img->personality);
        r = C2O_ENOEXEC;
    }
    x->img = b->img;
    if (!r && uvm_init(&b->vm, KERNEL_VBASE)) r = C2O_ENOMEM;
    if (!r) b->vm.top = USER_IMAGE_TOP - random_below(UVM_TOP_STEPS) * UVM_TOP_STEP;   /* K10 */
    b->magic = XBUILD_MAGIC;
    stage(b, XB_FIXUP);
    if (!r) r = place(b, b->file, b->len, req->path, b->img, fmt, b->img->slide, 1, &x->slide);
    if (fmt) binfmt_put(fmt);
    free_file(b->file, b->len);
    b->file = 0;
    if (r) return r;

    const struct pers_ops *ops = x->pers->ops;
    x->entry = b->img->entry + x->slide;
    x->stack_top = USER_STACK_TOP;
    uint64_t def = EXEC_STACK_DEFAULT;
    if (!(ops && ops->build_stack) && native_need(x) + 0x4000 > def) def = (native_need(x) + 0x4000 + 0xffff) & ~0xffffull;
    x->stack_size = b->img->stack_size ? b->img->stack_size : def;
    /* Committed stack pages appear on first touch (part b), so the
     * default commits all of it; the rest of a bigger size stays reserved. */
    x->stack_commit = b->img->stack_commit ? b->img->stack_commit : x->stack_size;
    if (x->stack_commit > x->stack_size) x->stack_commit = x->stack_size;

    stage(b, XB_SETUP);
    if (ops && ops->exec_setup && (r = ops->exec_setup(x))) return r < 0 ? r : C2O_ENOEXEC;
    stage(b, XB_STACK);
    if ((r = map_stack(b))) return r;
    x->sp = x->stack_top;
    if (ops && ops->build_stack) {
        if ((r = ops->build_stack(x))) return r < 0 ? r : C2O_ENOEXEC;
    } else if ((r = native_stack(b))) {
        return r;
    }
    stage(b, XB_DONE);
    if ((x->entry & 3) || !uvm_executable(&b->vm, x->entry)) {
        kprintf("c2o: proc: %s: start address %p isn't executable\n", req->path, (void *)x->entry);
        return C2O_ENOEXEC;
    }
    /* New code: clean it to the point of unification through the kernel's
     * view, then drop every CPU's instruction cache (HVF has real caches;
     * TCG hides a missing step). */
    uvm_clean_exec(&b->vm);
    __asm__ volatile("dsb ish\n ic ialluis\n dsb ish\n isb" : : : "memory");
    return 0;
}

void exec_build_end(struct exec_build *b, int ok) {
    struct exec_ctx *x = &b->x;
    if (b->counted) uthread_current()->building--;
    b->counted = 0;
    if (!ok) {
        if (x->pers_data && x->pers && x->pers->ops && x->pers->ops->exit)
            x->pers->ops->exit(x->proc, x->pers_data, PERS_EXIT_ABORT);
        x->pers_data = 0;
        if (b->vm.pt.root) uvm_destroy(&b->vm);
        if (x->pers) personality_put(x->pers);
        x->pers = 0;
    }
    b->magic = 0;
    free_file(b->file, b->len);
    kfree(b->img);
    b->file = 0;
    b->img = 0;
    x->img = 0;
}
