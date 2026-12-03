#!/usr/bin/env python3
"""K11b mutation checks (deadlines, timers, wait_many, channels, the urgent
class). Our own code. Run in a scratch copy, never the worktree, at low
priority:
    rsync -a --exclude .git --exclude /build --exclude .claude ./ SCRATCH/
    cd SCRATCH && nice -n 15 python3 -u tests/boot/k11b_mutate.py SCRATCH [ids...]
Each mutant edits one spot. Host mutants run the host test that covers it,
boot mutants rebuild the kernel and run the K11b cases named. A mutant is
caught when its tests fail; timing mutants are judged by the strict cases
under Apple's hypervisor (K11B_HVF=1), not by emulated timings. Files are restored in finally and on signals. A
boot that failed only on the K2 timer self-check (a busy machine) is run
again, so it doesn't count as caught."""
import os, signal, subprocess, sys
ROOT = sys.argv[1]; ONLY = sys.argv[2:]
if os.path.exists(os.path.join(ROOT, ".git")):
    sys.exit("refusing to mutate a git checkout: copy it to a scratch folder first")
os.chdir(ROOT)
env = dict(os.environ, PATH=os.environ["PATH"] + ":/opt/homebrew/opt/llvm/bin")
signal.signal(signal.SIGTERM, lambda *a: sys.exit(1))
def host(t):
    return f"rm -f build/host/{t} && nice -n 15 make build/host/{t} >/dev/null 2>&1 && build/host/{t}"
def boot(rx):
    return ("BOOT", f"K11B_HVF=1 ONLY='^({rx})$' nice -n 15 sh tests/boot/run.sh build/c2o.img")
RQ, TS, CL, CQ, VF = host("test_runq"), host("test_timerst"), host("test_clock"), host("test_chan"), host("test_vfs")
DL = boot("k11b-deadlines-1cpu|k11b-timers-1cpu|k11b-strict-deadlines-(1|4)cpu")
TM = boot("k11b-timers-(1|4)cpu|k11b-strict-timers-(1|4)cpu")
WT = boot("k11b-wait-(1|4)cpu")
DEV = boot("k11b-devices-1cpu")
CH = boot("k11b-channels-(1|4)cpu")
UR = boot("k11b-urgent-(1|4)cpu|k11b-strict-urgent-(1|4)cpu")
R, SC, TF, WM, C, Q, P, FX, PR, V = ("kernel/core/runq.c", "kernel/core/sched.c", "kernel/core/timerfd.c",
    "kernel/core/waitmany.c", "kernel/core/chan.c", "kernel/core/chanq.c", "kernel/fs/pipe.c", "kernel/core/futex.c",
    "kernel/core/process.c", "kernel/fs/vfs.c")
H, K = "kernel/include/timerst.h", "kernel/core/clock.c"
MUT = [
    # ---- arming and the budget (host) ----
    ("arm-zero", R, "    if (!head) head = 1;           /* 0 is \"none\" in *mine */\n", "", RQ),
    ("arm-equal", R, "if (head >= w->at) return 0;", "if (head > w->at) return 0;", RQ),
    ("arm-owner", R, "    if (w->cpu != cpu) return 0;\n", "", RQ),
    ("arm-not-due", R, "if (!*mine || *mine > now) return 0;", "if (!*mine) return 0;", RQ),
    ("ub-half", R, "return used < w / 2 ? w / 2 - used : 0;", "return used < w ? w - used : 0;", RQ),
    ("ub-window", R, "now / w == b->window ? b->used : 0", "b->used", RQ),
    ("ub-start", R, "to - (from > start ? from : start)", "to - from", RQ),
    # ---- arming (boot) ----
    ("tick-owner", SC, "    if (owner) wakearm_want(", "    (void)owner;\n    if (0) wakearm_want(", DL),
    ("arm-block", SC, "                sleepq_add(&sq, &cur->sl, deadline);\n                arm_head();\n", "                sleepq_add(&sq, &cur->sl, deadline);\n", DL),
    ("arm-timer", SC, "        sleepq_add(&sq, &t->sl, deadline);\n        arm_head();\n", "        sleepq_add(&sq, &t->sl, deadline);\n", TM),
    ("timer-cancel", SC, "    if (t->queued) sleepq_remove(&sq, &t->sl);\n", "", TM),
    ("timer-queued", SC, "            tm->queued = 0;\n", "", TM),
    ("program-wake", "kernel/drivers/timer.cpp", "    if (c->wake_at && c->wake_at < at) at = c->wake_at;\n", "", DL),
    ("program-ticked", "kernel/drivers/timer.cpp", "int ticked = c->next_deadline <= now;", "int ticked = 1;", DL),
    # ---- timers ----
    ("ts-taken", H, "    t->taken += n;\n", "", TS),
    ("ts-period", H, "(now - t->first) / t->period + 1", "(now - t->first) / t->period", TS),
    ("ts-early", H, "now < t->first", "now + 1 < t->first", TS),
    ("ts-next", H, "(!t->period && t->taken)", "(0)", TS),
    ("ts-reset", H, "    t->taken = 0;\n", "", TS),
    ("ns-ceil", K, "(r * freq + 999999999u) / 1000000000u", "r * freq / 1000000000u", CL),
    ("tf-rearm", TF, "        if (got) arm(t);\n", "", TM),
    ("tf-set-wake", TF, "        waitq_wake_all(&t->q);\n        r = 0;", "        r = 0;", TM),
    ("tf-iocheck", TF, "    if (io_check(io, sizeof got, 1)) return C2O_EFAULT;   /* a bad buffer takes nothing */\n", "", TM),
    ("tf-limit", TF, "mine < C2O_TIMER_PROC", "mine <= C2O_TIMER_PROC", TM),
    ("tf-release-cancel", TF, "    sched_timer_set(&t->tm, ~0ull);\n", "", TM),
    ("tf-period-min", TF, "    if (period && period < C2O_TIMER_PERIOD_MIN) return C2O_EINVAL;\n", "", TM),
    ("tf-rel", TF, "(flags & C2O_TIMER_REL) && deadline", "0 && deadline", TM),
    # ---- wait_many ----
    ("wm-watch", WM, "            waitq_watch(&s->watch, q, own);\n", "", WT),
    ("wm-second-look", WM, "            got = v->ops->ready(v, &q);          /* again, now that a change would be told */\n", "", WT),
    ("wm-unwatch", WM, "        for (uint64_t i = 0; i < n; i++) waitq_unwatch(&s[i].watch);\n", "", WT),
    ("wm-close", WM, "        if (s[i].f) vfs_close(s[i].f);\n", "        ;\n", WT),
    ("wm-want", WM, "got & (s->w.want | C2O_WAIT_HUP)", "got", WT),
    ("wm-hup", WM, "got & (s->w.want | C2O_WAIT_HUP)", "got & s->w.want", WT),
    ("wm-intr", WM, "            if (!r && why == SCHED_INTR) r = C2O_EINTR;\n", "", WT),
    ("wm-child", WM, "        if (own) waitq_watch(&s->watch, &p->child_wq, own);\n", "", WT),
    ("wm-futex-watch", WM, "            waitq_watch(&s->watch, futex_queue(p, s->w.id), own);\n", "", WT),
    ("wm-past", WM, "        if (deadline != ~0ull && !at) at = 1;         /* sched_block's 0 means none */\n", "", WT),
    ("wake-watch", SC, "    for (struct wq_watch *w = q->watch; w; w = w->next) wake_plain(w->to);\n}", "}", WT),
    ("wake-key-watch", SC, "        if (!w->keyed || (w->k0 == k0 && w->k1 == k1)) wake_plain(w->to);\n", "        ;\n", WT),
    ("pipe-hup", P, "r | C2O_WAIT_READ | C2O_WAIT_HUP;", "r | C2O_WAIT_READ;", WT),
    ("pipe-room", P, ">= C2O_PIPE_ATOMIC ? C2O_WAIT_WRITE", ">= 0 ? C2O_WAIT_WRITE", WT),
    ("child-live", PR, "            r = c->state == P_ZOMBIE;", "            r = 1;", WT),
    ("ldisc-ready", "kernel/core/ldisc.c", "{ return ld->head != ld->tail; }", "{ return 1; }", host("test_ldisc")),
    ("input-ready", "kernel/drivers/input.cpp", "owned[i] && owned[i]->head != owned[i]->tail;", "owned[i] != 0;", DEV),
    ("tty-queue", "kernel/core/tty.c", "unsigned tty_ready(struct waitq **q) {\n    *q = &readers;", "static struct waitq nowhere;\nunsigned tty_ready(struct waitq **q) {\n    *q = &nowhere;", DEV),
    # ---- channels: the rules (host) ----
    ("cq-own", Q, "        if (e == to || e == to->peer) return C2O_EINVAL;\n", "", CQ),
    ("cq-busy", Q, "        if (e->ends_queued) return C2O_EBUSY;\n", "", CQ),
    ("cq-inflight", Q, "    if (ends && to->inflight) return C2O_EAGAIN;\n", "", CQ),
    ("cq-closed", Q, "    if (to->closed) return C2O_EPIPE;\n", "", CQ),
    ("cq-msgs", Q, "to->msgs >= C2O_CHAN_QUEUE_MSGS", "to->msgs > C2O_CHAN_QUEUE_MSGS", CQ),
    ("cq-bytes", Q, "to->bytes + m->len > C2O_CHAN_QUEUE_BYTES", "to->bytes > C2O_CHAN_QUEUE_BYTES", CQ),
    ("cq-tail", Q, "    if (!(e->head = m->next)) e->tail = &e->head;\n", "    e->head = m->next;\n", CQ),
    ("cq-pop-ends", Q, "            e->ends_queued--;\n", "", CQ),
    ("cq-room", Q, "to->bytes + C2O_CHAN_BYTES <= C2O_CHAN_QUEUE_BYTES", "to->bytes <= C2O_CHAN_QUEUE_BYTES", CQ),
    # ---- channels (boot) ----
    ("ch-peer-wake", C, "    waitq_wake_all(&end_of(e->q.peer)->wq);\n    spin_unlock_irqrestore(&lock, f);\n    reap();", "    spin_unlock_irqrestore(&lock, f);\n    reap();", CH),
    ("ch-write-wake", C, "            waitq_wake_all(&to->wq);\n", "", CH),
    ("ch-reap", C, "    reap();\n}\n\nstatic void chan_drop", "    (void)reap;\n}\n\nstatic void chan_drop", CH),
    ("ch-reap-guard", C, "    if (t->chan_reaping) return;\n", "", CH),
    ("ch-pid", C, "    m->from.pid = p->pid;\n", "    m->from.pid = 1;\n", CH),
    ("ch-move-close", C, "            if (!r) fd_close_file(&p->fds, fds[i], keep[i]);\n", "", CH),
    ("ch-move-fail", C, "            if (!r) fd_close_file(", "            fd_close_file(", CH),
    ("ch-move-ref", C, "            vfs_close(keep[i]);\n", "            ;\n", CH),
    ("ch-fail-free", C, "        if (r) msg_free(m);\n    }\n    vfs_close(fl);", "    }\n    vfs_close(fl);", CH),
    ("ch-take-size", C, "    if (m->len > rq->len || m->nfds > rq->nfds) {", "    if (m->len > rq->len) {", CH),
    ("ch-hup", C, "    if (!m) return hup ? C2O_EPIPE : C2O_EAGAIN;", "    (void)hup;\n    if (!m) return C2O_EAGAIN;", CH),
    ("ch-quota", C, "(!ac || ac->chans < C2O_CHAN_PROC)", "1", CH),
    ("ch-quota-bytes", C, " || ac->bytes + cost(len) > cap / 4", "", CH),
    ("ch-uncharge", C, "        e->c->acct->bytes -= cost(m->len);\n", "", CH),
    ("ch-acct-free", C, "    if (!--c->acct->chans) {", "    if (!--c->acct->chans && 0) {", CH),
    ("fdn-all", V, "        if (failed) *slot_of(t, fds[k]) = 0;\n        else vfs_dup(f[k]);", "        vfs_dup(f[k]);", VF),
    ("fdn-ref", V, "        else vfs_dup(f[k]);", "        else (void)0;", VF),
    # ---- the urgent class (boot) ----
    ("ur-first", SC, "    struct rq_node *n = left ? runq_pop_for(&rq[THREAD_URGENT], (int)c->id) : 0;", "    struct rq_node *n = 0;", UR),
    ("ur-budget", SC, "    struct rq_node *n = left ? runq_pop", "    struct rq_node *n = 1 ? runq_pop", UR),
    ("ur-preempt", SC, "    if (best) make_look(best);", "    if (0) make_look(best);", UR),
    ("ur-idle-count", SC, "idle >= rq[THREAD_URGENT].count : idle != 0", "idle != 0 : idle != 0", UR),
    ("ur-ipi", SC, "    c->need_resched = 1;\n    irq_send_ipi(c->id, SGI_WAKE);                     /* also", "    c->need_resched = 1;                     /* also", UR),
    ("ur-charge", SC, "    ub_charge(&c->ub, window(), c->urgent_since, now);\n", "", UR),
    ("ur-budget-at", SC, "c->budget_at = left ? now + left : 0;", "c->budget_at = 0 * left;", UR),
    ("ur-refill", SC, "runq_has_for(&rq[THREAD_URGENT], (int)c->id) ? ub_end(&c->ub, w, now) : 0;", "0 * w;", UR),
    ("ur-last-resort", SC, "    if (!n) n = runq_pop_for(&rq[THREAD_URGENT], (int)c->id);\n    struct thread *next", "    struct thread *next", UR),
    ("ur-idle-look", SC, " || runq_has_for(&rq[THREAD_URGENT], (int)c->id)) {\n            schedule_locked();", ") {\n            schedule_locked();", UR),
    ("ur-normal-look", SC, "if (c->current->cls == THREAD_URGENT && (!left || !c->budget_at)) best = c;", "(void)0;", UR),
]
counts = {}
for mid, path, old, new, test in MUT:
    if ONLY and mid not in ONLY: continue
    src = open(path).read()
    if src.count(old) != 1:
        res = f"BAD({src.count(old)})"
    else:
        is_boot = isinstance(test, tuple)
        cmd = test[1] if is_boot else test
        try:
            open(path, "w").write(src.replace(old, new))
            if is_boot and subprocess.run("nice -n 15 make -j3", shell=True, capture_output=True, env=env, timeout=900).returncode:
                res = "NOBUILD"
            else:
                for _ in range(4):
                    r = subprocess.run(cmd, shell=True, capture_output=True, env=env, timeout=900)
                    out = r.stdout.decode(errors="replace") + r.stderr.decode(errors="replace")
                    if "timer ticks don't match" not in out: break
                bad = r.returncode != 0 or "FAIL" in out
                res = "FLAKE" if "timer ticks don't match" in out else "CAUGHT" if bad else "SURVIVED"
                if is_boot and "cases, " in out and " 0 cases" in out: res = "NOCASE"
        except subprocess.TimeoutExpired:
            res = "CAUGHT(timeout)"
        finally:
            open(path, "w").write(src)
    counts[res] = counts.get(res, 0) + 1
    print(f"{res:16} {mid}", flush=True)
subprocess.run("rm -rf build/host/test_[a-z]*", shell=True)   # built from mutants: never reuse them
print("summary:", counts)
