# kernel/net/core/

The network core (N0, decision
[031](../../../docs/decisions/031-network-core.md)): pure, freestanding
C11. The interface is [kernel/include/net.h](../../include/net.h). Our own
code.

| File | What |
|---|---|
| [pbuf.c](pbuf.c) | Packet buffers: headroom, shared stores, a pool with a byte limit. |
| [cksum.c](cksum.c) | Internet checksum (RFC 1071) and update (RFC 1624). |
| [stack.c](stack.c) | Interfaces, addresses, frame input, time, loopback, counters. |
| [ether.c](ether.c) | Ethernet II output and padding. |
| [arp.c](arp.c) | ARP: states, times, bounds, overwrite protection. |
| [route.c](route.c) | Longest prefix, then lowest metric. |
| [ipv4.c](ipv4.c) | Input checks, source selection, output, fragmentation. |
| [reass.c](reass.c) | Reassembly within bounds; overlaps refused. |
| [icmp.c](icmp.c) | Echo and errors, rate limited. |
| [udp.c](udp.c) | UDP, ICMP echo sockets, ports, ICMP errors to sockets. |
| [siphash.c](siphash.c) | SipHash-2-4. |
| [tcp.c](tcp.c), [tcp_in.c](tcp_in.c), [tcp_out.c](tcp_out.c), [tcp_rec.c](tcp_rec.c), [tcp_cc.c](tcp_cc.c), [tcp_buf.c](tcp_buf.c), [tcp_int.h](tcp_int.h) | TCP (N2a, decision [036](../../../docs/decisions/036-tcp-core.md)), interface [net_tcp.h](../../include/net_tcp.h). Host tests only: the kernel is built without `C2O_NET_TCP`. |
| [internal.h](internal.h) | Shared by these files only. |
