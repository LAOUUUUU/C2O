# 018: Threads, futex waits, signals, user exceptions, pipes (K9)

**Date:** 2026-12-01 · **Status:** accepted (K9; the Windows plan's KP2,
KP3, KP4, KP8 and the Mac plan's K-c, K-d)

Design note: [research/k9-threads-signals/RESEARCH.md](../../research/k9-threads-signals/RESEARCH.md).
Module page: [docs/modules/threads.md](../modules/threads.md). Builds on
[003](003-threads-scheduler-smp.md), [004](004-processes-personalities-binfmt.md),
[009](009-personality-services-v2.md) and [010](010-user-vm.md).

## Decision
- **A user thread is a kernel thread plus a `struct uthread`** holding what
  is per thread at EL0 (FP/SIMD, TPIDR_EL0, TPIDRRO_EL0, mask, pending
  signals, alternate stack, personality data). Thread ids share the pid
  counter; the main thread's id is the pid. 64 threads per process.
- **Dead threads are reaped by a kernel thread** (`reaper`) that joins
  them first: a thread is counted out of its process only once it is off
  every CPU, so freeing a process (its tables, its records) can never race
  a thread still leaving.
- **One rule for exit, exec and kill: become the only thread first**
  (`uthread_single`), under `proc_lock`. The loser of a race ends itself.
  Exec builds first and only then stops the others; afterwards the exec'ing
  thread's id is the pid.
- **Interruptible and timed blocks in the scheduler** (`sched_block`) and
  an `attn` flag per thread, seen on every way back to EL0. Interrupted
  calls return `C2O_EINTR`; nothing restarts.
- **Futex waits** on 64 buckets of eventcounts keyed by (process,
  address), sizes 1, 2, 4 and 8, timeouts in nanoseconds; a wait may end
  early (callers re-check, as WaitOnAddress allows).
- **Native signals 1-63**, not queued, numbered by C2O (POSIX fixes only
  the names): HUP 1, INT 2, QUIT 3, ILL 4, TRAP 5, ABRT 6, BUS 7, FPE 8,
  KILL 9, USR1 10, SEGV 11, USR2 12, PIPE 13, ALRM 14, TERM 15, CHLD 17.
  A handler needs a **restorer** from the program (no kernel trampoline
  page); the native frame is `struct c2o_sigframe`.
- **Personalities get two hooks (`pers_ops` version 2):** `fault` (SEH,
  guard pages, stack overflow: may rewrite the frame) and `signal` (their
  own frame layout and trampoline). Version 1 tables are still taken and
  never read past their end, so built packs keep working.
- **Every frame handed back to EL0 is sanitised:** SPSR = N Z C V only,
  pc below `USER_TOP` (else killed, or `sigreturn` fails), FPCR without
  trap enables, FPSR flags only. One function each (`sig_frame_sanitize`,
  `sig_uc_to_frame`), host-tested; the `frame_restore` service uses them.
- **Guard page hits are told**, not just counted: to the personality's
  `fault` hook (`PERS_EXC_GUARD`, with "a guard moved down"), and as SEGV
  (`C2O_SI_GUARD`) to a native program that catches SEGV; others carry on.
- **Pipes are two vnodes over one ring**, so "the last writer closed" and
  "the last reader closed" fall out of the existing vnode release; 64 KiB,
  writes up to 4 KiB atomic, `EPIPE` + PIPE.
- **Descriptor tables get a lock and `fd_get` returns a reference.**
  `dup2`; `spawnx` takes an explicit fd map (flag 0x100); without one,
  children still get only fd 0-2.
- **One lock per address space (`p->vm_lock`, a kmutex)** around region
  changes, EL0 faults and every user copy (through `uaccess_enter/leave`).
  Order: vm_lock → vfs_lock. So nothing touches user memory under the VFS
  lock: user file I/O goes through a kernel buffer.
- Calls 28-41; errors -22 to -27; `C2O_STATUS_SIGNAL(sig)` = -256 - sig.

## Why
- Separate thread records keep process-wide rules (exit, exec, kill, the
  descriptor table, the address space) in one place, where the
  "threads are processes sharing things" model scatters them.
- Joining before counting out is the same rule decision 003 uses for
  stacks, extended to whole processes: it needs no new memory barrier
  reasoning.
- The one-thread rule makes exit, exec and kill share their hardest part
  (stopping everyone else) and their race handling.
- Eventcounts already close the check-then-sleep window for every waiter
  in the kernel; futexes reuse them.
- Hooks for the personality's frame and exception handling (instead of a
  kernel model of SEH or Darwin's `ucontext64`) keep the kernel ABI-neutral
  while the sanitising stays in the kernel.
- A kernel buffer for user I/O is one extra copy of at most 64 KiB; the
  alternatives (copying under the VFS lock with a reversed lock order, or
  freeing pages lazily after a grace period) are a deadlock or machinery
  the kernel doesn't have.

## Rejected
- Threads as processes that share tables (clone-style).
- A spinlock for the address space (zeroing pages and reading files with
  interrupts off; impossible across blocking I/O).
- A kernel signal trampoline page per process (another executable page the
  program doesn't own; Darwin passes its own trampoline anyway).
- Restarting interrupted calls (`SA_RESTART`): later, if programs need it.
- Inheriting every descriptor by default: a pipe's write end left open in
  a child stops the reader ever seeing the end.

## Not yet
- **No permission checks on kill**: any process may end any other, as
  any could already (there are no users). The checks come with credentials
  (the system-services plan's U milestones); restricting kills to
  descendants now would break the planned `kill` command.

## Consequences
- `struct process` lost its per-thread fields (`fp`, `tpidr`, `tpidrro`,
  `exec_done`, `building`, `in_vfs_io`); `thread_create_proc` takes the
  record; `proc_switch` works per thread.
- `pers_ops` grew: positional initialisers need two more zeros (the Darwin
  module's line changed).
- `fd_get` callers must `vfs_close` what they got.
- The kernel's stack-slot page tables grow with the most threads ever live
  at once and stay (tests warm them first).
