# K11b: channels, wait-many, deadline timers, an urgent class

**Date:** 2026-12-02 · **Status:** brief, waiting for Lao's approval (no
code yet) · Asked of the coordinator: decision 026, native calls 65-71,
lock rank 43

## Question
How do programs talk to a server (messages that carry descriptors, with a
sender nobody can forge), wait for several things at once, wake on time,
and how does the window server get the CPU when it needs it?

## Context
Critical path to a GUI: K11b → G8 → G9 (research/desktop/RESEARCH.md
section 7). Also needed by `init`/services, `authd`, `netd` (P4 and P5,
research/system-services/RESEARCH.md), Mach ports and kqueue (Mac track),
NT waits (W4), and app event loops.

## Findings

### Internal (read on dev 5026ae6)
- Descriptors are `struct file` on a vnode; pipe ends are vnodes outside
  any directory (`vfs_file_new`). A vnode's `release` runs under the VFS
  lock, but G5's `close` hook runs outside every lock once the last file
  reference goes: the right place to throw a queue of files away.
- A thread can be on **one** wait queue (`wq_next`, `wq_on`), so waiting
  for many needs something new. Wait queues are eventcounts, safe to wake
  from interrupts.
- A futex wake counts the threads it wakes (`waitq_wake_key`).
- `sched_block` and sleeps take counter deadlines, but the sleep queue is
  looked at only in the 100 Hz tick: up to 10 ms late. The timer driver
  owns `CNTV_CVAL` per CPU; its self-test and tick count assume one
  interrupt per tick. K2's HVF trap: write CVAL, then `isb`, before EOI.
- One FIFO run queue, 20 ms slices. A woken thread goes to the back and
  only idle CPUs are kicked: under load the server waits for whole slices.
- `fd_install2` installs two fds or none; `fd_copy` is a whole table.
- Process and thread ids come from one counter that only goes up.
- G5's WAIT sleeps on a queue with a deadline: finer timers improve it
  with no change.

### External
[EXTERNAL.md](EXTERNAL.md): message limits and handle rules of one message
channel design, Windows' any/all waits, Mach port sets, credentials on local
sockets, and the cycle problem of passing channels through channels.

## Recommendation

### 1. Wait-many (calls 65 `wait_many`)
`wait_many(struct c2o_wait *items, n, deadline_ns, flags)`: n up to 64;
each item names what (`FD`, `FUTEX`, `CHILD`), which events it wants
(readable, writable, peer closed) and gets back which are true. Returns how
many are ready; 0 at the deadline (monotonic ns; 0 = just look; ~0 =
forever); `C2O_EINTR` for a signal. **Level-triggered**: it reports
state, so nothing is lost and a caller that loses a race waits again.
- **Any only.** NT's wait-all and its atomic acquire belong in the NT
  module, which owns the objects.
- Vnode ops gain two optional hooks: `ready(v, want)` (the state now) and
  `waitq(v, want)` (which queue moves when it changes). Pipes, tty,
  `/dev/input/N`, channels and timers implement them. Regular files are
  always ready.
- Waiting: the wait queue gets a second list, of **watch** nodes. A wait
  registers one node per item, checks every item, then sleeps on a queue of
  its own; a wake bumps that queue's count too. Register first, check
  second, sleep on the count: no lost wakeups, the rule eventcounts already
  follow. Nodes live in one kmalloc'd block and leave under the scheduler
  lock before it is freed. Every item's file reference is held throughout,
  so a closed fd doesn't end the wait (G5's rule for reads).
- A futex watch never uses up a wake: `futex_wake(1)` still wakes one real
  waiter, and a watcher re-checks its value. Documented as "may wake extra".
- `CHILD` (one pid, or any): a child has ended and can be waited for.
  It saves services from the SIGCHLD race; processes that aren't children
  come with users (U1).

### 2. Deadline timers (calls 66 `timer_create`, 67 `timer_set`)
- **One-shot sub-tick wakeups.** Each CPU arms its timer for the earlier of
  its next tick and the first sleeper's deadline. Invariant: some CPU is
  always armed at or before the head of the sleep queue. The CPU that adds
  a new head arms itself; the CPU that pops re-arms for the next. A
  removed head costs one early interrupt. Other CPUs keep only their tick,
  so one deadline is one interrupt. Only real ticks count slices and
  `timer_ticks`.
- **Timer descriptors**: `timer_set(fd, deadline_ns, period_ns, flags)`;
  a read gives the number of expiries since the last one (8 bytes);
  readable while that is above 0. Smallest period 100 µs (an interrupt-rate
  limit). At most 64 per process. Expiry is **computed** from the
  deadline when asked; the interrupt only wakes the queue.
- The sleep queue is a sorted list (an insert walks it with interrupts
  off). Measured with 1,000 timers during this milestone; replaced by a
  heap only if the measurement says so.

### 3. Channels (calls 68 `channel_create`, 69 `channel_write`, 70 `channel_read`)
- `channel_create(int32_t fds[2])`: two ends, two-way. A message is up to
  **64 KiB and 16 descriptors**. Queue per end: 256 messages and 1 MiB;
  full is `C2O_EAGAIN`, and `writable` in wait-many. 4,096 channels and
  an eighth of RAM in queued bytes for the machine.
- **Write copies, then queues.** Bytes and file references are taken
  before any lock; the queue step can't fail half way. Descriptors are
  **copied** (as spawnx and dup2 do), or **moved** with a flag: then the
  sender's fds close only after a successful queueing. On any error
  nothing changed. No silent loss of handles.
- **Read takes all or nothing.** A buffer or descriptor array too small is
  `C2O_EMSGSIZE` (new, -31) with the needed sizes; no free fds is
  `C2O_EMFILE`; in both cases the message stays. `fd_install_n`
  generalises `fd_install2`. The buffers are checked writable first; if
  another thread unmaps them meanwhile, the new fds are closed and the
  message is gone (`C2O_EFAULT`): G5's rule.
- **Peer closed:** queued messages can still be read; then a read is 0
  bytes with `C2O_EPIPE`. A write is `C2O_EPIPE`, without SIGPIPE.
- **Sender credentials in every message**, written by the kernel: pid, tid,
  and zeroed uid, gid, session and app-identity fields that U1 fills, with
  a size field so the structure can grow. The pid is the process that
  **wrote**, not the one that made the channel: an inherited end can't
  speak for its creator. Ids are never reused, so a stale pid names nobody.
- **No cycles, no collector.** Only a channel end can hold other files, so
  a leak needs ends that sit in each other's queues with nobody holding
  any. Two rules, checked together under one spinlock (rank 43):
  1. a message with channel ends may not go into the queue of an end that
     is itself in flight (`C2O_EAGAIN`: wait until it has been received);
  2. an end whose own queue holds channel ends may not be sent
     (`C2O_EBUSY`: read them first).

  So the queue of an in-flight end never holds an end: chains stop at
  depth one and no cycle can exist. Closing a queue recurses at most once.
  Sending either end of a channel through that channel is `C2O_EINVAL`.
  Shared memory, pipes and files are never restricted, so a client may
  send buffers before the server has accepted it.
- **Locks:** a kmutex per queue, then the process's fd table, then the VFS
  lock; user memory is touched outside all of them. Queues empty in the
  `close` hook, never in `release`.

### 4. The urgent class (call 71 `thread_class`)
- Two classes: normal and **urgent**. Urgent threads run first. Waking one
  kicks an idle CPU, else **preempts a CPU running a normal thread** (a
  wake SGI, the caller's own CPU included).
- **A budget so it can't starve anyone:** 8 ms in every 16 ms per thread,
  then normal until the next period; on every CPU at most half of any
  16 ms goes to urgent threads while normal threads wait. With that bound
  any process may ask until users exist; U1 restricts it to a privilege.
- No priority inheritance: an urgent thread that blocks on a kmutex held
  by a normal one waits for it. The latency test also runs with file
  activity, so the size of that gap is known before G9 depends on it.

### 5. For the other tracks
`S->` entries at the end of the service table (version 1 grows):
`wait_many`, `timer_*`, `channel_*`, and `file_ready` so a module can build
port sets, kqueue or NT waits on the same hooks. Nothing in channels knows
about Mach or NT.

### Build order (each step green and committed on the branch)
1. Sub-tick deadlines + timer descriptors.
2. Watch nodes, `ready`/`waitq` hooks, `wait_many`.
3. Channels.
4. The urgent class and the latency test.

### Considered
- **An epoll-like object** instead of a 64-item call: cheaper for thousands
  of descriptors, but it is an fd that holds fds, so it brings cycles back.
  Add it when `netd` needs it.
- **Blocking reads on channels:** every user waits for several things
  anyway; `wait_many` then `channel_read` is one way, not two.
- **A collector for cycles:** harder to get right than two rules, and it
  needs a world-wide walk under a lock.
- **Full priorities or scheduling contexts:** one class with a budget meets
  the frame budget; more can replace it behind the same call.

## Test plan sketch
- [ ] First failing test: host, `test_chan`: a message written to one end
      comes out of the other, byte for byte, in order.
- [ ] Host: a model check of 200,000 random channel operations (create,
      write with copies and moves, read with small buffers, close in any
      order) under ASan; every reference back; a reachability walk proves
      no cycle exists after every step.
- [ ] Host: sleep queue + arming invariant as a model; timer expiry counts
      at overflow and far deadlines; the budget arithmetic.
- [ ] Boot, 1/4/8 CPUs and EL2: wait-many races (a wake between check and
      sleep, close during a wait, kill during a wait, 64 items, futex wake
      counts with watchers), credentials (inherited end, dead writer),
      full queues, full fd table, every page and file back.
- [ ] Boot: an idle machine takes no extra interrupts; a 1 ms deadline
      is met within 1 ms (HVF); `timer_ticks` still tracks real time.
- [ ] **Latency:** the urgent thread wakes within 1 ms with one CPU hog per
      CPU (HVF, reported as a distribution); a normal thread still gets its
      half while an urgent thread spins.
- [ ] Mutation checks on a scratch copy; HVF on the M3; review by another
      model (Opus-level kernel review, rule 8).

## Risks & unknowns
- **The scheduler and timer are everyone's:** steps 1, 2 and 4 edit
  `sched.c`, `timer.cpp` and `thread.h`. The lane must be free of others.
- TCG on a loaded Mac is too slow for millisecond checks (K11a's trap):
  time limits are judged under HVF only, order and counts under TCG.
- Rule 1 can make a writer wait for a slow receiver before it can pass
  *channel ends*; the G8 protocol should pass them one step at a time.
- The limits (16 descriptors, 1 MiB queues, 8/16 ms) are choices, not
  measurements; G8 and G9 may move them.
- `wait_many` on 64 items costs 64 registrations per call; measured in
  step 2.

## Sources
[EXTERNAL.md](EXTERNAL.md) lists every URL and what was read. Internal:
decisions 003, 005, 018, 023, 024, 025; research/desktop,
research/system-services, research/mac-track, research/windows-track.

## Next steps
- [ ] Lao approves, or changes, this brief.
- [ ] Coordinator confirms decision 026, calls 65-71, rank 43, and that no
      other session is in `sched.c`/`timer.cpp`.
- [ ] Step 1, test first.
