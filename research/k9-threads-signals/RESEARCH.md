# K9: threads, futex waits, user exceptions, signals, kill, pipes

**Date:** 2026-12-01 · **Status:** design note for K9 (decision 018)

## Question
What does the kernel need so a process can run several threads, wait on
user addresses, get its own faults back (SEH, guard pages, stack
overflow), receive signals, be ended from outside, and talk through pipes?
Asked by the Windows plan (KP2, KP3, KP4, KP8), the Mac plan (K-c, K-d),
the desktop plan (threads + futex for render threads, kill for force quit,
K11b after K9) and the apps plan (`kill`, `procs`, shell pipelines).

## Context (what K8 left)
- One thread per process: `struct process` holds the FP state, TPIDR,
  TPIDRRO, `exec_done`, `in_vfs_io` and `building`, all really per thread.
- `struct uvm` has no lock: "one thread, nothing races a fault against an
  unmap" (decision 010).
- The descriptor table is "touched only by its own thread"; `fd_get`
  returns a bare pointer.
- Waits (`waitq_wait`) can't be interrupted; `tty_read` blocks for good.
- `user_fault` kills; guard hits are counted but nobody hears of them.
- `pers_ops` is version 1 and both M1 (`darwin`) and W1 (`nt`) modules are
  built against it: K9 must not force them to be rebuilt.

External facts used (official docs only): [EXTERNAL.md](EXTERNAL.md).

## Design

### 1. Threads (`struct uthread`)
- Every user thread is a kernel thread (`struct thread`, own 16 KiB kernel
  stack with the EL0 frame on top) plus a `struct uthread` (kmalloc): FP/
  SIMD state, TPIDR_EL0, TPIDRRO_EL0, thread id, signal mask and pending
  set, alternate signal stack, personality data, `clear_tid`, join state.
  `t->ut` points at it; `proc_switch` saves and loads per thread.
- **Thread ids** come from the pid counter (one name space, as on
  Windows): the main thread's tid is the pid.
- Native calls: `thread_create(req)` (pc, sp, x0-x7, TPIDR, `clear_tid`,
  flags `DETACHED`) → tid; `thread_exit(value)`; `thread_join(tid,
  &value, flags)` (`JOIN_DETACH` detaches instead); `gettid()`.
- `clear_tid`: when a thread ends, 0 is written there and one futex waiter
  is woken: user-space joins without a system call.
- **Reaping:** a dead thread's kernel stack can only be freed after it has
  switched away for good. A kernel `reaper` thread joins dead user threads
  (`thread_join`) and only then counts them out of the process. So "every
  other thread is gone" means "off every CPU", and nothing can walk a
  process's tables after it is freed.
- Limits: 64 threads per process (live + unjoined); the system is bounded
  by stack slots (1,024).

### 2. Ending: exit, kill, exec
- One rule: **a thread becomes the only one** (`proc_single`) before the
  process ends or execs. Under `proc_lock` it claims the process (or finds
  another thread already did: then it just ends as a thread), marks every
  other thread *killed*, interrupts them, and waits until the reaper has
  counted them all out.
- A killed thread notices at its next kernel exit (or at once if it is
  blocked in an interruptible wait; a thread running at EL0 on another CPU
  gets an IPI) and ends as a thread.
- **exit** (any thread) = single, then the K8 exit path. The thread that
  finishes becomes `p->thread`, the one `wait` joins.
- **kill from outside** = mark the process *killed* with a status and
  interrupt every thread; the first one to notice does the exit.
- **exec** builds first (other threads keep running), then single; if it
  lost the race it drops the build and ends. Afterwards: one thread, tid =
  pid, caught signals back to default, ignored ones stay ignored, mask
  kept, alternate stack dropped.
- Personality `thread_exit` runs for every thread; `exit` once per data.

### 3. Interruptible waits (scheduler)
- `struct thread` gains `attn` (something to do before EL0: a kill or a
  deliverable signal), `wq_on` (the wait queue it sleeps on) and `intr`
  (the sleep may be interrupted).
- `sched_block(q, seq, deadline, intr)` replaces the body of `waitq_wait`:
  on the queue, and in the sleep queue if there is a deadline. Whichever
  ends it (wake, deadline, interrupt) takes it off the other. Results:
  woken, timed out, interrupted. `waitq_wait` stays uninterruptible
  (kmutex and the VFS use it).
- `thread_interrupt(t)` (sched_lock): set `attn`; wake `t` if it sleeps
  interruptibly; if it runs on another CPU, `SGI_WAKE` that CPU (the IRQ
  from EL0 runs the kernel-exit check).
- Interruptible: `sleep_ms`, `wait`, `thread_join`, futex waits, console
  reads, pipe reads and writes. They return `C2O_EINTR` (no restart).
- **Kernel exit check** (trap.c, every return to EL0 and before a new
  thread's first entry): loop { preempt if due; stop if no `attn`; clear
  `attn`; handle kill, then one signal }.

### 4. Futex-style waits
- `futex_wait(addr, expected, size, timeout_ns)`: size 1, 2, 4 or 8,
  `addr` aligned to it. Read the value; if it differs, `C2O_EAGAIN`; else
  sleep on the address until woken, the timeout (`C2O_ETIMEDOUT`; ~0 =
  none, 0 = don't sleep) or a signal (`C2O_EINTR`).
- `futex_wake(addr, n)` → how many were woken.
- 64 buckets, each a wait queue; a waiter's key is (process, address).
  The eventcount closes the check-then-sleep window: a waiter reads the
  bucket count before reading the value. A wake on another address of the
  same bucket can end a wait early (result 0, as WaitOnAddress allows):
  callers always re-check.
- Private to a process (shared futexes come with K11a's shared memory).

### 5. User exceptions (the `fault` hook) and the safe return
- `pers_ops` **version 2** adds two hooks at its end; version 1 tables are
  still accepted (and have neither), so M1 and W1 run unchanged:
  - `fault(p, f, info)`: an EL0 exception the kernel didn't serve, or a
    guard page it did. `info`: kind (`C2O_EXC_ACCESS`, `GUARD`, `ALIGN`,
    `ILLEGAL`, `BREAKPOINT`, `SYSREG`), ESR, FAR, read/write/fetch, the BRK
    immediate, whether a guard moved down (stack growth). The hook may
    rewrite the frame (CONTEXT + EXCEPTION_RECORD below sp, pc =
    KiUserExceptionDispatcher) and return 1; 0 = the native rule; < 0 =
    kill.
  - `signal(p, f, d)`: build the personality's own frame for a caught
    signal (Darwin `ucontext64` and libSystem's trampoline). `d` carries
    the signal, its info, the action and the saved context in C2O's
    layout.
- **Every frame a hook or a program hands back is sanitised**: SPSR =
  NZCV only (EL0t, AArch64, no DAIF, SS, IL, PAN, DIT, BTYPE), pc below
  `USER_TOP`, else the process is killed. Native `sigreturn(uc)` and the
  `frame_restore` service (NtContinue, Darwin sigreturn) take a
  `struct c2o_ucontext`: x0-x30, sp, pc, NZCV, the signal mask, FP/SIMD.
- Frames go out through `trap_return`, which loads EL0's PAuth key for any
  EL0t SPSR; signal frames are written with `copy_to_user` (PAN on).

### 6. Native signals
- Signals 1-63, one bit each in 64-bit sets (not queued). POSIX fixes
  only the names, not the numbers ([EXTERNAL.md](EXTERNAL.md)), so the
  numbers are C2O's own, picked where people already expect them (`kill
  -9`, `kill -15`): HUP 1, INT 2, QUIT 3, ILL 4, TRAP 5, ABRT 6, BUS 7,
  FPE 8, KILL 9, USR1 10, SEGV 11, USR2 12, PIPE 13, ALRM 14, TERM 15,
  CHLD 17. Personalities translate at their edge (Darwin's differ).
  32-63 are free for personalities (by default they end the process,
  like the others).
- Calls: `sigaction(sig, new, old)` (handler or `C2O_SIG_DFL`/`IGN`,
  mask, flags `ONSTACK`, `RESETHAND`, `NODEFER`, and the **restorer**: the
  program's trampoline that calls `sigreturn`, required with a handler,
  since there is no shared kernel page), `sigmask(how, set, &old)` per
  thread, `sigreturn(uc)`, `kill(pid, sig)`, `tkill(tid, sig)`,
  `sigaltstack(base, size)`.
- Defaults: CHLD ignored; KILL can't be caught, blocked or ignored; the
  rest end the process with status `C2O_STATUS_SIGNAL(sig)` = -256 - sig.
- Faults: abort → SEGV, alignment → BUS, undefined/system register → ILL,
  BRK → TRAP. If the program catches it and doesn't block it, a frame
  goes out (on the alternate stack with `ONSTACK`, so stack overflows
  can be handled); otherwise the K5 report and `C2O_STATUS_FAULT`, as
  today. A frame that can't be written kills.
- **Guard pages:** a hit still serves the page (K8 part b); a native
  program that catches SEGV gets it with code `C2O_SEGV_GUARD`, everyone
  else carries on as before. Personalities see `C2O_EXC_GUARD`.
- Native frame: `struct c2o_siginfo` + `struct c2o_ucontext` on the
  stack, x0 = sig, x1 = &info, x2 = &uc, x30 = restorer.
- A process ending sends CHLD to its parent (ignored unless caught).
- Not in K9: stop/continue (job control), queued signals, process groups,
  Ctrl-C from the console (needs a foreground notion: K10 tty work).

### 7. Pipes, dup2, children's descriptors
- `pipe(fds[2])` → read end, write end. Each end is its own vnode
  (`C2O_T_PIPE`, `VOPS_UNLOCKED_IO`) over one 64 KiB ring; an end's
  vnode is released when its last file reference goes, so the other side
  learns "no writers" (read gives 0) or "no readers" (`C2O_EPIPE` and
  PIPE to the writer). Writes of at most 4,096 bytes are atomic.
- **Descriptor tables get a lock** (a kmutex in `struct fdtable`) and
  `fd_get` returns a reference the caller drops: another thread may close
  the fd meanwhile.
- `dup2(old, new)` (new = -1: lowest free).
- `spawnx` flag `C2O_SPAWNX_FDMAP`: the request is followed by
  `{ fdmap, fdmap_len }`, an array where child fd i = parent fd map[i]
  (-1 = closed). Without it, as before: fd 0-2.

### 8. The address space with threads
- A `kmutex vm_lock` per process around every region-list change and
  every fault (`vm_mmap/munmap/mprotect/query`, EL0 faults, the uaccess
  fault hook), and copies to and from user memory run under it, so a page
  can't be freed in the middle of a copy. File-page faults read under it
  (order: `vm_lock` → `vfs_lock`).
- So nothing may touch user memory while holding `vfs_lock`: user I/O goes
  through a kernel bounce buffer (up to 64 KiB per call). `in_vfs_io`
  disappears. Blocking reads (console, pipes) hold neither lock.
- Unmaps and protection changes already invalidate every CPU's TLB (K8
  part b), so another thread's EL0 access after an unmap faults and is
  served under the lock.

### 9. Services (table version 1, grows; check `size`)
`thread_create(req, data)`, `thread_exit(value)`, `thread_id()`,
`thread_data()`, `thread_terminate(tid, value)`, `proc_terminate(pid,
value)`, `futex_wait`, `futex_wake`, `sig_action`, `sig_mask`,
`sig_send(pid, tid, sig)`, `frame_restore(f, uc)`. `proc_set_tpidrro`
now sets the calling thread's value.

### 10. Locks
- `proc_lock` (20) covers slots, thread lists, kill and single state,
  signal state and join records; `sched_lock` (50) nests inside it.
- New: `pipe` (kmutex per pipe), `fdtable` (kmutex per process; order
  fdtable → vfs), `vm_lock` (kmutex per process; order vm → vfs).

## Alternatives not taken
- **Threads as processes sharing a space** (clone-style): every lookup by
  pid would need to know which "process" owns the table and the files;
  separate thread records make process-wide rules (exit, exec, kill) one
  place.
- **A spinlock for the address space:** zeroing pages and reading files
  with interrupts off; and holding it across blocking I/O is impossible.
- **Copies without the lock and deferred page frees** (RCU-like): no grace
  period machinery exists; the bounce buffer costs one extra copy of at
  most 64 KiB per call.
- **Signals delivered by the personality alone:** the native shell, kill
  and pipes need them anyway; personalities only shape the frame.
- **Kernel-provided signal trampoline page:** a shared executable page
  per process; the restorer from `sigaction` (as Darwin passes one) keeps
  every executable page the program's own.

## Tests
- Host: `test_sigstate` (sets, masks, picking, defaults, actions, frame
  sanitising, ucontext checks, 200,000 random operations against a model),
  `test_pipebuf` (the ring against a model, atomic writes), `test_vfs`
  (fd tables: dup2, maps, references), `test_runq` (sleep queue removal).
- Boot (`c2o.test=` and `tests/boot/cases.d/k9.sh`), each on 1, 4 and 8
  CPUs and from EL2: `threads-user` (create/join/detach, per-thread
  TPIDR/TPIDRRO/FP/x18, 64-thread limit, exit from a side thread, exec
  with threads, `clear_tid`), `futex` (wait/wake/timeouts, a mutex and a
  condition variable built on them with 8 threads), `signals` (handlers,
  masks, sigreturn with forged SPSR and kernel pcs, fault handlers, guard
  page signals, stack overflow on the alternate stack, kill, tkill, EINTR
  in every blocking call), `pipes` (EOF, EPIPE, atomic writes, children
  through the fd map, a shell pipeline), `k9-stress` (threads that fault,
  mmap/munmap, read, futex and get killed, against each other).
- HVF on the M3; a Sonnet (high) review; mutation checks on a scratch copy.
