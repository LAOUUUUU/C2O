# tests/host/net/

Host tests for the network core ([kernel/net/core/](../../../kernel/net/core/README.md)),
built by [mk/net.mk](../../../mk/README.md) under ASan and UBSan (fatal).

`make -f mk/net.mk test-net` runs all of them, the freestanding check, and a
check that it fails when `llvm-nm` is missing: `llvm-nm` must be on the PATH
or given as `LLVM_NM=`.
No test touches a real network.

| File | What |
|---|---|
| [net_test.h](net_test.h) | A counting allocator, a stack that keeps what it sends, frame builders. |
| [test_net_basic.c](test_net_basic.c) | Packet buffers and checksums. |
| [test_net_arp.c](test_net_arp.c) | ARP frames byte for byte, every truncation, states and times, overwrite attempts, floods. |
| [test_net_ip.c](test_net_ip.c) | IPv4, ICMP and UDP frames byte for byte, truncations, options, strange sources, reverse path, rate limits. |
| [test_net_frag.c](test_net_frag.c) | Fragmentation, what waits for an address and is cut later, reassembly bounds, overlaps, timeouts, a model over random fragment streams. |
| [test_net_route.c](test_net_route.c) | Routes against a model, addresses, source selection, loopback, sockets, ICMP errors, ports, ping. |
| [test_net_review.c](test_net_review.c) | What an independent review found: stranger floods, claims and polls, reverse path with a default route, ICMP error origin and interface, identification (the SipHash vector), echo address, error limits, claim rounds with lost answers and unsent questions, a port scanner's view of the limits. |
| [test_net_kernel.c](test_net_kernel.c) | N1: what the kernel needs from the core: the pool's reserve, the room all queues share, each queue's own minimum, reading that gives room back, a cable's return in one step, buffers handed over, errors left for later, a setup that is all or nothing, deadlines, listings. |
| [test_net_heap.c](test_net_heap.c) | N1: the pool on the kernel's real heap and page allocator: the charge against the pages gone, floods, the largest datagram, everything waiting at once, the largest datagram both ways at every seventh MTU, for three pool sizes. |
| [test_netabi.c](test_netabi.c) | N1: errors, addresses, names, socket limits, the `c2o.net=` option, how often a cable's news is told. |
| [test_vnet.c](test_vnet.c) | N1: the driver's pure part: every MTU, odd configurations, a million received headers and lengths. |
| [netsim.c](netsim.c), [netsim.h](netsim.h) | Stacks over simulated links: seeded loss, duplication, reordering, delay, bit flips, bandwidth, MTU; pcap output. |
| [test_netsim.c](test_netsim.c) | UDP and ping under each impairment over 20 seeds each, repeatability, three hosts; writes a capture when given a path. |
| [fuzz_net.c](fuzz_net.c) | Mutated frames with repaired checksums into two interfaces with default routes, checking the promises after every frame. `fuzz_net [frames] [seed]`, 2 million by default. |
| [test_tcp_state.c](test_tcp_state.c) | TCP (N2a): every state and way between them, simultaneous open and close, resets, close, TIME-WAIT and what may follow it. |
| [test_tcp_proto.c](test_tcp_proto.c) | TCP's rules one by one: options, forged segments, PAWS, windows, SACK sent, delayed ACKs, Nagle, the timers against RFC 6298's formulas, closed windows, keepalive, floods and cookies, path MTU, ICMP, ECN, numbers and ports, buffers handed over. |
| [test_tcp_review.c](test_tcp_review.c) | What the review of N2a found, each as a test that failed first: a full list of pieces, waiting without a route, wake-ups, `OUT`, window steps, owners and their limits, closed connections, marks on fragments. |
| [test_tcp_loss.c](test_tcp_loss.c) | RACK-TLP and recovery step by step; transfers over netsim under every impairment, sequence numbers and timestamps that wrap, small windows, changing MTUs, no needless timeouts, fairness, ECN, loopback; speeds. Writes a capture when given a path. |
| [test_tcp_cc.c](test_tcp_cc.c) | CUBIC against a model in floating point, PRR against RFC 9937's examples, HyStart++. |
| [test_tcp_mem.c](test_tcp_mem.c) | TCP on the kernel's real heap: what connections cost, the budget, a greedy neighbour, every allocation failing. |
| [test_tcp_kernel.c](test_tcp_kernel.c) | N2b: what the kernel needs from TCP: the others' memory stays theirs, options read back, errors seen and left for later, a connection put back into the queue, the end of all that is closed. |
| [test_sock.c](test_sock.c), [sock_env.h](sock_env.h) | N2b: the kernel's own socket calls (`kernel/net/sock.c`, `stream.c`) on streams, with POSIX threads and a small kernel around them. `test_sock [ms at random]`. |
| [fuzz_tcp.c](fuzz_tcp.c) | Bent segments, programs, ICMP, time and failing memory at random. `fuzz_tcp [segments] [seed]`, 200,000 by default. |
| [tcp_rig.h](tcp_rig.h), [tcp_pair.h](tcp_pair.h), [tcp_check.h](tcp_check.h) | A scripted peer; two stacks with programs; what must hold inside after every step. |
| [bench_tcp.c](bench_tcp.c) | Speed on this machine: `make -f mk/net.mk bench-tcp`. |
| [check_pcap.py](check_pcap.py) | `tcpdump -vv` reads the capture: no bad checksum or malformed packet, and a damaged copy must be noticed. Skipped without tcpdump. |
