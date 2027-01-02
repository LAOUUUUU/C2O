# Threads, futex waits, signals, user exceptions, pipes (K9)

Several threads in a process, waits on user addresses, signals and the
delivery of a program's own exceptions (to a handler or to a personality's
SEH-style hook), kill from outside, pipes, `dup2` and children's
descriptors. Decision [018](../decisions/018-threads-signals-pipes.md);
design note [research/k9-threads-signals](../../research/k9-threads-signals/RESEARCH.md).
Builds on [processes.md](processes.md), [exec.md](exec.md) and
[user-vm.md](user-vm.md).

## Files
| File | What |
|---|---|
| `kernel/include/uthread.h`, `kernel/core/uthread.c` | `struct uthread` (per thread: FP/SIMD, TPIDR_EL0, TPIDRRO_EL0, id, mask, pending signals, alternate stack, personality data, how it ended), create/exit/join/terminate, the `reaper` thread, `uthread_single` (exit, exec, kill), the way back to EL0 (`uthread_return_check`) |
| `kernel/include/futex.h`, `kernel/core/futex.c` | `futex_wait`/`futex_wake`: 64 buckets of wait queues keyed by (process, address) |
| `kernel/include/sigstate.h`, `kernel/core/sigstate.c` | the signal rules with no state (host-tested): masks, picking, defaults, action checks, fault → signal, frame placement, context ↔ frame with sanitising |
| `kernel/include/signal.h`, `kernel/core/signal.c` | actions, masks, sending, delivery (native frame or the personality's), `sigreturn`, `frame_restore`, the fault path (`signal_exception`) |
| `kernel/include/pipebuf.h`, `kernel/fs/pipebuf.c` | a pipe's 64 KiB ring (host-tested) |
| `kernel/include/pipe.h`, `kernel/fs/pipe.c` | pipes: two vnodes (`C2O_T_PIPE`) over one ring, blocking and interruptible |
| `kernel/core/sched.c`, `thread.h` | `sched_block` (woken, deadline, interrupted), `thread_interrupt`, `waitq_wake_key`, `thread_sleep_intr`, `sched_deadline_ns` |
| `kernel/core/process.c` | the first thread's record, exit through `uthread_single`, exec with threads, per-thread switch state, the fault path into `signal_exception`, `process_spawnx_fds` |
| `kernel/core/vmcall.c`, `kernel/mm/uaccess.c` | `p->vm_lock` around every VM call, EL0 fault and user copy (`uaccess_enter/leave`); user file I/O through a kernel buffer |
| `kernel/fs/vfs.c`, `vfs.h` | locked descriptor tables, `fd_get` with a reference, `fd_dup2`, `fd_copy`, `fd_install2`, `vfs_file_new`, `vfs_lock_held` |
| `kernel/core/syscall.c` | calls 28-41; EINTR from `sleep_ms` and `wait`; `spawnx` with `C2O_SPAWNX_FDMAP` |
| `kernel/core/personality.c`, `personality.h` | `pers_ops` version 2 (`fault`, `signal`), version 1 still taken |
| `kernel/core/services.c`, `services.h` | thread, futex, signal and `frame_restore` services |
| `kernel/core/ktest_k9.c` | boot tests (`c2o.test=uthreads`, `futex`, `signals`, `pipes`, `k9-stress`, `k9-all`) |
| `user/lib/thr.S`, `user/lib/c2o.h` | `c2o_thread_entry`, `c2o_sigrestorer`, `thread_start`, `set_handler`, wrappers |
| `user/{thrtest,futextest,sigtest,pipetest,k9stress}.c`, `user/sig_asm.S` | the test programs |
| `tests/boot/packs/k9test_mod.c`, `user/k9pers.c`, `user/k9pers_asm.S`, `user/lib/note_k9.S` | a test personality (`k9test`, `svc #0x7B`, dev builds) with version 2 hooks, and its program |

## Native calls (`svc #0xC2`, number in x8)
| # | Call | Result |
|---|---|---|
| 28 | `thread_create(const struct c2o_thread_req *)` | tid. pc, sp, x0-x7, TPIDR_EL0, `clear_tid`, flags `C2O_THREAD_DETACHED`; `EINVAL` (kernel pc/sp, unknown flag, misaligned `clear_tid`), `EAGAIN` (64 threads, or the process is ending or exec'ing), `ENOMEM`, `EFAULT` |
| 29 | `thread_exit(value)` | never returns; the last thread ends the process with `value` |
| 30 | `thread_join(tid, uint32_t *value, flags)` | tid; `C2O_JOIN_DETACH` detaches instead; `ESRCH`, `EINVAL` (detached or already joined), `EDEADLK` (itself), `EINTR`, `EFAULT` (checked before waiting) |
| 31 | `gettid()` | the thread's id (the main thread's is the pid) |
| 32 | `futex_wait(addr, expected, size, timeout_ns)` | 0 woken (perhaps early: re-check), `EAGAIN` (the value differs), `ETIMEDOUT`, `EINTR`, `EINVAL` (size not 1/2/4/8, misaligned, not a user address), `EFAULT`. `C2O_FUTEX_FOREVER` = no timeout, 0 = only compare |
| 33 | `futex_wake(addr, n)` | how many were woken |
| 34 | `sigaction(sig, new, old)` | 0; `EINVAL` (signal 0 or ≥ 64, KILL, unknown flag, a handler or restorer outside user space, a handler without a restorer) |
| 35 | `sigmask(how, set, &old)` | 0; the calling thread's mask (`BLOCK`, `UNBLOCK`, `SETMASK`); KILL never blocked |
| 36 | `sigreturn(const struct c2o_ucontext *)` | resumes the context (only NZCV of `pstate`, pc a user address, FP/SIMD, mask); `EINVAL` or `EFAULT` and the caller carries on |
| 37 | `kill(pid, sig)` | 0 (sig 0: only check); `ESRCH`, `EINVAL` |
| 38 | `tkill(tid, sig)` | the same, to one thread |
| 39 | `sigaltstack(base, size)` | 0 (size 0: none; at least 4 KiB) |
| 40 | `pipe(int32_t fds[2])` | 0; fds[0] reads, fds[1] writes; `EMFILE` (both or neither), `EFAULT` |
| 41 | `dup2(fd, newfd)` | newfd (closed first; nothing if the same), or the lowest free with newfd -1; `EBADF`, `EMFILE` |
New errors: `EAGAIN` -22, `ETIMEDOUT` -23, `EINTR` -24, `ESRCH` -25,
`EPIPE` -26, `EDEADLK` -27. New file type `C2O_T_PIPE` (4). New status
`C2O_STATUS_SIGNAL(sig)` = -256 - sig.

`spawnx` with `C2O_SPAWNX_FDMAP` (0x100): the request is a `struct
c2o_spawnx_fds` (the K8 request plus `map`, `map_len`); child fd i = the
parent's fd `map[i]` (-1 closed), at most 256 entries (`C2O_FD_MAX`),
`EBADF` if one isn't open (nothing starts). Without it, fd 0-2 as before. `execx` refuses it.

## Threads
- A thread = a kernel thread (its own 16 KiB kernel stack, the EL0 frame
  on top) + a `struct uthread`. Thread ids come from the pid counter.
- A new thread starts at `pc` with `sp`, x0-x7 and TPIDR_EL0 from the
  request, everything else 0, the creator's signal mask, TPIDRRO_EL0 0
  (personalities set theirs), and the personality's `thread_start` hook.
- FP/SIMD, TPIDR_EL0 and TPIDRRO_EL0 are saved and loaded per thread at
  every switch.
- **Ending:** `thread_exit`, a terminate, or being told to end. A thread
  that ends decides "am I the last live one?" and marks itself as ending
  under one lock, so of two threads ending at once exactly one is last; the
  last ends the process with its value (or a pending kill's status). A dead
  thread's record keeps its value for a joiner; the `reaper` kernel thread
  joins its kernel thread (so it is off every CPU) and counts it out of
  `p->nthreads`; the record goes when it is reaped and joined or detached.
  `clear_tid` gets 0 and one futex waiter is woken.
- **One left (`uthread_single`):** exit, exec and kills first make the
  caller the only thread: it claims the process under `proc_lock` (or ends
  itself if another thread already did), marks every other thread killed,
  interrupts it, and waits until `p->nthreads` is 1.
- **Exec:** the build runs first, with the other threads still going;
  then one thread, its id becomes the pid, caught signals go back to the
  default, the alternate stack is dropped, the other records are freed.
- **Kill from outside** (`kill(pid, SIGKILL)`, the `proc_terminate`
  service): every thread is interrupted; the first one back on its way to
  EL0 ends the process with the kill's status and value.

## Interruptible waits
`sched_block(q, seq, deadline, intr)` blocks on a wait queue, with an
optional deadline (in the sleep queue too) and optionally interruptible;
whichever ends it takes the thread off the other. `thread_interrupt(t)`
sets `t->attn`, wakes `t` if it is in an interruptible block, or sends
`SGI_WAKE` to the CPU running it. Interruptible: `sleep_ms`, `wait`,
`thread_join`, futex waits, console reads, pipe reads and writes. They
return `C2O_EINTR` (no restart). On every way back to EL0 (and before a
new thread's first instruction) `uthread_return_check` preempts if due,
then sees to `attn`: a kill ends the thread or the process, a signal runs
its action.

## Futex waits
64 buckets (wait queues), keys (process, address). The waiter reads the
bucket's count, then the value; a wake between them moves the count, so
the sleep doesn't happen. A wake for another address in the same bucket
can end a wait early with 0: callers re-check (as WaitOnAddress allows).
Private to a process.

## Signals and user exceptions
- Signals 1-63, one bit each, not queued; process-directed (any thread not
  blocking it takes it) or thread-directed. C2O's numbers: HUP 1, INT 2,
  QUIT 3, ILL 4, TRAP 5, ABRT 6, BUS 7, FPE 8, KILL 9, USR1 10, SEGV 11,
  USR2 12, PIPE 13, ALRM 14, TERM 15, CHLD 17.
- Defaults: CHLD ignored, everything else ends the process with
  `C2O_STATUS_SIGNAL(sig)` and one line `c2o: process N 'name' ended by
  signal S`. An ignored signal is dropped when sent (and pending ones when
  it becomes ignored). A process ending sends CHLD to its parent.
- **Native frame:** `struct c2o_sigframe { siginfo; ucontext }` below sp
  (or at the top of the alternate stack with `C2O_SA_ONSTACK`), x0 = sig,
  x1 = &info, x2 = &uc, x30 = the action's restorer, the signal (unless
  `NODEFER`) and the action's mask blocked. `c2o_sigrestorer` calls
  `sigreturn` on the context 32 bytes into the frame.
- **Faults:** the personality's `fault` hook first (version 2 ops), with
  the kind (`ACCESS`, `GUARD`, `ALIGN`, `ILLEGAL`, `BREAKPOINT`, `FP`), ESR,
  FAR, access, BRK immediate and whether a guard moved down. It may
  rewrite the frame (return 1). Else the native rule: abort → SEGV,
  alignment → BUS, undefined/system register/WFx/FPAC → ILL, BRK → TRAP,
  trapped FP → FPE; a caught, unblocked signal gets a frame, anything else
  is reported and killed with `C2O_STATUS_FAULT` as before. A frame that
  can't be written kills.
- **Guard pages:** a hit is still served; a program that catches SEGV gets
  it with `C2O_SI_GUARD` and the address, then the access goes ahead;
  everyone else carries on as in K8.
- **The safe return:** every frame a hook, a handler or a program hands
  back keeps only N Z C V of its SPSR (EL0t, AArch64, no DAIF, SS, IL,
  PAN, DIT, BTYPE) and must have a pc below `USER_TOP` (else the process is
  killed, or `sigreturn` fails); FPCR keeps AHP, DN, FZ, RMode, FZ16 (no
  trap enables), FPSR its flags. Frames leave through `trap_return`, which
  loads EL0's PAuth key for any EL0t SPSR; signal frames are written with
  `copy_to_user` (PAN on).

## Pipes and descriptors
- A pipe is two vnodes over one 64 KiB ring; an end's vnode is released
  when its last file reference goes, which the other side sees: reads give
  0 once the data is gone and there are no writers; writes with no readers
  fail with `EPIPE` and send PIPE to the writing thread. Writes of up to
  4,096 bytes wait for room for all of it and are never split.
- Descriptor tables have a lock; `fd_get` returns a reference the caller
  gives back, so another thread can close the fd meanwhile. `pipe()` that
  can't write its result closes only the two files it made
  (`fd_close_file`), not numbers another thread reused.
- A signal sent to the process goes to a thread that doesn't block it;
  when that thread blocks it or ends first, it is handed to another.

## The address space with threads
`p->vm_lock` (a kmutex) is held around every region change, every EL0
fault and every copy to or from user memory (taken by `uaccess_enter`
when the tables are the calling process's own). Its order is vm_lock →
vfs_lock (a file page's fault reads the file), so user memory is never
touched under the VFS lock: `read`/`write` go through a kernel buffer of
up to 64 KiB (4 KiB for devices and pipes, which may block: a read
returns at most 4 KiB, a write goes out in 4 KiB pieces, so a 4 KiB pipe
write stays whole). A read asks for no more bytes than are writable at
`buf`, so nothing is taken that can't be handed over; a write needs every
byte. If another thread unmaps the buffer while a read blocks, the bytes
read are lost and the call fails with `EFAULT` (a race in the program).

## Services (table version 1, grown; check `size`)
`thread_create(req, data)`, `thread_exit`, `thread_id`, `thread_data`,
`thread_terminate(tid, value)`, `proc_terminate(pid, value)` (status
value & 0xff), `futex_wait`, `futex_wake`, `sig_action`, `sig_mask`,
`sig_send`, `frame_restore(f, uc)`, `frame_capture(f, uc)` (the calling
thread's registers, FP/SIMD and mask into a context, for an exception
record). `proc_set_tpidrro` now sets the calling thread's value.

## Tests
- Host: `test_sigstate` (600,000 checks: masks, picking, defaults, action
  checks, fault mapping, frame placement, contexts, sanitising, 200,000
  random mask/pick operations against a model), `test_pipebuf` (spans,
  wrap-around, 500,000 random puts/takes against a model), `test_vfs` (the
  locked fd table: references from `fd_get`, `dup2`, maps, pairs),
  `test_elf` (`pers_ops` version 1 and 2).
- Boot (`tests/boot/cases.d/k9.sh`): `k9-uthreads` (8 threads with their
  own TPIDR, d8 and x18 through yields and sleeps, ids, join/detach/
  `clear_tid`, the 64-thread limit, `exit` from a side thread, the last
  thread's value, a side thread's fault, exec with threads and exec from a
  side thread, a process with every thread blocked in futex/sleep/pipe/join
  killed from outside), `k9-futex` (compare, sizes, a 50 ms timeout, a
  mutex and condition variable over 8 threads with exact counts),
  `k9-signals` (handlers, masks, ignore, RESETHAND, KILL rules; FP and NZCV
  restored; forged pstate and kernel pcs refused; SEGV/TRAP/ILL/BUS
  handlers that step over the fault; guard page signals; EINTR from sleep,
  futex, pipe, join and wait; tkill and kill reaching the right thread;
  TERM and SIGPIPE ending children; EPIPE; stack overflow on the alternate
  stack and without one), `k9-pipes` (end of data, EPIPE, `dup2`, 4 writers
  whose records never mix, 1 MiB through a child's fd 0 and 1 with an fd
  map, map errors), `k9-stress` on 1, 4 and 8 CPUs (24 children with 9
  racing threads each: mmap/munmap, futex ping-pong, pipes, signals, thread
  churn, reads into memory another thread unmaps; a third of them killed at
  random moments), `k9-hooks` (the `k9test` module, through the service
  table only: a BRK and a data abort go to the program's handler with a
  record and a captured context, the module's forged SPSR (EL1h, DAIF, SS,
  PAN) is cleaned, `frame_restore` resumes after the fault; a refused UDF
  and a kernel pc from the hook are killed; its own signal frame and
  restorer; `frame_capture`; a bad `frame_restore` refused; per-thread
  data reaching x18 through `thread_start`; guard hits counted),
  `k9-all` on 1 and 8 CPUs, from EL2 and on `-cpu max` (PAuth). Every
  case checks every page comes back.

- Mutation checks (`tests/boot/k9_mutate.py`, on a scratch copy): 70
  mutants, 65 caught. 5 survive and only change timing: `start-no-attn`
  (a new thread killed in the few instructions before it has a kernel
  thread), `interrupt-no-ipi` (a kill or signal for a thread running at EL0
  on another CPU waits for its next timer tick, at most 10 ms),
  `return-check-once` (a second pending signal is taken at the handler's
  own `sigreturn` anyway), `no-rehome-on-block` (the window between a
  signal choosing a thread and that thread blocking it) and
  `last-ignores-kill` (a kill landing inside the last thread's
  `thread_exit` call).
- HVF on the M3 (PAN level 3, PAuth with FPAC): `k9-all` at 4 CPUs (x3),
  8 CPUs with 4 GiB, 1 CPU and EL2; `k9-stress` x5 at 8 CPUs.

## Limits
- 64 threads per process (running, or ended and not joined); the system
  is bounded by kernel stack slots (1,024).
- Futexes are private to a process; no priority inheritance; a wait can
  end early (re-check).
- Signals aren't queued; no stop/continue, process groups or job control.
  Ctrl-C sends INT to the console's program in front and everything it
  started ([files.md](files.md)).
- Interrupted calls return `EINTR`; nothing restarts.
- No close-on-exec flag: exec keeps every descriptor; children get fd 0-2
  or exactly the map.
- User I/O goes through a kernel buffer (one extra copy of up to 64 KiB).
- `kill`, `tkill` and the terminate services are checked since U1: a
  process reaches only its own user's processes that hold no privilege it
  lacks, or any with `C2O_PRIV_PROC_ANY` ([permissions.md](permissions.md)).
- Pipes hold 64 KiB each, so a process's 256 descriptors can pin about
  16 MiB.
- Wait queues are FIFO lists without a tail pointer: joining one walks it
  (fine at today's queue lengths).
