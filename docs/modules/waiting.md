# Deadlines, timers and waiting (K11b)

Design: [research/k11b-channels/RESEARCH.md](../../research/k11b-channels/RESEARCH.md).
Built so far: step 1 (deadlines between ticks, timer descriptors).
Wait-many, channels and the urgent class follow.

## Files
| File | What |
|---|---|
| `kernel/include/runq.h`, `kernel/core/runq.c` | `struct wakearm`: whose timer is armed for the first sleeper |
| `kernel/core/sched.c`, `kernel/drivers/timer.cpp` | arming (`arm_head`, `timer_program`), `struct sched_timer` |
| `kernel/include/timerst.h` | a timer's arithmetic (pure) |
| `kernel/core/timerfd.c` | timer descriptors, calls 66 `timer_create` and 67 `timer_set` |
| `kernel/core/ktest_k11b.c`, `user/timertest.c` | boot tests `c2o.test=deadlines`, `timer-fds` |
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

## Not done yet
Waiting on timers together with other things (`wait_many`), and the
service-table entries. The sleep queue is a sorted list: an insert walks
it with interrupts off.
