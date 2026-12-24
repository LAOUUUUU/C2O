# Deadlines, timers and waiting (K11b)

Design: [research/k11b-channels/RESEARCH.md](../../research/k11b-channels/RESEARCH.md).
Decision [026](../decisions/026-channels-waiting-urgent.md). Channels: [channels.md](channels.md). The urgent class: [smp.md](smp.md).

## Files
| File | What |
|---|---|
| `kernel/include/runq.h`, `kernel/core/runq.c` | `struct wakearm`: whose timer is armed for the first sleeper |
| `kernel/core/sched.c`, `kernel/drivers/timer.cpp` | arming (`arm_head`, `timer_program`), `struct sched_timer` |
| `kernel/include/timerst.h` | a timer's arithmetic (pure) |
| `kernel/core/timerfd.c` | timer descriptors, calls 66 `timer_create` and 67 `timer_set` |
| `kernel/core/waitmany.c` | call 65 `wait_many` |
| `kernel/core/ktest_k11b.c`, `user/timertest.c`, `user/waittest.c` | boot tests `c2o.test=deadlines`, `timer-fds`, `wait-many` |
| `tests/host/test_runq.c`, `test_timerst.c`, `test_clock.c` | host tests |

## Deadlines
Sleepers and timed waits end at their deadline, not at the next 100 Hz
tick; see [smp.md](smp.md) ("Deadlines between ticks").

`struct sched_timer` wakes a wait queue at a deadline with no thread
behind it: it sits in the same sleep queue (`sleep_node.timer` tells the
two apart). `sched_timer_set` replaces the deadline; `~0` cancels, and once
that returns nothing touches the timer any more.

## Timer descriptors
- `timer_create(0)`: an fd (`C2O_T_TIMER`), disarmed. `timer_set(fd,
  deadline_ns, period_ns, flags)`: monotonic ns, or from now with
  `C2O_TIMER_REL`; `C2O_TIMER_NEVER` disarms; a period is 0 (once) or at
  least 100 us. A deadline in the past is due at once. Setting starts the
  count over and wakes readers.
- `read` (at least 8 bytes) blocks, interruptibly, until it has expired,
  and gives a `uint64_t`: the expiries since the last read or set. A bad
  buffer takes nothing.
- **Expiries are computed** from the clock when asked. The interrupt only
  wakes readers, and it is armed for the next expiry nobody has read: a
  periodic timer nobody reads costs no interrupts, and a late interrupt
  loses nothing. The grid doesn't drift.
- A deadline is turned into the first counter tick at which that many ns
  have passed (`clock_ns_to_ticks` rounds up), so a woken reader always
  finds it due.
- Limits: 64 live timers per creating process, 1,024 in all
  (`C2O_EAGAIN`); the charge stays with the creator.
- Locks: a kmutex per timer, then the scheduler's lock. The list of timers
  has its own kmutex, also taken inside the VFS lock (a release runs there).

## wait_many
- `wait_many(items, n, deadline_ns, flags)`: up to 64 items, any of them;
  returns how many are ready, 0 at the deadline (monotonic ns; 0 = only
  look, ~0 = none; no items = a sleep), `C2O_EINTR` for a signal. Each
  item's `got` says what holds **now** (state, not edges), so a caller that
  loses a race to another reader just waits again. A bad item fails the
  whole call.
- Items: an fd (pipes, the console, `/dev/input/N`, timers, channels, sockets; files and
  directories are always ready; devices without the hook and shared memory
  are `C2O_EINVAL`), a futex word (ready when its value isn't the given
  one), a child (ready when `wait` wouldn't block). `HUP` (the other end of
  a pipe is closed) is reported unasked. A pipe is writable when an atomic
  write fits.
- **The hook:** `vnode_ops.ready(v, &q)` gives what holds and the one queue
  that moves when it may have changed.
- **Watches** (`struct wq_watch`, `thread.h`): a wait can't put its thread on
  many queues, so it puts a watch on each, which passes every wake on to
  one queue of its own. Watch, check, sleep by that queue's count: no lost
  wakeups. A watch on a futex bucket is keyed, and isn't counted by
  `futex_wake`, so it never uses up a wake meant for a sleeper.
- File references are held throughout: an fd closed during the wait stays
  waited on (G5's rule for reads).

## Not done yet
The sleep queue
is a sorted list: an insert walks it with interrupts off.

## Tests
- Host: `test_runq` (the arming rule against a model of 8 CPUs, deadlines
  in the past included; the urgent budget), `test_timerst`, `test_clock`
  (`clock_ns_to_ticks` never early), `test_chan`, `test_ldisc`
  (`ldisc_ready`), `test_vfs` (`fd_install_n`).
- Boot (`tests/boot/cases.d/k11b.sh`): `k11b-deadlines*`, `k11b-timers-*`,
  `k11b-wait-*`, `k11b-devices-*` (the console and a virtio keyboard,
  through g5.sh's harness; the prompt comes from another thread once the
  wait has begun, so typed input can't be there first), `k11b-channels-*`,
  `k11b-urgent-*`.
- **Timing limits** are checked only with `c2o.timing=strict`: the
  emulated cases print their timings (`timing not checked here`) and fail
  only on results that are wrong whatever the load (woke early, too many
  interrupts, wrong counts). `K11B_HVF=1 sh tests/boot/run.sh build/c2o.img`
  adds `k11b-strict-*`, the same tests under Apple's hypervisor with the
  limits on. A busy Mac (a game running) made emulated timings miss by
  several times.
- **Mutation checks** (`tests/boot/k11b_mutate.py`, on a scratch copy; the
  timing mutants judged by the strict cases): 82 mutants, 76 caught. The six
  that live: `timer-queued` (removing a node that isn't queued is harmless),
  `tf-set-wake` (arming the timer wakes the readers anyway), `tf-iocheck`
  (native reads already go through a kernel buffer), `wm-past`
  (`clock_ns_to_ticks` gives 0 only for 0), `wm-second-look` (a race no test
  hits on purpose; caught in one run) and `ur-refill` (at most one tick of
  delay). The first rounds found real gaps, each with a test now: a
  deadline of 0 broke the arming for the rest of the boot (also found by
  review), the console wait test never really blocked, and timers, queued
  sleepers, tick counting, refused moves, per-maker quotas and a lone urgent
  thread had no test.

