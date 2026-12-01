# External research: socket APIs for C2O and the personalities

Gathered 2026-12-01 by a research agent.

Clean-room rule followed: no Wine, ReactOS, Darling, Linux, or BSD source was read. Sources are Microsoft Learn, Apple developer pages, Linux man-pages (man7.org), and third-party listings only where noted. Anything not confirmed from those sources is marked **unconfirmed**.

## 1. Windows: Winsock, AFD, IOCP, RIO, poll, notifications, TLS

- Winsock 2 is the documented API; it follows WOSA, with a service provider interface (SPI) under the exported functions and the BSD sockets paradigm. Source: https://learn.microsoft.com/en-us/windows/win32/winsock/windows-sockets-start-page-2
- AFD is documented only at the role level: an "ancillary function driver" that supports Winsock. Source: https://learn.microsoft.com/en-us/previous-versions/windows/embedded/aa940505(v=winembedded.5)
- Each Winsock socket handle is a file on `\Device\Afd`, reached through NtCreateFile and NtDeviceIoControlFile IOCTLs. The IOCTL set itself is **undocumented**; the device path and IOCTL use are community reverse-engineering findings, not an official spec. Sources: https://forge.fsky.io/brunodev85/wine/wiki/AFD (community wiki), https://lenholgate.com/blog/device-afd/ (blog: "sparsely documented"), https://diversenok.github.io/2025/05/15/AFD-sockets.html (blog).
- Practical consequence for C2O: a Windows program's ws2_32 calls can be served by our own ntdll/ws2_32 personality above a native socket syscall layer. Do not model AFD IOCTLs as an ABI to clone; they are undocumented and change.
- I/O completion ports (IOCP): an efficient thread model for overlapped I/O. Handles include TCP sockets. FIFO queue of completion packets, LIFO wake-up of waiting threads, a concurrency value set at CreateIoCompletionPort, and PostQueuedCompletionStatus for user packets. Source: https://learn.microsoft.com/en-us/windows/win32/fileio/i-o-completion-ports
- Overlapped socket functions that complete via IOCP: WSASend, WSARecv, WSASendTo, WSARecvFrom, WSASendMsg, WSARecvMsg, AcceptEx, plus DeviceIoControl. Source: same page as above.
- The IOCP docs recommend the thread pool API (CreateThreadpoolIo) for new code that does not need manual thread control. Source: same page as above.
- WSAPoll: documented; defined from Windows Vista, Windows 8.1 minimum in the header table. Flags POLLRDNORM, POLLWRNORM, POLLRDBAND, POLLERR, POLLHUP, POLLNVAL; POLLPRI is not supported by Microsoft's provider. Since Windows 10 version 2004, a failed TCP connect reports POLLHUP|POLLERR|POLLWRNORM. Source: https://learn.microsoft.com/en-us/windows/win32/api/winsock2/nf-winsock2-wsapoll
- ProcessSocketNotifications: documented; minimum **Windows 10 Build 20348**, not 21H1 as the brief guessed. It binds a socket to an IOCP and delivers readiness events (IN, OUT, ERR, HANGUP, REMOVE) as OVERLAPPED_ENTRY values. Only Microsoft Winsock-provider sockets are supported; a socket can be registered to one port only. Sources: https://learn.microsoft.com/en-us/windows/win32/api/winsock2/nf-winsock2-processsocketnotifications and https://learn.microsoft.com/en-us/windows/win32/winsock/winsock-socket-state-notifications
- The socket state notifications page calls them a scalable alternative to WSAPoll and select, and states that one-shot level-triggered is recommended for multi-threaded servers. Source: https://learn.microsoft.com/en-us/windows/win32/winsock/winsock-socket-state-notifications
- Registered I/O (RIO): the RIO functions page was not fetched (404 on the URL tried). **unconfirmed** in detail; the name and existence of RIOReceive/RIOSend family are public knowledge but not verified here. Treat RIO as a later optional path.
- select: documented in the Winsock reference; not fetched in this run. Behaviour is the BSD model; treat as documented but not re-verified here.
- Winsock IOCTLs: WSAIoctl controls socket mode; overlapped form may return WSA_IO_PENDING; control codes split into Unix-compatible (FIONBIO, FIONREAD) and Winsock-specific ranges. Source: https://learn.microsoft.com/en-us/windows/win32/api/winsock2/nf-winsock2-wsaioctl
- ioctlsocket FIONBIO, WSAStartup, WSASend/WSARecv, socket, connect, getaddrinfo, setsockopt: documented in the Winsock reference. setsockopt documents SOL_SOCKET options SO_REUSEADDR, SO_EXCLUSIVEADDRUSE, SO_KEEPALIVE, SO_RCVBUF, SO_SNDBUF, SO_RCVTIMEO, SO_SNDTIMEO, SO_LINGER, SO_OOBINLINE, SO_CONDITIONAL_ACCEPT, plus TCP_NODELAY under IPPROTO_TCP. Source: https://learn.microsoft.com/en-us/windows/win32/api/winsock/nf-winsock-setsockopt
- **SO_REUSEPORT** is not in that Windows setsockopt table; Windows uses SO_EXCLUSIVEADDRUSE instead. Note for the personality: a Linux-style SO_REUSEPORT needs a translation rule, not a passthrough.
- AF_UNIX on Windows: arrived in an Insider build in December 2017 (the post cites conflicting build numbers, 17063 and 17061). Only SOCK_STREAM; no SOCK_DGRAM, no SOCK_SEQPACKET, no ancillary data (fd/credential passing), no autobind of abstract addresses, socketpair not in Winsock 2.0. Source: https://devblogs.microsoft.com/commandline/af_unix-comes-to-windows/ . The brief said "since 1803"; the blog post does not state that version, so **unconfirmed** for 1803.
- Schannel via SSPI: the client side is InitializeSecurityContext (Schannel) in Secur32.dll (Sspi.h). It is a loop of calls; the first call needs OUTBOUND credentials from AcquireCredentialsHandle; returns SEC_I_CONTINUE_NEEDED, SEC_E_OK, SEC_I_INCOMPLETE_CREDENTIALS, and others. Context handles are not thread-safe across concurrent calls. Requirement table lists Windows 8.1 minimum for desktop apps. Source: https://learn.microsoft.com/en-us/windows/win32/secauthn/initializesecuritycontext--schannel
- WinHTTP: WinHttpOpen is a session handle. WINHTTP_FLAG_SECURE_DEFAULTS requires TLS 1.2 or newer, disables TLS fallback, and forces async. WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY is Windows 8.1+. Source: https://learn.microsoft.com/en-us/windows/win32/api/winhttp/nf-winhttp-winhttpopen
- WinINet and the exact relation to WinHTTP: **unconfirmed** in this run (not fetched).

Minimum for curl-like programs (Windows): socket, connect, getaddrinfo, WSAStartup/WSACleanup, send/recv (or WSASend/WSARecv), closesocket, ioctlsocket FIONBIO, setsockopt for TCP_NODELAY and keepalive, WSAGetLastError, select or WSAPoll. Browser-like programs add IOCP or ProcessSocketNotifications, AcceptEx/ConnectEx via WSAIoctl extension lookup (**unconfirmed** detail), WinHTTP or Schannel for TLS, and AF_UNIX rarely.

## 2. macOS / Darwin

- BSD socket syscall numbers (xnu). Only partly confirmed:
  - socket 97, connect 98, sendto 133: **search-snippet only** (a Go project's darwin syscall table shows SYS_SOCKET=97, SYS_CONNECT=98, SYS_SENDTO=133). Source: https://go.googlesource.com/go/+/fb175cf/src/pkg/syscall/zsysnum_darwin_386.go (listed, not fetched in full). Numbers change across xnu releases, so pin the release before use.
  - bind 104, listen 106, accept 30, setsockopt 105, getsockopt 118, shutdown 134, socketpair 135, sendmsg 28, recvmsg 27, recvfrom 29, getpeername 31, getsockname 32: **unconfirmed**. Not verified from an allowed source in this run. The brief's list is the working hypothesis only.
- kqueue / kevent numbers 362 and 369: **unconfirmed**. Mentioned in a search result but the number was not shown.
- Apple's socket(2) reference (archived iPhoneOS man page) lists SOCK_STREAM, SOCK_DGRAM, SOCK_RAW (superuser), SOCK_SEQPACKET (PF_NS only in that page), SOCK_RDM (planned). It raises SIGPIPE on send to a broken stream. Source: https://developer.apple.com/library/archive/documentation/System/Conceptual/ManPages_iPhoneOS/man2/socket.2.html
- SO_NOSIGPIPE: **not in that man page**. Its existence and per-socket semantics are public knowledge but **unconfirmed** from an allowed source in this run; check the current socket(7)/setsockopt Apple documentation before implementing.
- connectx: **unconfirmed** (not researched in this run).
- Network.framework (NWConnection, NWListener, NWPathMonitor, TLS and QUIC options): the Apple reference page returned no body on fetch. The names are public knowledge; treat as **unconfirmed** for exact API surface. Source tried: https://developer.apple.com/documentation/network
- SecureTransport deprecation and the Network.framework TLS backend (BoringSSL): **unconfirmed** in this run.
- getaddrinfo on macOS: Apple's DNS-SD reference documents DNSServiceGetAddrInfo (available from macOS 10.12) as a multicast or unicast DNS lookup, run until DNSServiceRefDeallocate. A DTS answer on the Apple forums says getaddrinfo for a hostname ends up in DNSServiceGetAddrInfo, which uses IPC to mDNSResponder. The Mach XPC transport details are **unconfirmed**; the mDNSResponder source mirror shows XPC use, but its message keys were not verified from documentation. Sources: https://developer.apple.com/documentation/dnssd/dnsservicegetaddrinforeply.md (reference), https://developer.apple.com/forums/thread/773337 (forum)

## 3. Linux (arm64 and the userspace contract)

- arm64 socket syscall numbers, confirmed from a third-party crate listing of the aarch64 table (docs.rs, generated from the kernel table): socket 198, socketpair 199, bind 200, listen 201, connect 203, getsockname 204, getpeername 205, sendto 206, recvfrom 207, setsockopt 208, getsockopt 209, shutdown 210, sendmsg 211, recvmsg 212, recvmmsg 243, accept4 242, sendmmsg 269; epoll_create1 20, epoll_ctl 21, epoll_pwait 22; io_uring_setup 425, io_uring_enter 426, io_uring_register 427. Source: https://docs.rs/syscall-numbers/4.0.2/src/syscall_numbers/aarch64.rs.html . The man7 syscall page lists names and first-kernel versions but gives no numbers: https://man7.org/linux/man-pages/man2/syscalls.2.html . Cross-check against a second listing before the kernel ABI is frozen.
- epoll (man7): interest list plus ready list; level-triggered default ("simply a faster poll(2)"); edge-triggered needs nonblocking fds and draining until EAGAIN; EPOLLONESHOT disables the fd after an event until re-armed with EPOLL_CTL_MOD. EPOLLEXCLUSIVE is not documented under that name on the page; the related wake-one behaviour is. EPOLL_CTL_ADD on the same fd twice gives EEXIST. Source: https://man7.org/linux/man-pages/man7/epoll.7.html
- io_uring (man7): SQ and CQ shared rings; io_uring_setup and io_uring_enter documented; io_uring_register only cross-referenced. Provided buffer rings via IORING_REGISTER_PBUF_RING with IOSQE_BUFFER_SELECT; multishot via IORING_CQE_F_MORE; zero-copy send notifications via IORING_CQE_F_NOTIF. The page gives no kernel version for multishot or buffer rings; it states the CQE flag list is current "as of the 6.12 kernel". send_zc and recv multishot are not named as opcodes on the page. Source: https://man7.org/linux/man-pages/man7/io_uring.7.html
- netlink (man7): datagram-style, not reliable (ENOBUFS means resync); NETLINK_ROUTE/rtnetlink covers link, address, route, neighbour changes. NLM_F_DUMP is NLM_F_ROOT|NLM_F_MATCH; multipart replies end with NLMSG_DONE. The page does not name RTM_GETLINK/RTM_GETADDR (**unconfirmed** via this page; they are standard rtnetlink names). Source: https://man7.org/linux/man-pages/man7/netlink.7.html
- getifaddrs (man7): returns a linked list; families other than IPv4 need netlink support; free with freeifaddrs. Source: https://man7.org/linux/man-pages/man3/getifaddrs.3.html
- getaddrinfo (man7): AI_ADDRCONFIG drops families with no local address (loopback does not count); AI_PASSIVE gives wildcard addresses for bind; AI_NUMERICHOST; result is a linked list; EAI_AGAIN/EAI_FAIL. The page does not describe lookup order; /etc/gai.conf sorts results. Source: https://man7.org/linux/man-pages/man3/getaddrinfo.3.html
- resolv.conf (man5): nameserver up to three; search (only the last line counts); options timeout (default 5), attempts (default 2), ndots (default 1), use-vc, edns0; file read on first resolver use; no-reload option since glibc 2.26. Source: https://man7.org/linux/man-pages/man5/resolv.conf.5.html
- nsswitch.conf (man5): ordered sources per database; actions such as [NOTFOUND=return]; the hosts database serves gethostbyname and related calls. The example line reads "hosts: dns [!UNAVAIL=return] files". The man page does not say whether getaddrinfo uses hosts for the same purpose; treat as **unconfirmed**. Source: https://man7.org/linux/man-pages/man5/nsswitch.conf.5.html
- What glibc and musl need for getifaddrs and getaddrinfo in practice: netlink (NETLINK_ROUTE dumps), /etc/resolv.conf, /etc/hosts, /etc/nsswitch.conf, /etc/gai.conf, and a UDP socket to a nameserver. musl-specific behaviour: **unconfirmed** (not researched).

## 4. Native API design options

- Windows IOCP is a completion model; WSAPoll and select are readiness models; ProcessSocketNotifications (Win10 build 20348+) is a readiness-as-completion hybrid that puts readiness events on an IOCP. Source: https://learn.microsoft.com/en-us/windows/win32/winsock/winsock-socket-state-notifications
- Microsoft's own guidance: socket notifications avoid per-socket permanent buffers and are a scalable alternative to WSAPoll; overlapped I/O may have less overhead when the socket count is low or sockets are always busy. Same source.
- Readiness-to-completion: this is the Wine-style concept (a completion port is fed by readiness events plus a worker that performs the I/O) — concept-level only; no source code read. Cost is an extra syscall per op and a copy. **unconfirmed** numbers.
- Completion-to-readiness (epoll over io_uring): feasible but with a buffer-ownership problem; io_uring has to keep buffers stable until completion (kernels before 5.4 needed submitted state to stay stable). Source: https://man7.org/linux/man-pages/man7/io_uring.7.html
- Fuchsia: POSIX sockets are provided by the netstack as the fuchsia.posix.socket FIDL service; RFC-0184 says direct FIDL use is discouraged and components should link the fdio compatibility library to translate libc calls to FIDL. Netstack3 docs state it implements the services in its bindings crate and only allows SO_REUSEPORT before bind. Sources: https://fuchsia.googlesource.com/fuchsia/+show/main/src/connectivity/network/netstack3/docs/POSIX_COMPATIBILITY.md , https://fuchsia.dev/fuchsia-src/contribute/governance/rfcs/0184_posix_compatibility_for_the_system_netstack?hl=en . The channel-level transport design was not found.
- Fuchsia zircon sockets and ports as the transport: **unconfirmed** (not read in this run).
- seL4 / Genode user-level stacks: LionsOS paper (arXiv 2501.06234) reports a Genode 24.11 + lwIP UDP echo on i.MX8MQ reaching about 100 Mb/s before CPU saturation and collapsing near 300 Mb/s offered load; it states the Genode configuration was bare metal, so it is not an IPC comparison. Source: https://arxiv.org/pdf/2501.06234 . An anecdotal mailing-list report says Genode+Fiasco.OC+lwIP was about half of Linux throughput on the same hardware (324K vs 167K pps). Source: https://lists.genode.org/mailman3/hyperkitty/list/users@lists.genode.org/message/34TDZP22WHGVRMTRU4A7KK2O7VHD7APV . seL4 IPC cost is microbenchmark data: https://sel4.systems/performance.html . Thesis on high-performance networking on seL4 (table of contents only seen): https://trustworthy.systems/publications/theses_public/23/Parker:bsc.pdf
- Cost of user-space stack vs in-kernel: the data above shows user-level stacks can lose badly without tuning; no clean published context-switch cost number for C2O's own hardware was found. **unconfirmed** as a general figure.

## 5. Socket options and features the personalities will need

| Feature | Windows | macOS / Darwin | Linux | Note for C2O |
|---|---|---|---|---|
| TCP_NODELAY | setsockopt IPPROTO_TCP (documented) | **unconfirmed** | **unconfirmed** in this run | Needed by almost all clients |
| SO_REUSEADDR | documented | **unconfirmed** | documented (socket(7) names it) | Same name, Windows semantics differ (bind can steal) |
| SO_REUSEPORT | not in Windows table | **unconfirmed** | documented (socket(7)): multiple AF_INET/AF_INET6 bind to same address | Needs translation on Windows; Netstack3 restricts it to before bind |
| SO_KEEPALIVE | documented | **unconfirmed** | documented (socket(7)) | |
| SO_RCVBUF / SO_SNDBUF | documented (int) | **unconfirmed** | documented: kernel doubles the set value; minimum doubled 256 / 2048 | Linux doubling must be mirrored or programs see different sizes |
| IPV6_V6ONLY | **unconfirmed** in this run | **unconfirmed** | **unconfirmed** in this run | |
| Non-blocking connect | WSAEWOULDBLOCK on FIONBIO sockets (documented in ioctlsocket context) | **unconfirmed** | standard (man7 socket(7)) | |
| MSG_PEEK | documented recv flag (Winsock MSG_PEEK page fetch failed) | **unconfirmed** | documented (socket(7)): peek from front of queue | |
| MSG_NOSIGNAL | not applicable | not confirmed (SO_NOSIGPIPE is the Darwin counterpart; see section 2) | documented (socket(7)): no SIGPIPE on write with flag | Map to a no-signal flag on send |
| MSG_OOB / SO_OOBINLINE | documented (SO_OOBINLINE) | **unconfirmed** | documented (socket(7)): OOB only with MSG_OOB unless SO_OOBINLINE | Rare |
| SO_PEERCRED | not on Windows | **unconfirmed** | documented (socket(7)): peer credentials | Needed only for Linux personality |
| Unix domain sockets | AF_UNIX stream only (documented) | **unconfirmed** | standard | Windows lacks DGRAM, SEQPACKET, fd passing |
| Unprivileged ICMP echo (SOCK_DGRAM + IPPROTO_ICMP) | not documented here | **unconfirmed** | enabled only by net.ipv4.ping_group_range, default "1 0" (no group allowed); page covers raw ICMP only | Needs a policy decision for C2O |

Sources for the table: Windows, https://learn.microsoft.com/en-us/windows/win32/api/winsock/nf-winsock-setsockopt ; Linux socket(7), https://man7.org/linux/man-pages/man7/socket.7.html ; Linux icmp(7), https://man7.org/linux/man-pages/man7/icmp.7.html ; Darwin socket(2), https://developer.apple.com/library/archive/documentation/System/Conceptual/ManPages_iPhoneOS/man2/socket.2.html

## Summary for the kernel API

- Native API should expose a readiness and a completion model. The completion model can be built on the readiness model with a worker; the reverse needs stable buffer ownership.
- Start with Linux-compatible semantics as the native base (readiness plus epoll-like set, optional ring completions later), then map Windows IOCP and ProcessSocketNotifications onto it, and macOS kqueue onto the same readiness core.
- Keep the Windows AFD IOCTL layer out of the ABI.
- Open items: Darwin syscall numbers, kqueue numbers, SO_NOSIGPIPE, RIO, Network.framework details, Fuchsia channel design, seL4 thesis results.

## Sources

| Source | URL | What it gave |
|---|---|---|
| Microsoft Learn, Windows Sockets 2 overview | https://learn.microsoft.com/en-us/windows/win32/winsock/windows-sockets-start-page-2 | WOSA, SPI, BSD paradigm |
| Microsoft Learn, AFD (Embedded docs) | https://learn.microsoft.com/en-us/previous-versions/windows/embedded/aa940505(v=winembedded.5) | AFD role only |
| Microsoft Learn, I/O Completion Ports | https://learn.microsoft.com/en-us/windows/win32/fileio/i-o-completion-ports | IOCP semantics, overlapped functions |
| Microsoft Learn, WSAPoll | https://learn.microsoft.com/en-us/windows/win32/api/winsock2/nf-winsock2-wsapoll | flags, 2004 connect-fail note |
| Microsoft Learn, ProcessSocketNotifications | https://learn.microsoft.com/en-us/windows/win32/api/winsock2/nf-winsock2-processsocketnotifications | min Windows 10 build 20348 |
| Microsoft Learn, Socket state notifications | https://learn.microsoft.com/en-us/windows/win32/winsock/winsock-socket-state-notifications | recommendations, one IOCP per socket |
| Microsoft Learn, WSAIoctl | https://learn.microsoft.com/en-us/windows/win32/api/winsock2/nf-winsock2-wsaioctl | IOCTL encoding, overlapped behaviour |
| Microsoft Learn, setsockopt | https://learn.microsoft.com/en-us/windows/win32/api/winsock/nf-winsock-setsockopt | option table |
| Microsoft Dev Blog, AF_UNIX on Windows | https://devblogs.microsoft.com/commandline/af_unix-comes-to-windows/ | stream only, no ancillary data |
| Microsoft Learn, InitializeSecurityContext (Schannel) | https://learn.microsoft.com/en-us/windows/win32/secauthn/initializesecuritycontext--schannel | SSPI loop, return codes |
| Microsoft Learn, WinHttpOpen | https://learn.microsoft.com/en-us/windows/win32/api/winhttp/nf-winhttp-winhttpopen | TLS 1.2 secure defaults, proxy types |
| Wine wiki, AFD (community, third party) | https://forge.fsky.io/brunodev85/wine/wiki/AFD | \Device\Afd is the socket file device (community finding) |
| Lenholgate blog, Device AFD (third party) | https://lenholgate.com/blog/device-afd/ | IOCTL interface sparsely documented |
| Diversenok blog, AFD sockets (third party) | https://diversenok.github.io/2025/05/15/AFD-sockets.html | AFD visibility notes |
| Apple archive man page, socket(2) | https://developer.apple.com/library/archive/documentation/System/Conceptual/ManPages_iPhoneOS/man2/socket.2.html | socket types, SIGPIPE, no SO_NOSIGPIPE |
| Apple developer, DNSServiceGetAddrInfo | https://developer.apple.com/documentation/dnssd/dnsservicegetaddrinforeply.md | DNS-SD lookup, macOS 10.12+ |
| Apple forums thread 773337 | https://developer.apple.com/forums/thread/773337 | getaddrinfo to DNSServiceGetAddrInfo path (DTS answer) |
| Apple developer, Network framework | https://developer.apple.com/documentation/network | page returned no body; not used |
| Go project darwin syscall table (search snippet) | https://go.googlesource.com/go/+/fb175cf/src/pkg/syscall/zsysnum_darwin_386.go | socket 97, connect 98, sendto 133 (snippet only) |
| man7 syscalls(2) | https://man7.org/linux/man-pages/man2/syscalls.2.html | names and kernel versions, no arm64 numbers |
| docs.rs syscall-numbers, aarch64 | https://docs.rs/syscall-numbers/4.0.2/src/syscall_numbers/aarch64.rs.html | arm64 socket, epoll, io_uring numbers |
| man7 socket(7) | https://man7.org/linux/man-pages/man7/socket.7.html | SO_REUSEPORT, RCVBUF doubling, MSG flags |
| man7 icmp(7) | https://man7.org/linux/man-pages/man7/icmp.7.html | ping_group_range default "1 0" (ICMP echo section, via text) |
| man7 epoll(7) | https://man7.org/linux/man-pages/man7/epoll.7.html | LT/ET, ONESHOT, ctl ops |
| man7 io_uring(7) | https://man7.org/linux/man-pages/man7/io_uring.7.html | SQ/CQ, provided buffers, multishot |
| man7 netlink(7) | https://man7.org/linux/man-pages/man7/netlink.7.html | netlink, dumps, ENOBUFS |
| man7 getifaddrs(3) | https://man7.org/linux/man-pages/man3/getifaddrs.3.html | list semantics, netlink note |
| man7 getaddrinfo(3) | https://man7.org/linux/man-pages/man3/getaddrinfo.3.html | AI_ flags, no lookup order |
| man7 resolv.conf(5) | https://man7.org/linux/man-pages/man5/resolv.conf.5.html | nameserver, search, options |
| man7 nsswitch.conf(5) | https://man7.org/linux/man-pages/man5/nsswitch.conf.5.html | source order and actions |
| Fuchsia netstack3 POSIX compatibility | https://fuchsia.googlesource.com/fuchsia/+show/main/src/connectivity/network/netstack3/docs/POSIX_COMPATIBILITY.md | fuchsia.posix.socket services, SO_REUSEPORT rule |
| Fuchsia RFC-0184 | https://fuchsia.dev/fuchsia-src/contribute/governance/rfcs/0184_posix_compatibility_for_the_system_netstack?hl=en | fdio translation model |
| LionsOS paper (arXiv 2501.06234) | https://arxiv.org/pdf/2501.06234 | Genode + lwIP throughput numbers |
| Genode users list | https://lists.genode.org/mailman3/hyperkitty/list/users@lists.genode.org/message/34TDZP22WHGVRMTRU4A7KK2O7VHD7APV | anecdotal half-of-Linux pps report |
| seL4 performance | https://sel4.systems/performance.html | IPC microbenchmarks |
| Parker BSc thesis (trustworthy.systems) | https://trustworthy.systems/publications/theses_public/23/Parker:bsc.pdf | seL4 networking; ToC only seen |
