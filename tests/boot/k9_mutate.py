#!/usr/bin/env python3
"""K9 mutation checks (threads, futex waits, signals, pipes). Our own code.
Run in a scratch copy, never the worktree, at low priority:
    rsync -a --exclude .git --exclude /build ./ SCRATCH/ && cp -cR build SCRATCH/build
    cd SCRATCH && nice -n 15 python3 -u tests/boot/k9_mutate.py SCRATCH [ids...]
Each mutant edits one spot from a pristine backup. Host mutants rebuild and
run the host test that covers the file; boot mutants rebuild the kernel and
run the K9 boot cases (plus the K5/K6 ones they touch). Files are restored
in finally, at exit and on signals. A mutant is caught when its tests fail
(or time out)."""
import atexit, os, signal, subprocess, sys
ROOT = sys.argv[1]; ONLY = sys.argv[2:]
os.chdir(ROOT)
env = dict(os.environ, PATH=os.environ["PATH"] + ":/opt/homebrew/opt/llvm/bin")
def host(t):
    return f"rm -f build/host/{t} && nice -n 15 make build/host/{t} >/dev/null 2>&1 && build/host/{t}"
H_SIG, H_PIPE, H_VFS, H_ELF = host("test_sigstate"), host("test_pipebuf"), host("test_vfs"), host("test_elf")
BOOT = ("ONLY='^(k9-uthreads|k9-futex|k9-signals|k9-pipes|k9-stress|k9-stress-1cpu|k9-all-1cpu|user-badptr|"
        "user-fs|user-tty|shell)$' nice -n 15 sh tests/boot/run.sh build/c2o.img")
SS, PB, V, PE = "kernel/core/sigstate.c", "kernel/fs/pipebuf.c", "kernel/fs/vfs.c", "kernel/core/personality.c"
UT, SG, FX, SC = "kernel/core/uthread.c", "kernel/core/signal.c", "kernel/core/futex.c", "kernel/core/sched.c"
PI, VC, P, SY = "kernel/fs/pipe.c", "kernel/core/vmcall.c", "kernel/core/process.c", "kernel/core/syscall.c"
MUT = [
    # ---- pure rules, host tests ----
    ("sanitize-spsr", SS, "    f->spsr &= SIG_NZCV;\n    return f->elr < USER_TOP ? 0 : -1;", "    return f->elr < USER_TOP ? 0 : -1;", H_SIG),
    ("sanitize-pc", SS, "    f->spsr &= SIG_NZCV;\n    return f->elr < USER_TOP ? 0 : -1;", "    f->spsr &= SIG_NZCV;\n    return 0;", H_SIG),
    ("uc-pstate", SS, "    f->spsr = uc->pstate & SIG_NZCV;", "    f->spsr = uc->pstate;", H_SIG),
    ("uc-pc", SS, "    if (uc->pc >= USER_TOP || uc->flags) return -1;", "    if (uc->flags) return -1;", H_SIG),
    ("uc-flags", SS, "    if (uc->pc >= USER_TOP || uc->flags) return -1;", "    if (uc->pc >= USER_TOP) return -1;", H_SIG),
    ("mask-kill", SS, "    *mask = m & SIG_BLOCKABLE;", "    *mask = m & SIG_ALL;", H_SIG),
    ("pick-kill", SS, "~(mask & SIG_BLOCKABLE)", "~mask", H_SIG),
    ("action-restorer", SS, "return user_addr(a->handler) && user_addr(a->restorer) ? 0 : C2O_EINVAL;", "return user_addr(a->handler) ? 0 : C2O_EINVAL;", H_SIG),
    ("action-kill", SS, "if (!sig_valid(sig) || sig == C2O_SIGKILL) return C2O_EINVAL;", "if (!sig_valid(sig)) return C2O_EINVAL;", H_SIG),
    ("action-flags", SS, "    if (a->flags & ~(uint64_t)(C2O_SA_ONSTACK | C2O_SA_RESETHAND | C2O_SA_NODEFER)) return C2O_EINVAL;\n", "", H_SIG),
    ("nodefer", SS, "    if (!(a->flags & C2O_SA_NODEFER)) m |= C2O_SIGBIT(sig);\n", "", H_SIG),
    ("frame-align", SS, "    uint64_t at = (top - size) & ~15ull;", "    uint64_t at = top - size;", H_SIG),
    ("frame-alt-nested", SS, "        top = on_alt ? sp : alt_base + alt_size;", "        top = alt_base + alt_size;", H_SIG),
    ("frame-min", SS, "    return at >= lo && at >= USER_MIN ? at : 0;", "    return at;", H_SIG),
    ("fault-bus", SS, "        return (esr & 0x3f) == DFSC_ALIGN ? C2O_SIGBUS : C2O_SIGSEGV;", "        return C2O_SIGSEGV;", H_SIG),
    ("chld-default", SS, "    return sig == C2O_SIGCHLD ? SIGACT_IGNORE : SIGACT_TERM;", "    return SIGACT_TERM;", H_SIG),
    ("ring-read-wrap", PB, "    return used < run ? used : run;", "    return used;", H_PIPE),
    ("ring-write-wrap", PB, "    return space < run ? space : run;", "    return space;", H_PIPE),
    ("fd-get-noref", V, "    if (f) vfs_dup(f);\n    FD_UNLOCK(t);\n    return f;", "    FD_UNLOCK(t);\n    return f;", H_VFS),
    ("dup2-keep-old", V, "    if (old) vfs_close(old);   /* outside the table's lock: it may be the last reference */", "    (void)old;", H_VFS),
    ("fdcopy-unchecked", V, "        if (map[i] >= 0 && (!fd_ok(map[i]) || !file_at(src, map[i]))) r = C2O_EBADF;", "        if (map[i] >= C2O_FD_MAX) r = C2O_EBADF;", H_VFS),
    ("install2-half", V, "        if (j < 0) *slot_of(t, i) = 0;", "        (void)0;", H_VFS),
    ("ops-v1-hooks", PE, "return p && p->ops && p->ops->version >= 2 ? p->ops->fault : 0;", "return p && p->ops ? p->ops->fault : 0;", H_ELF),
    ("ops-version", PE, "if (o->version < 1 || o->version > PERS_OPS_VERSION || o->reserved", "if (o->reserved", H_ELF),
    # ---- threads ----
    ("reaper-no-join", UT, "        if (thread_join(u->t, 0)) panic(\"reaper: can't join thread %d\", u->tid);", "        (void)0;", BOOT),
    ("single-no-wait", UT, "        if (n == 1) return 0;\n        waitq_wait(&p->thread_wq, seq);", "        (void)n; (void)seq;\n        return 0;", BOOT),
    ("single-no-kill", UT, "            u->killed = 1;\n            if (u->t) thread_interrupt(u->t);", "            (void)0;", BOOT),
    ("single-no-interrupt", UT, "            u->killed = 1;\n            if (u->t) thread_interrupt(u->t);", "            u->killed = 1;", BOOT),
    ("kill-no-interrupt", UT, "        if (u->state == UT_LIVE && u->t) thread_interrupt(u->t);\n    return 0;", "        if (u->state == UT_LIVE && u->t) (void)0;\n    return 0;", BOOT),
    ("clear-tid-no-wake", UT, "futex_wake(p, ut->clear_tid, 1);", "(void)0;", BOOT),
    ("join-no-count-out", UT, "    u->joined = 2;\n    count_out(u);", "    u->joined = 2;", BOOT),
    ("create-no-limit", UT, "p->nrecords >= C2O_THREAD_MAX", "p->nrecords >= C2O_THREAD_MAX * 4", BOOT),
    ("start-no-attn", UT, "    t->attn = 1;                     /* killed, or a signal, before its first instruction? */\n", "", BOOT),
    ("exec-no-single", P, "    if (uthread_single(0)) {", "    if (0) {", BOOT),
    ("exit-no-single", P, "    if (uthread_single(1)) uthread_die();\n    if (!me->exiting", "    if (!me->exiting", BOOT),
    ("switch-fp-shared", P, "        fpsimd_load(&ub->fp);", "        fpsimd_load(&b->threads->fp);", BOOT),
    # ---- scheduler ----
    ("interrupt-no-wake", SC, "    if (t->intr && (t->state == T_BLOCKED || t->state == T_SLEEPING))\n        unblock(t, SCHED_INTR);\n    else if", "    if (0)\n        unblock(t, SCHED_INTR);\n    else if", BOOT),
    ("interrupt-no-ipi", SC, "        irq_send_ipi((unsigned)t->cpu, SGI_WAKE);   /* the interrupt brings it into the kernel */", "        (void)0;", BOOT),
    ("block-ignores-attn", SC, "    if (intr && cur->attn) {", "    if (0) {", BOOT),
    ("tick-keeps-queue", SC, "        wq_unlink(t);                       /* a timed block on a queue: off it too */", "        (void)0;", BOOT),
    ("return-check-once", UT, "        __atomic_store_n(&t->attn, 0, __ATOMIC_SEQ_CST);\n        irq_enable_local();\n        attention(f);\n        irq_disable_local();\n    }", "        __atomic_store_n(&t->attn, 0, __ATOMIC_SEQ_CST);\n        irq_enable_local();\n        attention(f);\n        irq_disable_local();\n        return;\n    }", BOOT),
    # ---- futex ----
    ("futex-no-mask", FX, "    if (v != (expected & mask)) return C2O_EAGAIN;", "    (void)mask;\n    if (v != expected) return C2O_EAGAIN;", BOOT),
    ("futex-late-seq", FX, "    int r = sched_block(q, seq, deadline, 1);", "    int r = sched_block(q, waitq_seq(q) + 0 * seq, deadline, 1);", BOOT),
    ("futex-no-timeout", FX, "    uint64_t deadline = timeout_ns == C2O_FUTEX_FOREVER ? 0 : sched_deadline_ns(timeout_ns);", "    uint64_t deadline = 0;", BOOT),
    # ---- signals ----
    ("deliver-no-mask", SG, "    ut->sigmask = sig_handler_mask(ut->sigmask, sig, act);", "    (void)sig_handler_mask;", BOOT),
    ("restore-no-fp", SG, "    fp_from_uc(ut, uc);\n", "    (void)fp_from_uc;\n", BOOT),
    ("restore-result-over", SG, "    ut->exec_done = 1;                       /* the frame is the program's now: no result over x0 */", "    (void)0;", BOOT),
    ("restore-no-mask", SG, "    ut->sigmask = uc->sigmask & SIG_BLOCKABLE;", "    (void)0;", BOOT),
    ("send-wrong-thread", SG, "        if (u->state == UT_LIVE && !u->dying && !(u->sigmask & bit)) return u;", "        if (u->state == UT_LIVE && !u->dying && (bit || 1)) return u;", BOOT),
    ("no-rehome-on-block", SG, "    if (!r && (ut->sigmask & ~before)) signal_rehome_locked(ut->p);   /* blocked now: someone else may take it */\n", "", BOOT),
    ("die-not-dying", UT, "    else ut->dying = 1;\n", "", BOOT),
    ("last-ignores-kill", UT, "    if (last && kill) process_exit_status(status, kill_value);\n", "    (void)kill; (void)status; (void)kill_value;\n", BOOT),
    ("pipe-ino-pointer", PI, "    st->ino = pp->id;                  /* never a kernel address */", "    st->ino = (uint64_t)(uintptr_t)pp;", BOOT),
    ("io-no-pieces", VC, "    if (to_user && len > piece) len = piece;\n", "", BOOT),
    ("fd-close-file-any", V, "    int ours = g && g == f;", "    int ours = g != 0;", H_VFS),
    ("mask-no-attn", SG, "    if (more) thread_current()->attn = 1;   /* unblocked something pending: see to it before EL0 */", "    (void)more;", BOOT),
    ("guard-no-signal", SG, "        if (caught(C2O_SIGSEGV, &act)) {", "        if (0) {", BOOT),
    ("altstack-ignored", SG, "        uint64_t at = sig_frame_addr(f->sp_el0, ut->alt_base, ut->alt_size, (act->flags & C2O_SA_ONSTACK) != 0,", "        uint64_t at = sig_frame_addr(f->sp_el0, ut->alt_base, ut->alt_size, 0,", BOOT),
    ("exec-keeps-handlers", SG, "        if (sig_disposition(s, &p->sigact[s]) == SIGACT_HANDLER) p->sigact[s] = (struct c2o_sigaction){ 0, 0, 0, 0 };", "        (void)s, (void)p;", BOOT),
    # ---- pipes, I/O, the address-space lock ----
    ("pipe-split-small", PI, "        uint64_t need = !done && n <= C2O_PIPE_ATOMIC ? n : 1;", "        uint64_t need = 1;", BOOT),
    ("pipe-no-epipe", PI, "        if (!__atomic_load_n(&pp->readers, __ATOMIC_ACQUIRE)) {", "        if (0) {", BOOT),
    ("pipe-no-eof", PI, "        if (!open) return 0;                          /* no data and nobody to write more */", "        (void)open;", BOOT),
    ("pipe-no-wake-writer", PI, "            if (got) waitq_wake_all(&pp->wq);", "            (void)got;", BOOT),
    ("pipe-uninterruptible", PI, "        if (waitq_wait_intr(&pp->rq, seq) == SCHED_INTR) return C2O_EINTR;", "        waitq_wait(&pp->rq, seq);", BOOT),
    ("tty-uninterruptible", "kernel/core/tty.c", "        if (waitq_wait_intr(&readers, seq) == SCHED_INTR) return C2O_EINTR;", "        waitq_wait(&readers, seq);", BOOT),
    ("wait-uninterruptible", P, "        if (waitq_wait_intr(q, seq) == SCHED_INTR) return C2O_EINTR;   /* K9: a signal or a kill */", "        waitq_wait(q, seq);", BOOT),
    ("io-no-prefix", VC, "    if (to_user && !(len = writable_prefix(p, buf, len))) return C2O_EFAULT;", "    (void)writable_prefix;", BOOT),
    ("ua-no-lock", VC, "    kmutex_lock(&p->vm_lock);\n    return 1;", "    return 0;", BOOT),
    ("fault-unlocked", VC, "    kmutex_lock(&p->vm_lock);\n    uint64_t hits", "    uint64_t hits", BOOT),
    ("sys-read-leak", SY, "    long r = vm_vfs_io(p, fl, f->x[1], f->x[2], 1);\n    vfs_close(fl);", "    long r = vm_vfs_io(p, fl, f->x[1], f->x[2], 1);", BOOT),
]
backups = {}
def restore():
    for p, d in backups.items():
        open(p, "w").write(d)
atexit.register(restore)
for sg in (signal.SIGINT, signal.SIGTERM):
    signal.signal(sg, lambda *_: (restore(), sys.exit(1)))
counts = {}
for mid, path, old, new, test in MUT:
    if ONLY and mid not in ONLY: continue
    backups.setdefault(path, open(path).read())
    src = backups[path]
    if src.count(old) != 1:
        res = "BADMUT"
    else:
        try:
            open(path, "w").write(src.replace(old, new))
            if test is BOOT and subprocess.run("nice -n 15 make -j3 all", shell=True, capture_output=True, env=env,
                                               timeout=900).returncode:
                res = "NOBUILD"
            else:
                r = subprocess.run(test, shell=True, capture_output=True, env=env, timeout=1800)
                out = r.stdout.decode(errors="replace") + r.stderr.decode(errors="replace")
                failed = r.returncode != 0 or "FAIL" in out or "failed" in out.replace(", 0 failed", "")
                res = "CAUGHT" if failed else "SURVIVED"
        except subprocess.TimeoutExpired:
            res = "CAUGHT(timeout)"
        finally:
            open(path, "w").write(src)
    counts[res] = counts.get(res, 0) + 1
    print(f"{res:16} {mid}", flush=True)
print("summary:", counts)
