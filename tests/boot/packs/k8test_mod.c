/* The K8 boot tests' kernel module: a personality "k8test" (gate svc #0x7C,
 * number in x16, Darwin-style carry-flag errors) that uses every hook of
 * personality services v2, reaching the kernel only through the service
 * table (services.h). Our own code.
 *
 * exec_setup: private data; a page with the start-up block at a hint; a
 *   guard range; the interpreter /bin/k8interp mapped at a slide (the
 *   program starts there); a 256 KiB stack with 64 KiB committed.
 *   A start-up block "FAIL" makes it fail after making its data;
 *   "BADENTRY" points the start at the (not executable) start-up page.
 * build_stack: its own layout: argv and envp vectors and an extra string
 *   pushed with exec_push; x0 = the main program's entry, x1 = the page,
 *   x2 = argc, x3 = argv, x4 = envp, x5 = the main slide, x6 = the
 *   interpreter's slide, x7 = the extra string.
 * thread_start: x18 = 0x18181818 plus the pid.
 * thread_exit: counts; armed by call 10, it kills the process again.
 * exit: logs why, frees the data.
 * Calls (x16): 2 exit(value), 3 getpid, 4 count (per-process counter in
 *   the private data), 6 cpu, 9 evil (sets every SPSR bit it may not),
 *   11-14 vm_map / vm_query / vm_protect / vm_unmap (part b), and
 *   100 + n: native call n through svc_native, the result in carry style.
 *   Anything else kills the process with C2O_STATUS_BADSYS (-130). */
#include "c2o_abi.h"
#include "module.h"
#include "services.h"
#include "trap.h"

#define K8_MAGIC 0x6b38646174610000ull   /* "k8data" */
#define K8_PAGE_HINT 0x7e000000ull
#define K8_INTERP_HINT 0x20000000ull
#define K8_GUARD 0x30000000ull

static const struct c2o_services *S;
static int exits[3], setups, thread_exits;

struct k8data {
    uint64_t magic;
    int pid;
    long count;
    uint64_t main_entry, main_slide, interp_slide, page;
    int kill_in_thread_exit;   /* call 10: thread_exit ends the process again */
};

static long map_error(long err) {
    switch (err) {
    case C2O_EBADF: return 9;       /* EBADF in BSD numbering */
    case C2O_ENOENT: return 2;
    case C2O_EFAULT: return 14;
    default: return 100 - err;
    }
}

static int k8_setup(struct exec_ctx *x) {
    setups++;
    struct k8data *d = S->kmalloc(sizeof *d);
    if (!d) return C2O_ENOMEM;
    *d = (struct k8data){ K8_MAGIC, S->proc_pid(x->proc), 0, x->entry, x->slide, 0, 0, 0 };
    x->pers_data = d;
    S->kprintf("c2o: k8test: setup pid %d argc %u envc %u start-up %lu bytes, main slid by 0x%lx\n", d->pid,
               x->argc, x->envc, (unsigned long)x->startup_len, (unsigned long)x->slide);
    if (x->startup_len == 5 && !__builtin_memcmp(x->startup, "FAIL", 5)) return C2O_EINVAL;
    if (x->startup_len) {
        uint64_t va = K8_PAGE_HINT, size = (x->startup_len + 0xfff) & ~0xfffull;
        if (S->exec_map(x, &va, size, SEG_R, 0) || S->exec_write(x, va, x->startup, x->startup_len))
            return C2O_ENOMEM;
        d->page = va;
    }
    /* A fixed map into a guard range must fail; W+X always. */
    uint64_t g = K8_GUARD;
    if (S->exec_reserve(x, K8_GUARD, 0x10000) || S->exec_map(x, &g, 0x1000, SEG_R, EXEC_MAP_FIXED) != C2O_EINVAL)
        return C2O_EINVAL;
    g = 0;
    if (S->exec_map(x, &g, 0x1000, SEG_W | SEG_X, 0) != C2O_EINVAL) return C2O_EINVAL;
    struct exec_loaded ld;
    int r = S->exec_load_image(x, "/bin/k8interp", K8_INTERP_HINT, &ld);
    if (r) return r;
    d->interp_slide = ld.slide;
    S->kprintf("c2o: k8test: interpreter at 0x%lx-0x%lx (hint 0x%lx)\n", (unsigned long)ld.lo, (unsigned long)ld.hi,
               (unsigned long)K8_INTERP_HINT);
    x->entry = ld.entry;
    /* "BADENTRY": start in the (not executable) start-up page: refused. */
    if (x->startup_len == 9 && !__builtin_memcmp(x->startup, "BADENTRY", 9)) x->entry = d->page;
    x->stack_size = 0x40000;
    x->stack_commit = 0x10000;
    return 0;
}

/* Push a NULL-terminated vector of the strings in block [s, s+len), the
 * strings themselves already on the stack at at. */
static int push_vec(struct exec_ctx *x, const char *s, uint64_t len, uint64_t at, uint64_t *out) {
    uint64_t ptrs[64];
    int n = 0;
    for (uint64_t i = 0; i < len && n < 63; i++)
        if (i == 0 || !s[i - 1]) ptrs[n++] = at + i;
    ptrs[n++] = 0;
    return S->exec_push(x, ptrs, (uint64_t)n * 8, out);
}

static int k8_stack(struct exec_ctx *x) {
    struct k8data *d = x->pers_data;
    static const char extra[] = "k8=hello";
    uint64_t sargs, senv, sextra, vargv, venv;
    int r;
    if ((r = S->exec_push(x, x->args, x->args_len, &sargs)) || (r = S->exec_push(x, x->env, x->env_len, &senv)) ||
        (r = S->exec_push(x, extra, sizeof extra, &sextra)))
        return r;
    if ((r = push_vec(x, x->env, x->env_len, senv, &venv)) || (r = push_vec(x, x->args, x->args_len, sargs, &vargv)))
        return r;
    x->reg[0] = d->main_entry;
    x->reg[1] = d->page;
    x->reg[2] = x->argc;
    x->reg[3] = vargv;
    x->reg[4] = venv;
    x->reg[5] = d->main_slide;
    x->reg[6] = d->interp_slide;
    x->reg[7] = sextra;
    return 0;
}

static void k8_thread_start(struct process *p, struct trap_frame *f) {
    f->x[18] = 0x18181818ull + (uint64_t)S->proc_pid(p);
    f->spsr = 0x3c5;   /* tries EL1h with everything masked: the kernel must ignore it */
}

static void k8_thread_exit(struct process *p) {
    thread_exits++;
    struct k8data *d = S->proc_data(p);
    if (d && d->kill_in_thread_exit) {
        d->kill_in_thread_exit = 0;
        S->proc_kill(-131);   /* ends it again from inside its end: the first status stands */
    }
}

static void k8_exit(struct process *p, void *data, int why) {
    struct k8data *d = data;
    if (why >= 0 && why < 3) exits[why]++;
    S->kprintf("c2o: k8test: exit hook pid %d why %d data %s count %ld\n", S->proc_pid(p), why,
               d && d->magic == K8_MAGIC ? "ok" : "BAD", d ? d->count : -1);
    if (d) d->magic = 0;
    S->kfree(d);
}

static void dispatch(struct trap_frame *f) {
    uint64_t nr = f->x[16];
    struct k8data *d = S->proc_data(S->proc_current());
    switch (nr) {
    case 2: S->proc_exit((uint32_t)f->x[0]);
    case 3: S->svc_result(f, S->proc_pid(S->proc_current())); return;
    case 4: S->svc_result(f, d && d->magic == K8_MAGIC ? ++d->count : -1000); return;
    case 6: S->svc_result(f, S->cpu_id()); return;
    case 10:
        if (d) d->kill_in_thread_exit = 1;
        S->svc_result(f, 0);
        return;
    case 11:   /* part b: vm_map through the service table */
        if (S->size < __builtin_offsetof(struct c2o_services, vm_query) + sizeof S->vm_query) {
            S->svc_result(f, C2O_ENOSYS);
            return;
        }
        S->svc_result(f, S->vm_map(f->x[0], f->x[1], (unsigned)f->x[2], (unsigned)f->x[3], (long)f->x[4], f->x[5]));
        return;
    case 12: { /* vm_query(va, user struct c2o_vminfo *) */
        struct c2o_vminfo in;
        long r = S->vm_query(f->x[0], &in);
        if (!r && S->copy_to_user(f->x[1], &in, sizeof in)) r = C2O_EFAULT;
        S->svc_result(f, r);
        return;
    }
    case 13: S->svc_result(f, S->vm_protect(f->x[0], f->x[1], (unsigned)f->x[2])); return;
    case 14: S->svc_result(f, S->vm_unmap(f->x[0], f->x[1])); return;
    case 9:
        /* EL1h, DAIF masked, single step, PAN, IL: none may survive; C may. */
        f->spsr |= 0x3c5 | (1ull << 21) | (1ull << 22) | (1ull << 20) | (1ull << 29);
        f->x[0] = 9;
        return;
    default:
        if (nr >= 100 && nr < 100 + 64) {
            S->svc_result(f, S->svc_native(f, nr - 100));
            return;
        }
        S->kprintf("c2o: k8test: unknown call %lu\n", (unsigned long)nr);
        S->proc_kill(C2O_STATUS_BADSYS);
    }
}

static const struct pers_ops ops = {
    .version = PERS_OPS_VERSION,
    .flags = PERS_TPIDRRO_CPU,
    .ret = PERS_RET_CARRY,
    .map_error = map_error,
    .exec_setup = k8_setup,
    .build_stack = k8_stack,
    .thread_start = k8_thread_start,
    .thread_exit = k8_thread_exit,
    .exit = k8_exit,
};
static const struct personality k8 = { "k8test", 0x7C, 16, dispatch, &ops };

static int k8_init(void) {
    S = c2o_services(C2O_SERVICES_VERSION);
    if (!S || S->size < sizeof *S || c2o_services(C2O_SERVICES_VERSION + 1)) return -1;
    S->kprintf("c2o: k8test module: services v%u (%u bytes), registering k8test (svc #0x7c)\n", S->version, S->size);
    return S->personality_register(&k8);
}

static void k8_fini(void) {
    int r = S->personality_unregister(&k8);
    S->kprintf("c2o: k8test module: exit after %d setups, %d thread exits; exit hooks process %d exec %d abort %d "
               "(unregister %d)\n", setups, thread_exits, exits[0], exits[1], exits[2], r);
}

const struct c2o_module c2o_module = { MODULE_MAGIC, MODULE_API_VERSION, "k8test", k8_init, k8_fini };
