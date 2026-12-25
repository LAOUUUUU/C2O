# 037: Stream sockets: programs can use TCP (N2b)

**Date:** 2026-12-24 · **Status:** built; reviewed 2026-12-25, findings
fixed (below); follows the
approved plan ([research/system-services/RESEARCH.md](../../research/system-services/RESEARCH.md),
section 1 and milestone N2)

How it works: [net.md](../modules/net.md), "TCP sockets (N2b)".

## Why
[036](036-tcp-core.md) made TCP as pure code. This puts it in the kernel and
gives it to programs, with the calls 034 left room for.

## Decision
### Calls
- **The existing calls carry TCP**: `socket` with `STREAM`, `bind`,
  `connect`, `send_batch`, `recv_batch`, `sock_name`, `sock_opt`, and `read`,
  `write`, `fstat`, `dup2`, `wait_many`, `close`. A batch on a stream is
  pieces of one text (scatter and gather). `done` says how much of a piece
  went.
- **Three new calls** for what none of them can say: `listen` (86), `accept`
  (87), `shutdown` (88). `accept` could have been a `recv_batch` that hands
  out descriptors, but only with a structure of its own.
- **Deadlines** are the last argument of `connect`, `send_batch`,
  `recv_batch` and `accept`, monotonic ns as in `wait_many`, read only with
  the flag `C2O_MSG_DEADLINE`. Older programs leave junk in that register,
  and unknown flags were refused before. Datagram reads have it now, too.
- **A deadline that passes is `EAGAIN`** (`connect`: `EINPROGRESS`), the
  answer a call gives that may not wait. `ETIMEDOUT` is kept for a peer that
  no longer answers: after that the connection is over, after a deadline it
  is not.
- **A blocking `connect` after a signal or a deadline goes on waiting** for
  the same address. POSIX says `EALREADY` there and leaves the program to
  poll. Another address, or a call that may not wait, still gets that. If the
  connection was made meanwhile, the first repeated call says 0, not `EISCONN`:
  the program never heard that it worked.
- **No signal for `EPIPE`** on a socket. Pipes keep theirs.
- **`SHUT_ABORT`** is a reset now. Others hide it in a linger time of 0.
- **`REUSEADDR` exists, reads 1 and changes nothing**: what programs set it
  for (a server that starts again at once) always works, and the other thing
  it allows elsewhere (a second listener on a port) never does.
- **`SO_INFO`** gives a structure that may grow; its real size is the result,
  as with addresses. It shows a pending error without taking it.
- `wait_many` has no bit for errors: a connection with an error is READ and
  WRITE, as the core says, and the next call or `SO_ERROR` tells it.

### Kernel
- **The code of a call is the code of its loop**: read the wait queue's
  count, end if no descriptor is left, look at the core, sleep until the
  count moves. The four loops share one function for the last step, which
  the datagram sockets use as well.
- **One sleeping lock for each direction of a socket**, held from the core's
  get to its put while a program's memory is copied, never while waiting.
  Two threads that write at once can mix their text in pieces of 32 KiB; one
  read takes its text in one piece.
- **An error behind text that went is the next call's.** The core's
  `send_get` is told so (`later`) and leaves it, under one lock, as in 034.
  Reading takes everything in a single get and needs no such rule.
- **`accept` loses nothing.** What can fail comes first. If the program has
  no descriptor left, or its memory went away meanwhile, the connection goes
  back to the head of the queue (`net_tcp_unaccept`).
- **Limits are the core's, by user** (036): connections, small blocks and
  bytes, for the user who made the listener or the socket, whoever holds it
  later. TCP sockets have no part in 034's counts (64 for a process, 96 for a
  user), and there is **no limit for a process**: it could only protect a
  user from himself, and a server with 63 clients at most would be no server.
  `NET_ADMIN` lifts none of them, but **the last eighth of all connections is
  for its holders** (`net_config.tcp_reserve`), as with 034's datagram sockets:
  three users could else take every one. Strangers never get those, also not
  through an administrator's listener. The user number 0xffffffff, which
  the core takes for "no limits", is counted as the one below it.
- **Memory: 1/16 of the machine's, at most 28 MiB**, with the other pool's 4
  the plan's 32. It is a limit, taken as it is used.

| Machine | TCP's part | Connections, one user's, kept for `NET_ADMIN` | Shared by the buffers | Largest buffer |
|---|---|---|---|---|
| 10 MiB | 640 KiB | 36, 13, 4 | 282 KiB | 70 KiB |
| 64 MiB | 4 MiB | 231, 86, 28 | 1,892 KiB | 473 KiB |
| 448 MiB and more (4 GiB) | 28 MiB | 1,024, 384, 128 | 19 MiB | 1,008 KiB |

### Room on a machine with 10 MiB
TCP adds 49 KB of kernel code, `tcptest` and `nc` 66 KB of programs, and
there was about 0.2 MiB to spare: the boot archive and the files unpacked from
it were in memory together for a moment. Now **the archive's pages go back
file by file** (`initfs_unpack` tells how far it is). The peak is gone
rather than moved, and the machine now boots with 9 MiB. Nothing else had to
shrink; the smallest machine stays at 10.

## Changes to the reviewed core
- `C2O_NET_TCP` and its conditionals are gone.
- **What programs send leaves free 1/8 of the pool and all that TCP has not
  taken of its part** (`net_keep`). Before it was 1/8 of both together: with 28
  MiB for TCP that is the whole of the other pool, so that no datagram could be
  sent while TCP was full, and while it was not, datagrams could take what was
  promised to connections. 036's promise that nothing changes for the others
  did not hold there.
- New: `net_tcp_get`, `net_tcp_unaccept`, `net_tcp_drop_closed` (tests), the
  pending error in `net_tcp_info`, `later` in `net_tcp_send_get`.

Also: a network device that died shows its cable as out before its interface
goes down, not a moment after.

## Result
130 mutants of the socket calls, 123 caught. 1 GiB each way through QEMU's
network with SHA-256 compared: 830 and 1,377 Mbit/s with 1 CPU, 10,441 over the
loopback ("Measured" in net.md).

## What the review found
An independent review (2026-12-25) found no fault in memory, lifetimes, lock
order or privileges, but:
- **Lost text**: a `shutdown(SHUT_WR)` between a send's get and its put threw
  the piece away, and the send counted it. `shutdown` now takes the lock for
  sending, and the core's put says how much it took, so that a reset in that
  moment is not counted either.
- **The peer's name** was given while connecting and after the end, against
  the header, which now says when there is one.
- **A send buffer smaller than a segment** moved once in 200 ms: its text waited
  for more that could not come. A full buffer holds nothing back.
- **A send that never waited** never looked at its deadline or at signals.
- An empty message at the end of a batch kept the text before it back; a
  `connect` repeated after a signal could say `EISCONN`; three users could take
  every connection.

Each has a test that failed first (`tests/host/net/test_sock.c`,
`test_tcp_kernel.c`). In the boot tests the bad cable loses the answers to
every FIN now, so that the machine that closes first must stay long enough; and
the tests with threads at random go on until enough has happened instead of
wanting it within 3 s, which had failed on a busy Mac.

## Clean-room sources
None beyond those of 036. The error numbers for Mac programs are from the
public SDK header `sys/errno.h`. The shapes of the calls follow 034; names
that programs know (`listen`, `accept`, `shutdown`, `NODELAY`) are POSIX's.
