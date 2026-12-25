# 036: TCP in the network core (N2a)

**Date:** 2026-12-24 · **Status:** built and host-tested, reviewed once with
the findings fixed (below); in the kernel since [037](037-stream-sockets.md), which
removed the conditionals; follows the approved plan
([research/system-services/RESEARCH.md](../../research/system-services/RESEARCH.md),
section 1 and milestone N2)

How it works: [net.md](../modules/net.md), "TCP (N2a)".

## Why
N2 is too large for one review. N2a is the protocol as pure code with host
tests, N2b the kernel's stream sockets, calls, programs and boot tests on top
of the interface fixed here (`kernel/include/net_tcp.h`).

## Decision
- **Behind `C2O_NET_TCP`, which the kernel does not define.** The root
  Makefile leaves `kernel/net/core/tcp*.c` out, and the hooks in the other
  files are conditional. The objects of the network core in the image are
  what they were, but for `reass.o`: a mark (CE) on one fragment now reaches
  the assembled datagram (RFC 3168 5.3), for UDP as well. The image has the
  same size to within a page (`reass.o` is 120 bytes longer).
  N2b removes the conditionals.
- **Buffers are chunks of a page** (4,064 bytes, the most one page of the
  heap holds), not queues of frames. A received frame of 1,460 bytes costs
  the heap 4,162; packed, a full buffer costs 2 % more than its text, and a
  sender of one-byte segments cannot make us keep more. Text behind a gap is
  written where it belongs, so filling the gap moves nothing. The price is a
  copy on the way in and one for each transmission, in a design where the
  driver copies already. Zero-copy sending is N5's question.
- **Records of segments, not segments.** What is on its way is a ring of 12
  bytes each: end, time, half a timestamp, flags. A retransmission reads the
  text from the buffer again. Segments are never cut again: when the path
  shrinks, those already sent go whole and without DF (RFC 1191 6.5 allows
  that), and routers cut them.
- **Small blocks for the beginning and the end.** A handshake somebody else
  began, FIN-WAIT-2 without a program and TIME-WAIT take 96 bytes, not a full
  block.
- **TCP's memory is a part of the one pool, on top of what was there**
  (`net_config.tcp_limit`). Nothing that decision 034 promised to UDP, ARP
  and reassembly changes. Half is for full blocks, each with one chunk for
  each direction (and 16 records) set aside, so that every connection can
  always go on; 1/16 for small blocks; the rest is shared, and a buffer may
  take as much of it as is still free, as with UDP's queues.
- **Every block has an owner**, a number the caller gives (the kernel: the
  user). Accepted connections, handshakes, closed connections and TIME-WAITs
  are the listener's or the closed handle's owner's. Each owner may have 3/8
  of the full blocks, 3/8 of the small ones and half of TCP's bytes
  (`net_config`), so one alone cannot shut the others out. The byte limit
  counts each full block with its two minimums, so it holds without a second
  look. At a limit the owner's own make room: closed connections that have
  delivered all, then TIME-WAITs, then closed ones with text still to
  deliver, the oldest first. If all that would not be enough nothing ends and
  the call fails (`NET_EDQUOT`). Handshakes are strangers' work: they get at
  most half of the owner's small blocks and 3/8 of all handshakes there can
  be, end nothing, and go on as cookies. A finished one may take the place of
  a closed connection of the listener's owner, of nobody else's, or stays
  half open: else anybody who can connect to one user's server could reset
  what another user's still delivers. The table has 64 places, one for
  each owner that has something at the moment; a 65th is refused.
- **Closed connections end.** 2 minutes without progress, as before, and
  5 minutes in all (the default user timeout), then only as long as the peer
  acknowledges 60 KiB in each minute. At that pace the largest send buffer
  (1,008 KiB) is through in 17 minutes, so nothing lasts longer than about 22;
  a peer that takes a byte now and then held one for months before. When all
  blocks are taken and a program of this machine asks for one, a closed
  connection goes, whoever's (delivered ones first, then the oldest): its
  program is gone, the one that asks is there. Connections from outside do
  not have that power.
- **An offered window is not backed by reserved memory** beyond a
  connection's own chunk. Reserving it would let idle connections hold
  everything. When several busy ones want what was offered to all, text is
  dropped and comes again (`rx_no_memory`). What is next in line goes before
  pieces behind a gap; those are given up (RFC 2018 allows it, `renege`).
- **Microseconds** (`net_env.usec`) for round trips: RFC 8985 wants a clock
  finer than a quarter of the shortest one. Timers stay in the core's ms and
  in `net_tick`. All connections are looked at when the earliest timer is due.
- **SYN floods:** a listener keeps at most twice its backlog of half-open
  handshakes (256 in all with 4 MiB). Beyond that it answers with SYN cookies
  (RFC 4987 3.6): nothing is kept, and with timestamps no option is lost. The
  hash has 24 bits and a cookie lives 64 to 128 s; cookies are believed only
  within 128 s after one was sent. So during a flood a blind ACK makes a
  connection once in about 16 million tries. When the queue of finished
  handshakes is full, SYNs get no answer.
- **Challenge ACKs are counted per connection** (10 in 5 s). RFC 5961 leaves
  it open; one count for all could be read by a stranger with a connection of
  his own. RSTs for unknown connections are not limited: one small frame for
  each that came in.
- **Timestamps are taken over only after sequence and ACK number fit**, later
  than RFC 7323 5.3 has it, so that a blind guess cannot push PAWS ahead.
- **ISN:** RFC 9293's clock of 4 us plus SipHash-2-4 of the four numbers under
  a key made at start; timestamp offsets the same way. A connection that
  follows one in TIME-WAIT starts above its numbers. Ports: RFC 6056
  algorithm 4.
- **A FIN has a record of its own** even when it travels with text, because
  SACK can speak about the text only.
- **ECN is in** (RFC 3168): given to every peer that asks, asked for only with
  `NET_TCP_ECN`. **Path MTU discovery is in** per connection: PAWS demands it
  (RFC 7323 5.7).

## Where the plan was outdated, or silent
- **PRR: RFC 9937 (December 2025) replaced RFC 6937.** Built from the new one
  (SafeACK decides between its two bounds).
- **ISNs: RFC 9293 absorbed RFC 6528** (3.4.1); the expression is the same.
- **Path MTU probing for TCP is RFC 4821, not RFC 8899** (that one is for
  datagram transports). Built: classical discovery (RFC 1191) with the checks
  of RFC 5927 7.2, and RFC 4821's answer to a black hole. Not built: probing
  upwards, a cache for each destination (N2c).
- **ECN: RFC 9768 (April 2026) adds more accurate feedback** and updates RFC
  3168. Not built (N2c, if wanted).
- **HyStart++ (RFC 9406)** is what RFC 9438 4.10 recommends for the first slow
  start; the plan does not name it. Built.
- **Initial window 10 segments** (RFC 6928, at most 14,600 bytes). That RFC is
  Experimental; the standard (RFC 5681) allows 3 segments of 1,460 bytes. We
  keep 10: a page or a TLS handshake then takes one or two round trips less,
  and the Standards Track itself has moved there with QUIC (RFC 9002 7.2 sets
  10 as well). HyStart++, SACK and a first loss answered by RACK limit the
  harm on a narrow path. After a SYN that had to be sent again it is one
  segment. `NET_TCP_IW` changes it.
- **Smallest RTO 1 s** as RFC 6298 says, though many use less: tail loss
  probes do the fast work.
- **TIME-WAIT 60 s**, an MSL of 30 s; RFC 9293 defines 2 minutes.

## Not as the RFCs say
- **Urgent data** (RFC 9293 MUST-30 to 33) is not supported: received, it is
  ordinary text in its place; never sent. RFC 9293 itself advises against new
  uses. For N2b to decide.
- Text and FIN on a SYN are ignored and come again. SACK blocks travel on
  segments without text only: with something to report, one follows.
- A full table of TIME-WAITs cuts the oldest short (MUST-13).
- FIN-WAIT-2 without a program ends after 60 s, and a connection no program
  holds as said above.
- A window smaller than a segment is used when it is 2 KiB, also when it was
  once much larger (3.8.6.2.1 asks for half of the largest): on the loopback a
  segment is four times the chunk a connection is sure to have.
- A DSACK also counts as "reordering seen" (RFC 8985 leaves that open); else
  three SACKs would cost a needless retransmission again and again.
- The answer to a spurious timeout or fast retransmit (F-RTO, Eifel, RFC 9438
  4.9: all optional) is not built: the window stays reduced.

## Clean-room sources
Read in full or in the sections used, from rfc-editor.org, 2026-12-24: RFC
9293, 7323, 6298, 2018, 2883, 8985, 9438, 9406, 9937, 5681, 5961, 3168, 1191,
4821 (7.7), 5927 (7.2), 4987 (3, A), 6056 (3.3.4), 6191 (2), 6675 (5.1), 6928
and the heads of 6528, 6937 and 9768. Not read again: RFC 6582 and 1122.
No TCP implementation's source was read. For the review's fixes: RFC 3168 5.3.

## What the review found
An independent review (2026-12-24) found a heap overflow: the list of pieces
behind gaps was checked against its limit with the length of the segment, but
only a part of it may find a place when memory is short, and that part can
touch no other piece; then a 62nd was written behind the 61st. The fuzzer
could not see it: its segments were 1,448 bytes at most. Now they go up to
64 KiB, whole or in fragments, and memory is short for a while now and then;
it finds the old code's fault within a million segments.

Also: a connection without a route and with nothing on its way was never given
up; shutdown, the abort of a listener and a larger send buffer did not wake
those who wait; `OUT` was set when there was no record or no chunk left; the
window opened in steps of a segment, which on large MTUs is more than a
connection is sure to have, so it stayed shut; an outage was taken for a black
hole for good (now it tries again after 10 minutes); a FIN behind old text was
ignored in a small block. Each has a test that failed first
(`tests/host/net/test_tcp_review.c`). The programs in the tests looked every
millisecond, so a missing wake-up could not show; now they act only when told.

A second review of the fixes found no fault in memory or accounts, but that
a stranger's handshake could end another owner's closed connection when all
blocks were taken, that a wait on a handle that never connected would sleep
for ever, that closed connections could end for a block that then did not
fit, and that the fuzzer never completed a cookie or filled an owner's small
blocks. Fixed the same way.

## Result
Host tests under ASan and UBSan in about 15 s, a million fuzzed segments in
about 15 s more, a TCP capture read by `tcpdump`. 641 mutants picked at random
from all possible ones of about 2,600: 504 caught at first, 592 after more
tests (3 of them by removing a needless statement). The 49 that live were looked at one by one: boundaries that cannot be
told apart, statements another one repeats, counters. Writing the tests found
faults that were not mutants, among them: a FIN that travelled with text hid
its loss from SACK; a page directory could eat a connection's own minimum;
records could be missing when others had all shared memory; CUBIC stood still
on the plateau of a large window because it threw away fractions of a byte;
ICMP errors reached TCP a second time without the check of their number.

Of the code changed after the review 254 mutants: 212 caught at first, 229
after more tests; the 25 that live are boundaries that cannot be told apart
and statements another one repeats.

For ACK 19 of the first example in RFC 9937 (section 8) the figure shows a
window of 11; its pseudocode gives 10. We follow the pseudocode.
