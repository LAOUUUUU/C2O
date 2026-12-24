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
| [test_net_frag.c](test_net_frag.c) | Fragmentation, reassembly bounds, overlaps, timeouts, a model over random fragment streams. |
| [test_net_route.c](test_net_route.c) | Routes against a model, addresses, source selection, loopback, sockets, ICMP errors, ports, ping. |
| [test_net_review.c](test_net_review.c) | What an independent review found: stranger floods, claims and polls, reverse path with a default route, ICMP error origin and interface, identification (the SipHash vector), echo address, error limits, claim rounds with lost answers and unsent questions, a port scanner's view of the limits. |
| [netsim.c](netsim.c), [netsim.h](netsim.h) | Stacks over simulated links: seeded loss, duplication, reordering, delay, bit flips, bandwidth, MTU; pcap output. |
| [test_netsim.c](test_netsim.c) | UDP and ping under each impairment over 20 seeds each, repeatability, three hosts; writes a capture when given a path. |
| [fuzz_net.c](fuzz_net.c) | Mutated frames with repaired checksums into two interfaces with default routes, checking the promises after every frame. `fuzz_net [frames] [seed]`, 2 million by default. |
| [check_pcap.py](check_pcap.py) | `tcpdump -vv` reads the capture: no bad checksum or malformed packet, and a damaged copy must be noticed. Skipped without tcpdump. |
