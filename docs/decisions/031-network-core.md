# 031: the network core as pure code (N0)

**Date:** 2026-12-23 · **Status:** built; follows the approved plan
([research/system-services/RESEARCH.md](../../research/system-services/RESEARCH.md),
milestone N0)

## Why
The stack lives in the kernel (plan 1.1), but hostile input is easiest to
test on the host, where two stacks can talk over a simulated link and run
under ASan and UBSan.

## Decision
- **`kernel/net/core/`, one header `kernel/include/net.h`.** The plan says
  `net/core/*.c`; it sits under `kernel/` like the other pure kernel code.
  Not linked into the image until N1 (decision 034).
- **Everything from outside.** Memory, lock, random bytes, time and frame
  output are the caller's. No globals.
- **One lock per stack** for now. The plan's per-socket locks and per-CPU
  queues are N5's work.
- **Received datagrams wait in the socket**, in a bounded queue, and the
  caller reads them: no delivery callbacks whose lifetime could outlast a
  socket.
- **ARP:** only our own sending makes an entry; a request is answered and
  forgotten. A claim of another address starts rounds that ask the holder and
  everybody; the holder is replaced only after silence in all of them, and
  any sign of it ends the attempt. An on-link attacker can still win the race
  for the first answer or silence the true owner. A replaced router costs
  about 3 s if it announces itself and about 33 s if not. Entries and waiting
  datagrams made by replies to strangers are marked and have their own small
  share.
- **Strong host model and strict reverse-path check** by default: the best
  route to the source over all interfaces must be matched on the receiving
  one with as long a prefix.
- **IPv4 identification:** a SipHash-2-4 offset per source, destination and
  protocol plus one of 64 shared counters (RFC 7739 5.3).
- **ICMP errors** limited per keyed-hash slot of the destination (no
  eviction to observe; addresses in one slot share it) and over all, both
  with a random cost.
- **Ports** by RFC 6056 algorithm 1 over 1024-65535.
- **DF is not set** until there is a PMTU cache (N2).
- **At most one UDP socket can match a datagram**: bind, connect and the
  interface option refuse two that could, so there is no preference order.

## Where the plan left it open
- File names, the interface, every limit and time, the strong host model,
  the reverse-path default, the behaviour while unconfigured (the plan only
  asks that N1 can send and receive there): chosen here, see
  [docs/modules/net.md](../modules/net.md).
- The plan's ARP line names timeouts and gratuitous ARP on address change;
  states and overwrite protection are ours.

## Sources
RFC 768, 791, 792, 826, 1071, 1122, 1624, 1812, 5227, 5722, 5927, 6056,
6633, 6864, 7739, 8200; IEEE 802.3 framing; the pcap file header as written
and then checked by `tcpdump`; Aumasson and Bernstein, "SipHash: a fast
short-input PRF" (the authors' PDF). No network stack's source was read.
RFC 7739 section 5.3 and the SipHash paper were fetched and read; the other
RFCs were not fetched again: the code follows the author's knowledge of
them, checked by the tests and `tcpdump`.

## What the review found
The first version claimed more than it did about ARP protection, the reverse
path, errors and identification. The list and the fixes are in
[docs/modules/net.md](../modules/net.md), "What the review found"; a second
pass added rounds to the claim rule and the hashed error slots. The
freestanding check needs `llvm-nm` on the PATH or in `LLVM_NM`.

## Result
Host tests, a simulator, a fuzzer (2 million mutated frames per run, with
the promises checked), a `tcpdump` check and 123 mutants, of which 5 survive
as equivalent (a second guard or an unreachable limit covers each).
