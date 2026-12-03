/* The K9 boot tests' module: a personality "k9test" (svc #0x7B, number in
 * x8) with version 2 ops, talking to the kernel only through the service
 * table, the way the Windows and Mac modules will:
 *   fault hook   BRK and data aborts go to the program's handler with a
 *                record and a saved context below sp (SEH-style), with a
 *                forged SPSR the kernel must clean; UDF is refused (kill);
 *                guard pages are counted; "bad pc" mode points the frame at
 *                the kernel (the kernel must kill)
 *   signal hook  its own frame: the context below sp, x0 = sig, x1 = &uc
 *   thread_start x18 = the thread's personality data
 * Calls: native ones below 100 pass through; 200 frame_restore(uc),
 * 201 set the handler, 202 thread_create(req, data), 203 thread_data,
 * 204 guard hits, 205 bad-pc mode, 206 frame_capture into a user context.
 * Our own code. */
#include "c2o_abi.h"
#include "module.h"
#include "personality.h"
#include "services.h"
#include "trap.h"

static const struct c2o_services *S;
static uint64_t handler;     /* one test program at a time */
static long guard_hits;
static int bad_pc;

/* What the handler gets at x0: the exception and the context to resume. */
struct k9rec {
    uint64_t kind, access, esr, far, brk, growth;
    struct c2o_ucontext uc;
};

static int fault(struct process *p, struct trap_frame *f, const struct pers_fault *in) {
    (void)p;
    if (in->kind == PERS_EXC_GUARD) {
        __atomic_fetch_add(&guard_hits, 1, __ATOMIC_RELAXED);
        return 0;                                   /* native rule: the access goes ahead */
    }
    if (in->kind == PERS_EXC_ILLEGAL) return -1;    /* refuse: the kernel kills */
    if (!handler) return 0;
    struct k9rec r;
    r.kind = in->kind;
    r.access = in->access;
    r.esr = in->esr;
    r.far = in->far;
    r.brk = in->brk;
    r.growth = in->growth;
    S->frame_capture(f, &r.uc);
    uint64_t at = (f->sp_el0 - 128 - sizeof r) & ~15ull;   /* below a red zone */
    if (S->copy_to_user(at, &r, sizeof r)) return -1;
    f->x[0] = at;
    f->x[30] = 0;
    f->sp_el0 = at;
    f->elr = bad_pc ? 0xffff000040200000ull : handler;
    f->spsr = 0xf00003c5ull | (1ull << 21) | (1ull << 22);   /* EL1h, DAIF, SS, PAN: only NZCV may survive */
    return 1;
}

static int sig(struct process *p, struct trap_frame *f, const struct pers_signal *d) {
    (void)p;
    uint64_t at = (f->sp_el0 - sizeof d->uc) & ~15ull;
    if (S->copy_to_user(at, &d->uc, sizeof d->uc)) return -1;
    f->x[0] = (uint64_t)d->sig;
    f->x[1] = at;
    f->x[2] = (uint64_t)d->info.code;
    f->x[30] = d->act.restorer;
    f->sp_el0 = at;
    f->elr = d->act.handler;
    f->spsr = 0x3c5;
    return 0;
}

static void thread_start(struct process *p, struct trap_frame *f) {
    (void)p;
    f->x[18] = (uint64_t)(uintptr_t)S->thread_data();
}

static void dispatch(struct trap_frame *f) {
    uint64_t nr = f->x[8];
    if (nr < 100) {
        S->svc_result(f, S->svc_native(f, nr));
        return;
    }
    struct c2o_ucontext uc;
    struct c2o_thread_req req;
    switch (nr) {
    case 200:
        if (S->copy_from_user(&uc, f->x[0], sizeof uc)) {
            S->svc_result(f, C2O_EFAULT);
            return;
        }
        {
            int r = S->frame_restore(f, &uc);
            if (r) S->svc_result(f, r);
        }
        return;
    case 201: handler = f->x[0]; S->svc_result(f, 0); return;
    case 202:
        if (S->copy_from_user(&req, f->x[0], sizeof req)) {
            S->svc_result(f, C2O_EFAULT);
            return;
        }
        S->svc_result(f, S->thread_create(&req, (void *)(uintptr_t)f->x[1]));
        return;
    case 203: S->svc_result(f, (long)(uintptr_t)S->thread_data()); return;
    case 204: S->svc_result(f, guard_hits); return;
    case 205: bad_pc = 1; S->svc_result(f, 0); return;
    case 207: S->svc_result(f, S->thread_terminate((int)f->x[0], (uint32_t)f->x[1])); return;
    case 206:
        S->frame_capture(f, &uc);
        S->svc_result(f, S->copy_to_user(f->x[0], &uc, sizeof uc) ? C2O_EFAULT : 0);
        return;
    default:
        S->proc_kill(C2O_STATUS_BADSYS);
    }
}

static const struct pers_ops ops = {
    .version = PERS_OPS_VERSION,
    .ret = PERS_RET_NATIVE,
    .thread_start = thread_start,
    .fault = fault,
    .signal = sig,
};
static const struct personality k9 = { "k9test", 0x7B, 8, dispatch, &ops };

static int k9_init(void) {
    S = c2o_services(C2O_SERVICES_VERSION);
    if (!S || S->size < sizeof *S) return -1;
    handler = 0;
    guard_hits = 0;
    bad_pc = 0;
    S->kprintf("c2o: k9test module: registering k9test (svc #0x7b), pers_ops v%u\n", ops.version);
    return S->personality_register(&k9);
}

static void k9_fini(void) { S->personality_unregister(&k9); }

const struct c2o_module c2o_module = { MODULE_MAGIC, MODULE_API_VERSION, "k9test", k9_init, k9_fini };
