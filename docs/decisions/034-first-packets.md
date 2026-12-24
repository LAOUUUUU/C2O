# 034: First packets: virtio-net, the stack in the kernel, sockets (N1)

**Date:** 2026-12-23 · **Status:** built; reviewed twice 2026-12-24 (Opus),
findings fixed; follows the
approved plan ([research/system-services/RESEARCH.md](../../research/system-services/RESEARCH.md),
section 1 and milestone N1)

How it works: [net.md](../modules/net.md).

## Why
N0 made the network core as pure code. N1 gives it a card, a lock, memory
and time, and gives programs sockets.

## Decision
### Driver
- **virtio-net on the shared virtio core**, over MMIO (legacy and modern) and
  PCI. Features taken: MAC, STATUS, MTU. **No offloads**: the stack sums
  everything itself, so nothing the device says needs to be believed. They
  come with N5, when there is something to measure.
- **Receive buffers belong to the driver and never leave it.** Each frame is
  copied once into a buffer of the stack's, exactly as long as the frame.
  This differs from the plan's words ("receive buffers from the core's
  pool"). It buys: a full pool can't dry up the ring; a 60-byte frame costs
  about 200 bytes in a queue, not 2 KiB; the device can't change a frame
  after we looked at it. It costs one copy of at most 1514 bytes.
- **The header sits in a descriptor of its own** in both directions, which
  every device accepts whatever framing it expects.
- `num_buffers` may be 0: the specification demands 1, QEMU 11.1.3 leaves 0.
  More than 1 is refused.
- A device that breaks the ring's rules is given up for good.

### Budgets
- **One pool of 4 MiB** (1/8 of RAM on machines under 32 MiB, at least 1 MiB).
- **The limit counts what buffers cost, not what was asked for.** The host
  tells the core (`net_env.size`); the kernel's answer is `kmalloc_share`, an
  object's share of its page. A full Ethernet frame needs 1,530 bytes, the
  heap's 2048 class puts one object in a page, so it costs 4 KiB. The first
  version charged the 1,530: 224 unread sockets with 1000-byte datagrams
  were charged 2,038 KiB and took 7,616. Now 1,910 and 1,912. The heap was not
  changed: a class that puts two frames in a page would halve the price, and
  can come when something needs it. `kmalloc_footprint` keeps its meaning for
  ramfs. Still not counted: pages that hold few objects because their
  neighbours were freed.
- **The sizes that hold several frames grew with the honest price**: one
  queue 192 to 400 KiB (three of the largest datagrams, which cost 128 KiB
  each, or 64 full frames), reassembly 256 to 512 KiB, waiting for ARP 96 to
  192 KiB per address and 256 to 512 KiB in all (strangers 32 to 64). The
  pool stayed at 4 MiB, now real. On a small machine 1/16 of RAM could no
  longer hold the largest datagram on its way through, hence 1/8 and 1 MiB;
  that is still less than the 640 KiB of a 10 MiB machine could really take
  before (2.3 MiB). The limit is not set aside, but the memory is there: since
  the initfs pages are given back (2026-12-24) a 10 MiB machine has 3.2 MiB
  free after boot, 2.9 MiB with a network card (measured with 1 CPU; 2.8 with
  4), against a pool of 1.25 MiB. Before, it had 930 KiB, and memory would
  have ended first.
- **A datagram waits for its address whole** and is cut into fragments when it
  leaves. What a fragment costs jumps with its size (one of 1,100 bytes takes a
  page, as one of 3,000 does), so the largest datagram's cost 183 KiB at MTU
  1500 and up to 306 KiB at others from 576 up, and had no room to wait there. Whole it is 129 KiB
  at any MTU, and it meets the MTU of the moment it goes. The price: if there
  is no memory for the pieces then, the send has long said yes; the socket
  gets an error instead (`ENOMEM`).
- **Fragments that arrive are packed**, copied into stores of a page that those
  of one datagram share. Kept as they came, 48 of 1,400 bytes cost 195 KiB, 3
  more than a pool of 1 MiB gives them. Packed, the largest datagram takes at
  most 134 KiB at any MTU. One buffer of the datagram's size would be simpler,
  but its size is not known before the last fragment, and one tiny fragment
  far back could then claim 128 KiB. The price is a second copy of each
  fragment, at most 4 KiB.
- **How the pool is divided** (worst cases, tested to add up):

  | Part | Of the pool | With 4 MiB |
  |---|---|---|
  | Socket queues | 1/2 | 2 MiB |
  | of it, each socket's own minimum | at most 5/16 | 256 x 4,162 bytes |
  | of it, shared | the rest | 1,007 KiB |
  | Fragments being put together | at most 3/16 | 512 KiB |
  | Datagrams waiting for ARP | at most 3/16 | 512 KiB |
  | Frames on their way in and out | at least 1/8 | 1 MiB |

- **Every queue has a minimum of its own**: 4,162 bytes, the price of one
  datagram that fills an Ethernet frame. An empty queue takes one however
  full the others are. The minimums of all sockets there can be are set aside
  for good, so nothing is promised twice; a small pool means fewer sockets
  instead (98 with 10 MiB). Before, 224 unread sockets left other people's
  sockets nothing at all.
- **The rest is shared with a dynamic threshold**: a queue may take as much of
  it as is still free, so one socket nobody reads leaves half of it to the
  others, n of them 1/(n+1).
- **What programs send leaves 1/8 of the pool free**, so arriving frames and
  ARP find memory.
- **256 sockets**, counted for who made them: 64 per process, 96 per user
  (`C2O_SOCK_USER`), 224 for everybody without `NET_ADMIN`; the last 32 are
  for its holders, who have only the limit of 256. Two people who take all
  they can leave 32 to the rest. With the limit per process alone, one person
  with four processes had them all. Three people together still can.

### Kernel
- **A cable's return is one call into the core** (`net_if_renew`). The first
  version switched the interface off and on, and between the two another CPU
  got `EADDRNOTAVAIL` or `ENETUNREACH`. The lock that kept this from undoing an
  administrator's "down" is gone with it: the call never switches anything.
  How often it is done, and told on the console, is limited (four at once,
  then one a second): a device may change its configuration without end. The
  last change is always acted on, up to a second late.
- **The stack's lock is a sleeping lock** (`kmutex`), not a ranked spinlock:
  under it up to 64 KiB are summed, copied and cut into 45 frames, and the
  tables are searched whole. With interrupts off that would be milliseconds.
  No new spinlock rank was needed. Order: `sockets` (the list of descriptors);
  then `net`; then a driver's transmit lock. Under them only the heap (35), a device (45), the scheduler
  (50) and the random generator (65). Never with the VFS lock held.
- **One kernel thread** takes frames, runs the stack's timers and gives back
  sent buffers. Interrupts only wake it. It is an urgent thread, which its
  class limits to half of a CPU while ordinary threads wait.
- **Interfaces start switched off and without addresses.** `c2o.net=` sets
  net0 up for tests: all of it or, when any part is refused, nothing.
- **Any change the device announces while the link is up counts as the cable
  having been out**: a bounce may be over before the thread looks.

### System calls (78-85)
`socket`, `bind`, `connect`, `send_batch`, `recv_batch`, `sock_name`,
`sock_opt`, `net_config`. Errors -35 to -47.
- **Sending and receiving exist only as batches**; one datagram is a batch of
  one. `read` and `write` work too, one datagram each.
- **An error behind the first message of a batch stays in the socket** for the
  next call. The core is told that the caller has results already and leaves
  it alone, under one lock; taking it out and putting it back could lose it or
  hand it to a socket that had been connected to somebody else meanwhile.
- **Addresses** are 32 bytes with a family, a scope, 16 address bytes and a
  flow label, passed with their length: IPv6 fits, local sockets can bring
  their own size.
- **Closing the last descriptor ends the calls blocked on it** (`EBADF`). Other
  descriptors keep G5's rule (the read stays). The VFS tells a node how many
  references are left; when only blocked calls hold some, nobody can ever
  reach the socket again.
- **No `shutdown`**: UDP has nothing to shut. It comes with TCP.
- **One configuration call** with operations. Looking (interfaces, addresses,
  routes) is for everyone, since `getifaddrs` needs it; changing and the
  counters need `NET_ADMIN`; the hardware address is shown only to its
  holders, because it names the machine.
- **ICMP echo sockets need no privilege.** The core limits the answers and
  errors we send, not the questions a program asks (it could as well send
  UDP).

## Changes to the reviewed N0 core
Listed in [net.md](../modules/net.md), "What N1 changed in the core".

## Sources
OASIS VIRTIO 1.3 CSD01, sections 2.7.4, 3.1 and 5.1, read 2026-12-23
(through a reader that summarises: the numbers used are in
`kernel/include/virtio_net.h` with their section). QEMU's behaviour, observed.
macOS's public `sys/errno.h` for the Mac pack's error numbers. No driver's or
stack's source was read.
