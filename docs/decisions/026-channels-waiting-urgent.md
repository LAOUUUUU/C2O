# 026: Channels, waiting, deadlines and the urgent class (K11b)

**Date:** 2026-12-02 · **Status:** accepted (brief approved by Lao; number
asked of the coordinator)

Brief: [research/k11b-channels/RESEARCH.md](../../research/k11b-channels/RESEARCH.md).
Module pages: [waiting.md](../modules/waiting.md),
[channels.md](../modules/channels.md), [smp.md](../modules/smp.md).

## Decision
- **Deadlines between ticks.** One CPU at a time owns the sleep queue's
  first deadline and arms its timer for it, so a deadline costs one
  interrupt. Ticks stay at 100 Hz.
- **Timers are descriptors** whose expiries are computed from the clock; an
  interrupt only wakes readers, and only for the next unread expiry.
- **`wait_many` reports state** for up to 64 fds, futex words and children;
  any, never all (NT's wait-all belongs to the NT module). It works by
  watches on wait queues; vnodes offer one hook, `ready`.
- **Channels carry bytes and descriptors** with a kernel-written sender
  per message. Reading and writing never block; waiting is `wait_many`.
- **Two rules instead of a cycle collector:** no channel ends into the
  queue of an end in flight, and no sending an end whose queue holds ends.
- **One urgent class with a share per CPU:** half of each 16 ms while
  normal threads wait. Any thread may ask until users exist.

## Changed from the brief
- One `ready` hook instead of `ready` and `waitq`.
- One spinlock for all channel queues (held for list work only), not a
  kmutex per queue: the two rules look across channels.
- The urgent share is per CPU only. The brief also had a budget per
  thread; the share alone already keeps normal threads running.
- `thread_class` acts on the calling thread only.
- No `file_ready` service entry: nothing uses it yet.
- Timers: the limit of 64 per process is by creator, plus 1,024 in all.

## Considered
An epoll-like object (an fd holding fds brings cycles back), blocking
channel reads (two ways to wait), a collector (a world-wide walk under a
lock), full priorities (one class meets the frame budget).

## Consequences
- The window server (G8, G9), `init`'s services, Mach ports and NT waits
  build on these. Service-table entries are at the table's end.
- No priority inheritance: an urgent thread can wait for a kmutex a normal
  thread holds.
- The sleep queue is a sorted list, walked with interrupts off.
- Timing limits are tested under Apple's hypervisor only
  (`c2o.timing=strict`); emulated boots on a busy Mac miss them.
- Review fixes: a deadline of 0 is armed as 1 (0 means "none" per CPU);
  several urgent wakes preempt as many CPUs as they need; a normal thread
  makes a CPU whose urgent thread used its share look again; channels are
  charged to the process that made them (256 each, a quarter of the queue
  memory, `C2O_ENOMEM`) at their real block size.
