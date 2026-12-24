# The network core (N0)

Packet buffers, Ethernet II, ARP, IPv4, ICMP, UDP, routes, interfaces and
the loopback, as pure code tested on the host. Plan:
[research/system-services/RESEARCH.md](../../research/system-services/RESEARCH.md)
section 1 and milestone N0; decision
[031](../decisions/031-network-core.md).

**It is not in the kernel image.** `kernel/net/` is outside the root
Makefile's source lists. `mk/net.mk` compiles it with the kernel's flags
only to check that it is freestanding. N1 wraps it: a driver, the lock,
the allocator, the random source, a timer and sockets as file descriptors.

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
  `random`. There are no globals.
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
| `pb_alloc/clone/copy/free/free_chain`, `pb_push/put/pull/trim` | buffers: push and put are refused while the store is shared |
| `ck_add/finish/of`, `ck_update16/32`, `ck_pseudo4` | checksums |
| `net_new/free/pool`, `net_if_add/set_up/set_mtu`, `net_addr_add/del` | setup |
| `net_route_add/del/lookup` | routes |
| `net_input`, `net_tick` | frames and time |
| `net_sock_open/close/notify/set/bind/connect/send/recv/error/name` | UDP and ping |
| `net_arp_state`, `net_stats_get`, `net_usage_get` | looking inside |

Errors are `NET_E*`. N1 maps them to system call codes; several (address in
use, network or host unreachable, connection refused) need new numbers.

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
  ours. Their waiting datagrams get 32 KiB, and ours push them out. The core
  cannot know that an application's UDP answer goes to a stranger: a service
  that answers spoofed sources makes entries that count as ours. When the
  table is full of ours, questions never answered go first, before stale and
  probed entries: a burst to more new hosts than there is room for then loses
  waiting datagrams rather than a neighbour that once answered.
- **Waiting datagrams.** While an address is being resolved, 3 datagrams
  wait per entry; older ones are dropped. A burst to a new neighbour loses
  most of itself, ping replies to it included. TCP will retransmit; UDP
  senders see loss.
- **Reassembly.** Any overlap ends the whole datagram. An exact copy of a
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
- **Privileged ports** are not a matter for the core: N1's glue decides.

## Limits
All are `#define`s in `net.h`.

| Limit | Value | Why |
|---|---|---|
| Pool (all buffers of a stack) | 4 MiB, configurable | the plan's "receive pool 1-2 MiB" plus socket queues |
| Largest buffer | 68 KiB | a 65535-byte datagram with headers |
| Interfaces, addresses each, routes | 8, 8, 64 | a host, not a router; tables are searched whole |
| ARP entries, of them for strangers | 128, 64 | a flood cannot take the other half |
| ARP waiting | 3 datagrams and 96 KiB per entry, 256 KiB in all, 32 KiB of it strangers' | holds one largest datagram |
| ARP times | retry 1 s, 3 tries, claim rounds 3 of 1 s (one attempt per 2 s), reachable 30 s, stale 10 min | RFC 1122 2.3.2.1 |
| Reassembly | 16 datagrams, 4 per source, 128 fragments, 256 KiB, 30 s | bounded memory and work; the time is not extended. RFC 1122 recommends 60 to 120 s; 30 s frees memory sooner |
| Sockets | 256 | bounds port search and demultiplexing |
| Socket queue | 64 datagrams and 192 KiB of buffers | three largest datagrams |
| ICMP errors per slot | 20 tokens/s burst 20, 128 slots: 7 to 20 errors | RFC 1812 4.3.2.8; no eviction |
| ICMP errors over all | 100 tokens/s burst 100, 1 to 3 per error: 33 to 100 errors | the count cannot be read exactly |
| Echo replies | 100/s burst 100 | |
| Loopback queue, work per call | 64, 256 | for TCP; nothing in N0 reaches them |

A flood to many sockets at once can fill the pool, and then drivers get no
receive buffers until the queues are read. N1 should size the pool and the
socket cap together.

## Work and memory per frame
Each frame costs a fixed number of table scans (at most 128 ARP entries,
64 routes, 16 reassembly places, 256 sockets, and
the waiting queues when the shared room is full). Reassembly walks at most
128 fragments.

One received frame causes at most **one reply datagram** (an ARP reply, an
echo reply or an ICMP error), two ARP questions (one claim round: the holder
and everybody), and
the release of at most 3 waiting datagrams. In frames: a datagram with n
bytes after its IP header leaves in n divided by (MTU - 20, rounded down to
a multiple of 8), rounded up: at most 45 for the largest at MTU 1500, 1365
at MTU 68.

`struct net_stack` is 15.8 KB, a socket 104 bytes. The kernel build of the
core is 30.2 KB of code with no data or bss.

## Ready for TCP and IPv6
- TCP: another case in `ip4_input`, `ip4_path` for the source address,
  `ck_pseudo4`, `ip4_send`, and `sock_fail`'s protocol switch for ICMP
  errors. Ports need RFC 6056 algorithm 3 or 4 there.
- IPv6: `struct net_addr` carries a family; the socket calls take it.
  Ethernet demultiplexing gets one more type. Routes, ARP and reassembly
  are IPv4 only and get siblings.

## Not built
Per-destination PMTU cache (the plan lists it under IPv4: N2, with DF and
validation against TCP sequence numbers; the "fragmentation needed" MTU is
already reported to the socket), IGMP and multicast sending, interface
removal, socket reuse options, batched send and receive, readiness beyond
the `ready` callback.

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

## Tests
`llvm-nm` must be on the PATH or given as `LLVM_NM=`: without it the
freestanding check now fails.

`make -f mk/net.mk test-net`, also part of `make test-host`: see
[tests/host/net/README.md](../../tests/host/net/README.md). Host only; there
are no boot cases until N1.
