# The network (N0, N1, N2)

TCP, UDP and ping over IPv4: a virtio-net driver, a pure core (packet buffers,
Ethernet II, ARP, IPv4, ICMP, UDP, routes, loopback) and sockets as file
descriptors. Plan:
[research/system-services/RESEARCH.md](../../research/system-services/RESEARCH.md)
section 1; decisions [031](../decisions/031-network-core.md) (the core) and
[034](../decisions/034-first-packets.md) (driver, kernel, calls),
[036](../decisions/036-tcp-core.md) (TCP in the core) and
[037](../decisions/037-stream-sockets.md) (TCP sockets). No IPv6 or DHCP.

## Using it
```
qemu ... -netdev user,id=n0 -device virtio-net-device,netdev=n0 -append "c2o.net=10.0.2.15/24,10.0.2.2"
c2o:/$ ping 10.0.2.2
c2o:/$ netinfo
c2o:/$ nc 10.0.2.2 8080
c2o:/$ nc -l 7000
```
`c2o.net=ADDRESS/PREFIX[,GATEWAY]` sets up net0. Without it every interface
is off and has no address, until `netd` (later) or an administrator's
`net_config` calls change that.

## In the kernel (N1)

| File | What |
|---|---|
| `kernel/include/virtio_net.h`, `kernel/drivers/virtio_net_core.cpp` | the driver's pure part: features, configuration, receive slots, what can be a frame |
| `kernel/drivers/virtio_net.cpp` | the driver |
| `kernel/include/netk.h`, `kernel/net/netk.c` | the stack in the kernel: lock, memory, thread, interfaces, `c2o.net=`, `net_config` |
| `kernel/net/sock.c` | sockets as files, calls 78-84 and 86-88 |
| `kernel/net/stream.c`, `kernel/net/sock_int.h` | what is TCP's own in them |
| `kernel/include/netabi.h`, `kernel/net/netabi.c` | pure: errors, addresses, names, the boot option |
| `user/c2o/net.c` (`c2o net`, `ping`, `netinfo`, `nc`: [commands.md](commands.md)), `user/nettest.c`, `user/tcptest.c`, `user/nets.h` | programs |

## The path of a frame
- **In:** the device fills one of 128 slots (fewer for a large MTU: 512 KiB
  at most) and interrupts; the handler only wakes the `net` thread. The
  thread checks the length and the header, copies the frame into a buffer of
  the stack's pool, gives the slot back and calls `net_input`. 64 frames,
  then the timers and the next device.
- **Out:** the stack's buffer itself, behind a constant header of zeros. Up
  to 128 on the way; a frame more is lost (`tx_full`), as in any full queue.
- **Checked:** the ring's rules (the virtio core), 14 bytes to MTU + 14, no
  segmentation header, one buffer per frame. The flags are not believed: no
  checksum offload is taken.
- **The cable** (STATUS): `C2O_IF_LINK` follows it. When it comes back, the
  addresses are announced again and ARP starts afresh; also when it was out
  so shortly that the link is up whenever we look. That is one step under one
  lock (`net_if_renew`): nobody ever finds the interface down because of it.
  A device that changes its configuration all the time gets it, and its line
  on the console, four times at once and then once a second; what comes in
  between is done late, never forgotten. While the cable is out, sending works
  and the frames are lost.
- **A broken device** (ring rules, or it asks for a reset): interface off,
  device reset, buffers back once the reset finished. It stays dead.

## The calls
Structures and rules are in `kernel/include/c2o_abi.h`.

| Call | What |
|---|---|
| 78 `socket(family, type, protocol, flags)` | `INET`; `STREAM` (TCP), or `DGRAM` with `UDP` (default) or `ICMP` (echo); `C2O_SOCK_NONBLOCK` |
| 79 `bind(fd, addr, len)` | port 0: one of the kernel's choice. Under 1024: `NET_ADMIN`, else `EPRIV` |
| 80 `connect(fd, addr, len, flags, deadline)` | TCP: below. Datagrams: fixes the peer and our address; errors from the net then reach reads and sends |
| 81 `send_batch(fd, msgs, n, flags, deadline)` | up to 64 datagrams; never waits |
| 82 `recv_batch(fd, msgs, n, flags, deadline)` | waits for the first (unless `DONTWAIT`), takes what else is there |
| 83 `sock_name(fd, which, addr, len)` | our address or the peer's |
| 84 `sock_opt(fd, opt, buf, len, set)` | `NONBLOCK`, `TTL`, `BROADCAST`, `IFINDEX`, `ERROR` |
| 85 `net_config(op, arg, len)` | interfaces, addresses, routes (looking: everyone), changes and counters (`NET_ADMIN`) |
| 86 `listen`, 87 `accept`, 88 `shutdown` | TCP only, below |

- **As files:** `read` and `write` are one datagram each, up to 65,507 bytes
  whole; `read` drops what doesn't fit (`recv_batch` says so). `fstat` type 9.
  `dup2`, inheritance by `spawnx`'s map and passing over a channel work.
- **Waiting:** `wait_many`: `READ` when a datagram or, on a connected socket,
  an error is there; `WRITE` always. A signal ends a blocked call (`EINTR`).
  Closing the last descriptor ends it too (`EBADF`); one that is left
  anywhere, in another process or in a message on its way, keeps it, and so
  does a `wait_many` on the socket until that ends.
- **Errors** -35 to -47 came with N1, -48 to -51 with TCP (N2b). The Mac pack maps them (`packs/mac/darwin_sys.c`).
- **Echo sockets:** the "port" is the identifier in `bind` and names, the
  sequence number in messages.
- **Privileges** are checked when something is asked for: a socket bound to
  port 53 keeps it when passed to somebody else.

## TCP sockets (N2b)
| Call | On a `STREAM` socket |
|---|---|
| `connect` | waits until the connection is made or has failed. May not wait: `EINPROGRESS`, then WRITE in `wait_many`, then `SO_ERROR` |
| `listen(fd, backlog, 0)` | up to 128 finished connections wait for `accept` |
| `accept(fd, addr, len, flags, deadline)` | a new fd; `C2O_SOCK_NONBLOCK` is for that one |
| `send_batch`, `write` | the messages are pieces of one text; waits until all is taken; `done` of the last says how much |
| `recv_batch`, `read` | what is there, at least a byte; 0 bytes: the other end is done. `C2O_MSG_PEEK` leaves it there |
| `shutdown(fd, how)` | `SHUT_WR`: the rest goes, then the end. `SHUT_RD`: what comes is thrown away. `SHUT_ABORT`: reset now; a listener stops |
| `close` | the kernel sends the rest and ends the connection by itself (at most about 5 minutes, longer only while it gets on); with unread text it is a reset |
| `sock_opt` | `NODELAY`, `KEEPALIVE`, `KEEPIDLE`, `KEEPINTVL`, `KEEPCNT`, `USER_TIMEOUT`, `SNDBUF`, `RCVBUF`, `REUSEADDR`, `INFO`, and `NONBLOCK`, `TTL`, `IFINDEX`, `ERROR` |

- **A deadline**: the flag `C2O_MSG_DEADLINE` and monotonic ns as the last
  argument. When it passes the call says what one that may not wait says:
  `EAGAIN`, or `EINPROGRESS` from `connect`. The connection goes on.
  `ETIMEDOUT` always means that the peer no longer answers and all is over.
- **What a call moved is counted** also when a signal, a deadline or an error
  ends it. The error is then the next call's. It is told once, to whoever
  asks first; after that reading gives 0 and sending `EPIPE` (no signal).
- **`C2O_MSG_MORE`** keeps a last short segment back until more follows, or
  until the buffer is full.
- **A send that never has to wait** (a peer that reads as fast) looks at its
  deadline and at signals after every 32 KiB.
- **The peer's address** (`sock_name`) is there from the moment the connection
  is made until its last state is over; before and after it is `ENOTCONN`.
- **`connect` again** after `EINTR` or `EINPROGRESS` goes on waiting; if it was
  decided meanwhile, the first call tells (0 or the error), later ones say
  `EISCONN`.
- **`shutdown(SHUT_WR)`** while another thread sends: the end goes behind the
  piece that is being copied, and the send counts exactly what went.
- **Several threads** may use one socket. Two that send at once can have their
  text mixed in pieces of 32 KiB; what one read returns is in one piece.
- **`wait_many`**: READ for text, the end or an error (a listener: somebody
  waits); WRITE for room, an error, or when connecting is decided; HUP when
  both directions are over. A socket that was never connected shows all three.
- **On an error of `accept` no connection is lost**: without a free fd
  (`EMFILE`) it waits for the next call.
- **A listener's options** are its new connections', `NONBLOCK` excepted.
- **In a program**: `net_dial`, `net_serve` and `net_write_all` in
  `user/nets.h`.

How it waits, and which lock is held when: [decision
037](../decisions/037-stream-sockets.md), "Kernel".

| Machine | TCP's memory at most | Connections | One user's | Kept for `NET_ADMIN` | Largest buffer |
|---|---|---|---|---|---|
| 10 MiB | 640 KiB | 36 | 13 | 4 | 70 KiB |
| 64 MiB | 4 MiB | 231 | 86 | 28 | 473 KiB |
| 448 MiB and more | 28 MiB | 1,024 | 384 | 128 | 1,008 KiB |

Past a limit `socket` gives `EAGAIN`; a stranger's connection stays half open
until there is room. The limits count for the user who made the socket or the
listener, whatever the number of processes, and `NET_ADMIN` doesn't lift them. The last eighth of all
connections is for sockets that a holder of `NET_ADMIN` opens, so that people
who take all they can leave an administrator some; connections from outside
never get one of those, whoever listens.

## Memory and limits
| Limit | Value |
|---|---|
| Pool | 4 MiB, on machines under 32 MiB 1/8 of RAM (at least 1 MiB) |
| All socket queues | 1/2 of the pool |
| Each queue's own | 4,162 bytes: one datagram that fills an Ethernet frame, always |
| The rest of that half | shared; one queue at most as much as is still free |
| One queue | 64 datagrams, 400 KiB |
| Kept from what programs send | 1/8 of the pool |
| Receive slots per device | 128 of 2 KiB; outside the pool |
| Sockets | 256, fewer with a small pool (98 on a 10 MiB machine); 64 per process, 96 per user (3/8), counted for who made them; 32 (1/8) kept for `NET_ADMIN`, whose holders have no other limit |
| Interfaces | 7 devices and `lo0` |

All sizes are what a buffer costs the heap (`kmalloc_share`: a small
object's share of its page), not what it was asked for: a full Ethernet frame
4,162 bytes, a 60-byte one 199, the largest datagram 129 KiB in one piece and
183 KiB as 45 frames. How the pool is divided and why:
[decision 034](../decisions/034-first-packets.md), "Budgets".

| 224 sockets nobody reads, 4 MiB pool | Charged | Pages taken | Before the review |
|---|---|---|---|
| 18 bytes each | 1,913 KiB | 1,896 KiB | 1,848 charged, 2,760 taken |
| 200 bytes | 1,913 KiB | 1,912 KiB | 2,038, 4,224 |
| 1000 bytes | 1,910 KiB | 1,912 KiB | 2,038, 7,616 |
| 1472 bytes | 1,910 KiB | 1,912 KiB | 2,039, 5,352 |

`ENOMEM` from a send means the pool is at its limit; nothing waits for room.

**The largest datagram** (65,507 bytes) gets through both ways at every MTU
from 576 to 1500 (tested in steps of 7) and up to 65,535, with pools of 1,
1.25 and 4 MiB. What it needs there:

| Where | At most | Room for it |
|---|---|---|
| Waiting for ARP, whole | 129 KiB | 192 KiB with 1 MiB |
| Its fragments being put together | 105 KiB (MTU 576 to 1500), 134 KiB (any) | 192 KiB with 1 MiB |
| Leaving: the whole and all its fragments, for a moment | 435 KiB (MTU 891, the worst from 576 to 1500) | what is free, less the 1/8 kept |
| Arrived: the finished copy beside its fragments | 129 KiB more | what is free |

The last two come from the free part of the pool, so with a small one that is
mostly full they can fail: a send says `ENOMEM`, or, when the datagram had
waited for an address, the socket gets the error `ENOMEM`; one that arrives is
lost and counted (`no_memory`). Below an MTU of 532 the peer's largest needs
more than 128 fragments and is refused (`reass_limit`).

That is the stack's side. The driver has 128 transmit slots and drops what
finds none (`tx_full`): at MTU 576 one such datagram is 119 frames, so a
second one right behind it can lose pieces on a slow device, and below an MTU
of about 540 one alone has more frames than slots.

## Measured
One Mac (M3), QEMU 11.1.3's user network, an echo server in Python, 16
datagrams on the way at a time. The Python server and QEMU's own network are
part of every figure, so these are floors, not limits.

| | ping, fastest of 20 | 64 bytes, there and back | 1472 bytes |
|---|---|---|---|
| Emulated, 1 CPU | about 95 us | 9,000 /s | 7,700 /s (90 Mbit/s each way) |
| Emulated, 4 CPUs | about 100 us | 12,000 /s | 11,000 /s (130 Mbit/s) |
| Apple's hypervisor, 1 CPU | 22 us | 15,000 /s | 16,800 /s (198 Mbit/s) |
| Apple's hypervisor, 4 CPUs | 27 us | 15,000 /s | 10,900 /s (128 Mbit/s) |

A flood of about 30,000 frames a second at 48 sockets nobody reads: a 49th
socket got every answer (5,858 of 5,858). The test wants 98 of 100.

After the review's fixes, old and new image in turn on a Mac busy with other
work (so all of it slower than the table): no difference beyond the noise.
1472 bytes, emulated: before 3,368, 3,139 (1 CPU) and 3,695, 4,234 (4 CPUs);
after 3,903, 3,134 and 3,819, 3,988 datagrams a second.

### TCP (N2b)
The baseline of the plan: `tcptest tcp-rate` under Apple's hypervisor on the
same Mac, 1 GiB each way through QEMU's user network to a Python program (it
compares the SHA-256, the guest compares every byte that comes back), and 256
MiB from one thread to another over the loopback. No segment was sent again.

| Mbit/s | To the host | From the host | Loopback |
|---|---|---|---|
| 1 CPU | 830 | 1,377 | 10,441 |
| 4 CPUs | 784 | 1,688 | 10,468 |

On a Mac busy with other work it was down to a quarter of that. Until the
kernel's `memcpy` and `memset` worked in words (2026-12-25) the loopback made
3,200 Mbit/s and the way to the host 730 to 800: the checksum, still two bytes
at a time, is the next thing there.

What holds a transfer to the host back is the way, not the stack: QEMU's
network offers a window of 65,535 bytes without scaling and takes about 14 us
for each frame. The window is always full, and the round trip of 0.6 ms is the
time it takes to empty. Larger segments to the device (N5) are the answer.

## Not in N1
Checksum and segmentation offloads, `EVENT_IDX`, several queues, polling
without interrupts (every frame costs one while the thread runs); recovery of
a dead device; `MSG_PEEK` on datagrams, buffer sizes and address reuse for datagrams, disconnecting; multicast; ancillary data.

## What N1 changed in the core
N0 was reviewed before; these are the parts to look at again.
- **`net_env.size`**: the pool's limit counts what the host's allocator gives
  up for a buffer. NULL: the bytes asked for (most host tests).
- **`sock_deliver`**: all queues have half of the pool; in it one datagram's
  room for each, the rest shared with a dynamic threshold. Before, 256 queues
  of 192 KiB could fill the pool and starve everything else.
- **`net_new`** divides the pool: how many sockets, how much for fragments and
  for ARP. `net_sock_max` tells the first.
- **`net_if_setup`**: address, gateway and switch, all or nothing.
- **Port and identifier 0** match no socket: they mean "none yet", and a
  forged ICMP error or echo reply could reach any fresh socket.
- **`pb_alloc_keep`, `net_txbuf(.., data)`**: datagrams and fragments leave 1/8
  of the pool free; ARP, ICMP and received frames may use it.
- **`net_sock_buf`, `net_sock_send_buf`, `net_sock_take`**: whole buffers
  handed over, so that a program's memory is copied outside the lock and only
  once. `net_sock_send` and `net_sock_recv` run on the same code.
- **`later`** of `net_sock_send_buf` and `net_sock_take`: a batch behind its
  first message leaves a pending error where it is, for the next call.
- `net_sock_info`, `net_sock_ready`, `net_if_info`,
  `net_route_at`, `net_next`: looking. `net_usage` counts the bytes in all queues.
- **`ip4_cut`, `arp_output`**: a datagram waits for its address whole and is
  cut when it leaves, for the MTU of that moment. Before, its fragments waited,
  and at MTUs from about 880 to 1410 those of the largest cost more than the
  room there is: the send said all was well and the datagram was gone.
- **`pb_carve`, `reass.c`**: fragments are copied into stores of 4,040 bytes
  (one page) that they share. Before, each kept the buffer it came in.
- **`net_if_renew`**: the cable was out, in one step.
- Nothing changed in the rules of ARP, IP, ICMP or reassembly.

## TCP in the core (N2a)
Pure code like the rest of the core. Interface: `kernel/include/net_tcp.h`. Decision [036](../decisions/036-tcp-core.md) has
the reasons and what departs from the plan and the RFCs.

| File | What |
|---|---|
| `kernel/include/net_tcp.h` | the interface, all limits |
| `kernel/net/core/tcp.c` | calls, the table of endpoints, ports, small blocks, time, ICMP |
| `kernel/net/core/tcp_in.c` | options, the state machine, handshakes, cookies, text behind gaps |
| `kernel/net/core/tcp_out.c` | what to send when, options, windows, probes |
| `kernel/net/core/tcp_rec.c` | what is on its way: SACK, RACK-TLP, recovery, round trips, timers |
| `kernel/net/core/tcp_cc.c` | CUBIC, HyStart++, PRR; no connection in it |
| `kernel/net/core/tcp_buf.c` | the budget and the chunked buffers |

## TCP: driving it
- **A handle** is a connection or a listener. `open` takes the owner (the
  user) and says why when it fails: `NET_EDQUOT`, `NET_ENOSPC`, `NET_ENOMEM`.
  Then `bind` and
  `listen`, or `connect`; `accept` gives new handles. `close` comes last, and
  the core finishes alone: sends the rest, FIN, waits. `abort` is a RST now.
- **Nothing waits.** `NET_EAGAIN` or `NET_EINPROGRESS`, then the events `IN`,
  `OUT`, `HUP`, `ERR` (level triggered; `net_tcp_events`). The notify function
  may only wake; it runs under the lock.
- **Copying outside the lock:** `send_get` gives pieces of the send buffer,
  the caller fills them without the lock, `send_put` sends. `recv_get` and
  `recv_put` the same way. One at a time for each direction; the pieces stay
  valid until put even if the connection dies. The caller keeps its reference
  to the handle from get to put. No event comes when another reader's get is
  done: give each direction a lock of its own, held from get to put and not
  while waiting.
- **Back-pressure:** a send takes what there is room for. `OUT` comes back when
  a quarter of the buffer or two chunks are free, or nothing is queued.
  `NET_ENOMEM` only when nothing is queued and the pool is empty: no event
  follows, try again later.
- **Time:** `net_tick` and `net_next` as before; `net_env.usec` gives
  microseconds of the same clock.
- **Accounting:** `net_config.tcp_limit` (default 4 MiB) is added to the pool.
  `net_tcp_usage_get`, `net_tcp_info` and `net_tcp_owner_get` say what is
  held. The owner is the user.
- **For the kernel** (N2b): `net_tcp_get` reads an option back,
  `net_tcp_unaccept` puts a connection back into the listener's queue,
  `net_tcp_drop_closed` ends all that no program holds, `later` in
  `net_tcp_send_get` leaves an error for the next call.

## TCP: memory
Counted as the kernel's heap charges it, measured on that heap:

| | Bytes |
|---|---|
| Idle connection (block of 480) | 586 |
| With a byte to send | 4,956 (one chunk, 16 records) |
| With a byte unread | 4,682 (one chunk) |
| Set aside for each connection | 9,051 |
| Half-open handshake, TIME-WAIT | 133 (96) |
| 473 KiB unread | 481 KiB |

| TCP's part | Connections | Handshakes | TIME-WAITs | Shared |
|---|---|---|---|---|
| 4 MiB | 231 | 256 | 985 | 1,892 KiB |
| 512 KiB | 28 | 123 | 123 | 232 KiB |
| 128 KiB, the least | 7 | 30 | 30 | 58 KiB |

The code is 48 KB. One owner may have 3/8 of the connections, 3/8 of the
small blocks and half of the bytes. A buffer is at most a quarter of the shared part and 1,008 KiB. An idle
connection has no chunks, no records and no directory.

## TCP: behaviour worth knowing
- **Loss:** a segment is lost when one sent later has arrived and a quarter of
  the shortest round trip has passed, or at once after three SACKs if this
  path never reordered. Without an answer the last segment goes again after
  two round trips (at least 10 ms), and only then the timeout (1 s at least,
  doubling to 60 s) comes. Without SACK: the third duplicate.
- **Giving up:** data after 5 minutes (`USER_TIMEOUT`), a SYN after 3. A
  closed window may stay closed for ever as long as the peer answers. ICMP
  ends a connection only while it is being made; later it is `soft_error`.
- **After close** a connection has 5 minutes, and longer only while 60 KiB a
  minute get through. When its owner is at a limit closed ones are reset to
  make room, first those that have delivered all, TIME-WAITs before those
  that have not. When all blocks are taken a program that opens one may end
  any owner's closed connection; a stranger who connects only those of the
  owner he connects to.
- **Keepalive** is off; 2 hours, then 9 questions 75 s apart.
- **Forged segments:** RST only with the exact next number, SYN never, text and
  FIN only with an ACK number in the right range, ICMP only if it quotes
  something on its way. A claim of a smaller path MTU than what has already
  arrived counts only if the segment then times out.
- **Smaller MSS** than 64 offered by a peer counts as 64; ours goes down to 16
  on a link with an MTU of 68. Largest segment 16,128 bytes.
- **Work per segment** is bounded: at most 1,024 records, 61 pieces behind
  gaps, 4 SACK blocks, 32 segments sent (the rest a millisecond later, there
  is no pacing).
- **A second program on a port:** one handle may bind or listen on an address
  and port. Connections from a listener and TIME-WAITs do not block it.

## TCP: measured
`make -f mk/net.mk bench-tcp`, one thread of an M3 for both programs, both
stacks and the copies in between: loopback 16 to 18 Gbit/s, MTU 1500 6.8 to 7.8, MTU
9000 13.6 to 14.8 (the Mac was busy). In the simulator, 20 MB over 100 Mbit/s with 20 ms round
trips: 88 Mbit/s including the start; with 0.1 % lost about 30, with 1 % lost
about 7 (CUBIC's own answer to random loss). Two transfers on one 20 Mbit/s
link: 96 % used, Jain's index 0.98.

## TCP: not built
A path MTU cache, probing upwards, Accurate ECN (N2c, if
wanted); pacing; undoing a reduction that was not needed; urgent data; Fast
Open (the plan says no).

## TCP: tests
`tests/host/net/test_tcp_*.c` and `fuzz_tcp.c`, part of `make test-host`; the
inside of both stacks is counted anew after every step (`tcp_check.h`). A
million segments: `make -f mk/net.mk fuzz-tcp-long`.

## TCP sockets: tests
- **Host**: `test_sock.c` runs the kernel's own `sock.c` and `stream.c` on the
  real core with POSIX threads (`sock_env.h` is the kernel around them): what
  each call says, waiting and what ends it, bad memory, fds that run out,
  limits, eight threads at random, all memory back. Run once under
  ThreadSanitizer, too. `test_tcp_kernel.c`: what the core got for this.
- **Boot** (`net-tcp-*`, 16 cases; `NET_HVF=1` adds three): `/bin/tcptest` over
  the loopback (calls, signals and closing under blocked threads, a child's
  listener, an fd through a channel, a process that dies, 100 clients of one
  server), threads at random, one user's limit on three machine sizes, 10
  MiB; `tcphost.py` behind QEMU's user network: echo, reset, refused, an
  address nobody has, 5 MB each way, 50 clients that come through a forwarded
  port; `tcppeer.py`, a host with a TCP of its own that says nothing, plays
  with its window, sends thousands of wrong segments between right ones,
  floods with 3,000 SYNs while an honest client connects, and resets; two
  C2Os with four connections, over a good cable and one that loses, doubles
  and reorders frames (`relay.py`). `tcpdump` reads what the guest sent.

**Mutation checks** (102, of the socket calls, judged by the host tests): 96
caught, 20 of them only after better tests; one of those tests showed that an
error behind an empty first message of a batch was lost. The six that live:
a cap on reads that the callers have, too; a flush after everything went; a
check of the option number that the core repeats; two ways to say "no
deadline" (a deadline the clock never reaches does the same); and taking the
wake-up away from a connection that goes back into the queue, before its
socket is freed (the moment between the two is too short to hit).
Of the code changed after the review 28 more: 27 caught, 4 of them only after
better tests; the other one can't be told apart.

## The core (N0)
Pure code without kernel calls, tested on the host. `mk/net.mk` also compiles
it by itself to check that it is freestanding.

## Files
| File | What |
|---|---|
| `kernel/include/net.h` | the whole interface |
| `kernel/net/core/pbuf.c` | packet buffers and their pool |
| `kernel/net/core/cksum.c` | Internet checksum, incremental update |
| `kernel/net/core/stack.c` | interfaces, addresses, input demultiplexing, time, loopback, counters |
| `kernel/net/core/ether.c` | Ethernet II output |
| `kernel/net/core/arp.c` | ARP and its cache |
| `kernel/net/core/route.c` | routing table |
| `kernel/net/core/ipv4.c` | input checks, source selection, output, fragmentation |
| `kernel/net/core/reass.c` | reassembly |
| `kernel/net/core/icmp.c` | echo and errors |
| `kernel/net/core/udp.c` | UDP and the sockets (ICMP echo sockets too) |
| `kernel/net/core/siphash.c` | SipHash-2-4, for the identification field |

## Driving it
- `net_new(env, config)`: `env` gives `alloc`, `free`, `lock`, `unlock`,
  `random` and what an allocation costs (`size`). There are no globals.
- `net_if_add` with a MAC, an MTU and `xmit`, then `net_if_set_up` and
  `net_addr_add`. `lo0` (ifindex 1, 127.0.0.1/8) exists from the start.
- Received frames: `net_input(s, ifindex, pbuf, now)` takes the buffer.
  Drivers take receive buffers from `net_pool(s)`.
- Time: milliseconds that never go back, passed to every call that needs
  them. `net_tick(s, now)` runs what is due and returns the next deadline.
  Call it again after other calls: they may have set an earlier one.
- `xmit` and a socket's `ready` callback run with the stack's lock held.
  `xmit` must not call back into the stack; `ready` may only wake.
- The lock does not keep a socket alive. Whoever calls a `net_sock_*`
  function holds a reference to the socket across the call; close comes
  last. The same for `net_free` and every call on the stack.
- `alloc` and `free` must be safe from any thread that frees a pbuf. A
  received frame is one buffer. Free every pbuf before `net_free`.

## API
| Calls | For |
|---|---|
| `pb_alloc/clone/carve/copy/free/free_chain`, `pb_push/put/pull/trim` | buffers: push and put are refused while the store is shared |
| `ck_add/finish/of`, `ck_update16/32`, `ck_pseudo4` | checksums |
| `net_new/free/pool`, `net_if_add/set_up/renew/set_mtu`, `net_addr_add/del` | setup |
| `net_route_add/del/lookup` | routes |
| `net_input`, `net_tick` | frames and time |
| `net_sock_open/close/notify/set/bind/connect/send/recv/error/name` | UDP and ping |
| `net_arp_state`, `net_stats_get`, `net_usage_get` | looking inside |

Errors are `NET_E*`; `netabi_err` maps them to the system calls' codes.

## Behaviour worth knowing
- **ARP entries.** Only our own need to send makes one. What a request says
  about its sender is answered and forgotten, so the first datagram to a
  host that just asked for us waits one round trip.
- **A second hardware address** for an entry does not change it. The address
  held is asked alone and everybody by broadcast, 3 rounds 1 s apart; a
  round counts only if both questions were sent. Any ARP from the held
  address, or any frame for us from it, ends the attempt: kept, counted in
  `arp_conflict`. Only after silence in all 3 rounds: another address that
  answered is taken; two others: the entry is forgotten; none: kept. At most
  one attempt every other second per entry; datagrams keep going to the old
  address meanwhile, and the entry neither expires nor fails its own probe.
  So a holder that gets one answer through in 3 rounds is not replaced.
  What this does not stop: a host on the link winning the race for the first
  answer, silencing the true owner, or forging the old address to keep a
  wrong or dead entry alive.
- **A replaced router** (same IP address, new card) cuts us off for about
  3 s when it announces itself. When it does not, about 33 s with traffic
  flowing: the entry stays reachable 30 s, then 3 unanswered probes drop it
  and the next datagram asks everybody (measured in the simulator's time:
  3.0 s and 33.1 s, the latter as before the rounds).
- A probe of our own counts only questions that were sent.
- **Strangers.** An echo reply or ICMP error to a host we have no entry for
  makes a stranger's entry: at most 64, evicted first, never taking one of
  ours. Their waiting datagrams get 64 KiB, and ours push them out. The core
  cannot know that an application's UDP answer goes to a stranger: a service
  that answers spoofed sources makes entries that count as ours. When the
  table is full of ours, questions never answered go first, before stale and
  probed entries: a burst to more new hosts than there is room for then loses
  waiting datagrams rather than a neighbour that once answered.
- **Waiting datagrams.** While an address is being resolved, 3 datagrams
  wait per entry; older ones are dropped. A burst to a new neighbour loses
  most of itself, ping replies to it included. Each waits in one piece; if
  there is no memory to cut it when the address comes, its socket gets
  `ENOMEM` (one that isn't connected finds it only in `C2O_SO_ERROR`). Late
  errors go by ports and addresses: a new socket that took over the same ones
  within those few seconds can get the old one's. A reply to a stranger waits only up to about 32 KiB. TCP will retransmit; UDP
  senders see loss.
- **Reassembly.** A mark for congestion (CE) on any fragment is one on the
  whole; with a fragment that is not ECN-capable the datagram is dropped (RFC
  3168 5.3). Any overlap ends the whole datagram. An exact copy of a
  fragment is passed over. A source with 4 datagrams unfinished loses its
  oldest: refusing instead let late copies of finished datagrams shut a
  peer out for 30 s (found by netsim).
- **Source checks on input.** Multicast, reserved, subnet broadcast and
  127/8 sources are dropped, as is our own address from outside. For the
  way back the best route to the source over all interfaces is looked up,
  and the receiving interface must have one with as long a prefix: a default
  route on one card does not make the other card's subnet believable there.
  Two default routes make far sources believable on both.
  `NET_IF_RPF_LOOSE` accepts any source some route reaches. The check is
  skipped while the interface has no address.
- **Strong host.** A datagram is taken only for an address of the
  interface it came in on, and a reply from an address leaves only by that
  address's interface.
- **No address yet** (DHCP): only UDP, only to sockets tied to that
  interface with `NET_OPT_IFINDEX`, and no ICMP goes out.
- **ICMP.** Echo requests to broadcasts are not answered. Errors are not
  sent about ICMP errors, broadcasts, multicasts, link broadcasts or later
  fragments. An error quotes at most 548 bytes. Redirects and source
  quench are ignored. Unconnected sockets get errors through
  `net_sock_error`; connected ones also from `send` and `recv`.
- **Received errors** are believed only when the quoted source is the
  address the error came to (127/8 only on the loopback), and go only to a
  socket whose address, ports and interface fit. A guessed port pair from a
  stranger is still enough for UDP, as RFC 5927 describes for TCP without
  sequence checks.
- **Errors we send** are limited twice: by a slot for the destination (128
  slots, chosen by SipHash of the address under the stack's key) and over
  all. Each error takes 1 to 3 tokens of both at random. Nothing is ever
  evicted, so errors to others do not show in what an address is told. The
  cost: two addresses in one slot share about 10 errors a second, and someone
  holding an address in the same slot as another can tell, through the noise,
  that errors went there. The shared limit is likewise observable only with
  noise, not hidden. Echo replies have one plain shared limit.
- **IPv4 header.** Options are checked and passed over; source routes drop
  the datagram. Any received TTL is accepted. DF is never set.
- **Identification** is SipHash-2-4 of source, destination and protocol
  under a key made at start, plus a counter shared by those in the same one
  of 64 buckets (RFC 7739 5.3). Reading one's own values shows how much was
  sent in that bucket, not what another destination gets next.
- **Privileged ports** are not a matter for the core: `kernel/net/sock.c`
  decides.

## Limits
All are `#define`s in `net.h`.

| Limit | Value | Why |
|---|---|---|
| Pool (all buffers of a stack) | 4 MiB, configurable | the plan's "receive pool 1-2 MiB" plus socket queues |
| Largest buffer | 68 KiB | a 65535-byte datagram with headers |
| Interfaces, addresses each, routes | 8, 8, 64 | a host, not a router; tables are searched whole |
| ARP entries, of them for strangers | 128, 64 | a flood cannot take the other half |
| ARP waiting | 3 datagrams and 192 KiB per entry, 512 KiB in all (3/16 of a small pool), 64 KiB of it strangers' | holds one largest datagram, which waits whole (129 KiB), at any MTU |
| ARP times | retry 1 s, 3 tries, claim rounds 3 of 1 s (one attempt per 2 s), reachable 30 s, stale 10 min | RFC 1122 2.3.2.1 |
| Reassembly | 16 datagrams, 4 per source, 128 fragments, 512 KiB (3/16 of a small pool), 30 s | bounded memory and work; the time is not extended. RFC 1122 recommends 60 to 120 s; 30 s frees memory sooner |
| Sockets | 256; a small pool has fewer | bounds port search and demultiplexing |
| Socket queue | 64 datagrams and 400 KiB of buffers | three largest datagrams |
| ICMP errors per slot | 20 tokens/s burst 20, 128 slots: 7 to 20 errors | RFC 1812 4.3.2.8; no eviction |
| ICMP errors over all | 100 tokens/s burst 100, 1 to 3 per error: 33 to 100 errors | the count cannot be read exactly |
| Echo replies | 100/s burst 100 | |
| Loopback queue, work per call | 64, 256 | for TCP; nothing in N0 reaches them |

How N1 divides the pool: "Memory and limits" above.

## Work and memory per frame
Each frame costs a fixed number of table scans (at most 128 ARP entries,
64 routes, 16 reassembly places, 256 sockets, and
the waiting queues when the shared room is full). Reassembly walks at most
128 fragments.

One received frame causes at most **one reply datagram** (an ARP reply, an
echo reply or an ICMP error), two ARP questions (one claim round: the holder
and everybody), and
the release of at most 3 waiting datagrams, cut to fragments then. In frames: a datagram with n
bytes after its IP header leaves in n divided by (MTU - 20, rounded down to
a multiple of 8), rounded up: at most 45 for the largest at MTU 1500, 1365
at MTU 68.

`struct net_stack` was 15.9 KB before TCP, a socket 104 bytes. The kernel build of the
core is 33.8 KB of code with no data or bss.

## Ready for IPv6
- IPv6: `struct net_addr` carries a family; the socket calls take it.
  Ethernet demultiplexing gets one more type. Routes, ARP and reassembly
  are IPv4 only and get siblings.

## Not built
Per-destination PMTU cache (TCP finds each connection's path MTU by itself;
the "fragmentation needed" MTU is reported to UDP sockets), IGMP and multicast sending, interface
removal, socket reuse options.

## What the review found
An independent review after the first version found no memory fault, but
promises that did not hold: a flood of pings from spoofed neighbours pushed
the gateway out of the ARP table and filled the waiting room, so one ARP
request then took over its address; an address learned from a request was
used unasked and never corrected; the reverse-path check accepted anything on
the interface with the default route; an ICMP error from the wire could
reach a loopback socket, or a socket tied to another card; the
identification counter was readable by a stranger in the same bucket; an
echo reply ignored the socket's address; the error limit was a countable
global; the freestanding check passed without its tool; and the lifetime
rule and the reply bound were not written down. All are fixed, each with a
test (`tests/host/net/test_net_review.c`), and the fuzzer now runs two
interfaces with default routes and checks these promises after every frame.

A second pass over the fixes found four more: one lost answer from the true
holder let a claimant replace it, and a question that could not be sent still
opened the door to an unasked answer; the error table's eviction told a
scanner whether its spoofed probe had caused an error; our own unanswered
questions pushed out neighbours under probe; and a datagram too big to wait
emptied the queue before being dropped.

N1's review (2026-12-24) found no hole in memory safety or privileges, but
limits that did not limit: the pool counted the bytes asked for while the heap
gave a page for each frame, up to 3.7 times as much; sockets nobody reads
could leave all others without room for one datagram, and one user could own
every socket. Also: an error that arrived during a batch could be lost or told
about the wrong peer, forged messages about port 0 reached fresh sockets, a
refused `c2o.net=` stayed half done, and a fast bounce of the cable went
unnoticed. All fixed, each with a test that failed first.

A second pass over those fixes found that the honest prices had made the
largest datagram vanish at MTUs between 880 and 1410; that a bounce of the
cable switched the interface off for a moment, which other CPUs could see,
and as often as a device liked; and two promises no test held: reading gives
the shared room back, and in the boot tests each queue's own minimum.

## Tests
`llvm-nm` must be on the PATH or given as `LLVM_NM=`: without it the
freestanding check now fails.

`make -f mk/net.mk test-net`, also part of `make test-host`: see
[tests/host/net/README.md](../../tests/host/net/README.md).

Boot (`tests/boot/cases.d/net.sh`, 23 cases; `NET_HVF=1` adds three under
Apple's hypervisor): `/bin/nettest` over the loopback (calls, refusals,
batches, waiting and closing, two people), threads that send, wait and close
at random; QEMU's user network with an echo server on 127.0.0.1, over legacy,
modern and PCI transports, INTx and MSI-X, 1 and 4 CPUs, each capture read by
`tcpdump`; an MTU from the device, a device without the features, no device,
one that dies, the cable pulled, bounced and bounced 200 times in a second, a refused `c2o.net=`, a machine
with 10 MiB; a scripted peer (`tests/boot/net/peer.py`)
that sends 4,000 broken frames with good ones between them and checks every
frame we send; a flood; two C2Os with datagrams of 65,507 bytes. Every run
wants all buffers, sockets and pages back. No test talks to anything but
127.0.0.1.

**Mutation checks** of N1 (72, on a scratch copy): 67 caught. The five that
lived: a second bound on a frame's length (`vnet_conf_parse` already makes the
room at least that large), putting back an error that arrives in the middle of
a batch (a race no test hits on purpose), the wake after a send (the card's own
"sent" interrupt wakes the thread too), going on without sleeping after 64
frames (needs a burst that ends exactly there), and freeing what a dying
device still held (QEMU sends at once, so nothing is on the way).

**Mutation checks** of the review's fixes (54): 53 caught, 8 of them only after
better tests. The one that lives: `sock_recv_batch` telling the core `later`
for the messages behind the first. An error has to arrive between two
messages of one call for it to matter; the core's side of it is tested on
the host.

**Mutation checks** of the second pass (46: 42 on the host, 4 in boot tests):
44 caught, 8 of them only after better tests. The two that live differ only
for a fragment that fills a store to the byte: it then costs a page more.
