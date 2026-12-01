# Research: C2O system services (network, users and admin, updates)

**Date:** 2026-12-01 · **Status:** **approved by Lao (2026-12-01)**; questions 1-9 and 11-15 decided by sysplan on Lao's instruction, question 10 by Lao (90-day expiry, re-signed by hand) · **Author:** session `sysplan`

## Question
C2O boots to a shell in QEMU/HVF. It has no network, no users or
permissions, and no way to update itself. This brief plans three system
services and the kernel work under them:

1. a **network stack**: drivers, IPv4/IPv6, TCP/UDP, DHCP, DNS, sockets for
   native programs and the personalities, TLS, a firewall, performance;
2. **users, login and the `admin` command**: accounts, file owners and
   modes, password hashing, login, elevation with an audit log, a sketch of
   app permissions, disk encryption later;
3. the **update system**: `c2o update` from getc2o.com, two system slots,
   a boot-success flag, automatic fallback, `c2o rollback`, pack updates
   through `hub update`, the key hierarchy, and what the boot path needs.

Plan only: no code. Output is a numbered milestone list (N, U, S, plus B
for the base pieces all three share), the order, what runs in parallel,
and the decisions on its questions.

## Context (what exists, 2026-12-01)
- **Targets** ([roadmap](../../docs/roadmap.md)): the OS image under
  700 MB, the base system under 200 MB of RAM, every milestone reports its
  cost, foreign support stays in Hub packs. Everything is delivered from
  getc2o.com (Cloudflare Worker + R2).
- **Kernel** ([state](../../docs/state.md)): K1-K7 and W0 done. K6 gives a
  VFS with one sleeping lock, ramfs, devfs, initfs, a tty, 32 fds per
  process, spawn/exec by path, `/bin/sh` as init. K7 gives our own SHA-512
  and strict Ed25519 verify, the 80-byte signature block with key ids and
  domain strings (`"C2O-SIG-1 pack\0"`, `"C2O-SIG-1 index\0"`), `.c2pack`
  format 1 with a `serial` that only goes up, a keyring compiled into the
  kernel (release keys + a dev key in dev builds), pack install/remove/list
  (calls 20-22), the highest-serial table **in RAM for one boot**, packs
  read whole (4 MiB cap), no permission check on install.
- **Merging now:** K8 part a (exec/personality hooks, service table,
  `spawnx`/`execx` with environment and a start-up block), hardening (PAN,
  kernel PAuth). **In progress:** K8 part b (user VM), M1, W1, the panic QR
  code, the desktop plan.
- **Proposed by others:** K9 (threads, futex-style wait, signals, pipes,
  kill), K10 (VFS limits, owners/modes/times, symlinks, rename, RTC wall
  clock, CSPRNG, ns time), a persistent disk lane (virtio-blk + an on-disk
  file system, "for A"), and from the desktop plan K11a (shared memory)
  and **K11b (channels with handle passing, wait-many, deadline timers)**,
  G2 (the virtio-mmio core) and G-utm (PCIe + virtio-pci for UTM).
- **R2 layout** ([website-c2o/R2-LAYOUT.md](../../website-c2o/R2-LAYOUT.md)):
  `index/images.json` and `index/packs.json`, each with a detached
  `.sig`; files under `images/` and `packs/` never change; clients must
  refuse an older index, which needs a `serial` (not in schema 1 yet). The
  signing key never touches Cloudflare, the repository or the build box.
- **The tracks' needs:** the Windows plan's KP1-KP10 and the Mac plan's
  K-a..K-h ask for threads, a CSPRNG, wall-clock time, a disk and
  owners/modes, but **neither lists sockets or users yet**: the Mac plan
  answers `getuid` from libSystem; the Windows plan stubs token queries and
  leaves "MSI custom actions need users and permissions" open (its
  question 8). Both will need sockets (Mac M3+ programs, W5+ installers and
  any networked program).
- **The `apps` session** plans the user side of `admin`, `c2o update`,
  `net`, `users`, `hub` and the settings store. Its proposed split, which
  this plan accepts: apps owns command names, flags, `--json` shapes,
  wording, exit codes and the Settings panels; this plan owns the services,
  protocols, permission model, storage and what is allowed (section 5).
- **This Mac** (checked 2026-12-01): QEMU 11.1.3 offers the netdevs `user`,
  `socket`, `stream`, `dgram`, `vmnet-shared`, `vmnet-host`,
  `vmnet-bridged`, and on `virt` the NICs `virtio-net-device` (mmio),
  `virtio-net-pci`, `e1000`, `e1000e`, `igb`, `rtl8139`. The M3 reports
  FEAT_AES, FEAT_PMULL, FEAT_SHA256, FEAT_SHA512, FEAT_SHA3, FEAT_CRC32,
  FEAT_LSE, FEAT_BTI (`sysctl hw.optional.arm`; what an HVF guest sees is
  to be read from its ID registers, see U7).

## Findings
Six research notes, gathered 2026-12-01 by Haiku research agents (sources
and "unconfirmed" marks inside each):

| Note | Covers |
|---|---|
| [EXTERNAL-tls.md](EXTERNAL-tls.md) | TLS libraries and licences, TLS 1.3 RFC, post-quantum hybrid, certificates, root store |
| [EXTERNAL-tcpip-virtio.md](EXTERNAL-tcpip-virtio.md) | virtio-net, QEMU networking on macOS, TCP/IP RFCs, performance designs, small stacks |
| [EXTERNAL-dhcp-dns-nics.md](EXTERNAL-dhcp-dns-nics.md) | DHCPv4/v6, SLAAC, DNS and encrypted DNS, NTP/NTS, real NICs and Wi-Fi, firewall defaults |
| [EXTERNAL-socket-apis.md](EXTERNAL-socket-apis.md) | Winsock/AFD, Darwin and Linux socket calls, readiness vs completion, user-space stacks |
| [EXTERNAL-users-auth.md](EXTERNAL-users-auth.md) | password hashing guidance, sudo/doas/run0, audit logs, login, app permissions, disk encryption |
| [EXTERNAL-updates-boot.md](EXTERNAL-updates-boot.md) | A/B schemes and boot counting, verity, TUF, delta updates, booting a slot on QEMU/UTM |

What shaped the plan:

### Network
- **TLS libraries.** BearSSL never shipped TLS 1.3 (last release 0.6,
  2018). wolfSSL is GPL-3 or paid. Mbed TLS (Apache-2.0 or GPL-2.0+) has
  TLS 1.3; its LTS line is now 4.1 (to at least March 2029; 3.6 ends March
  2027), and 4.0 split the crypto into TF-PSA-Crypto, so embedding means a
  PSA port. picotls (MIT) is TLS 1.3-only and small but has no ML-KEM.
  rustls needs Rust. (EXTERNAL-tls.md)
- **TLS 1.3 is now RFC 9846** (July 2026, obsoletes RFC 8446), and the
  hybrid X25519MLKEM768 (code point 0x11EC) is **RFC 10024** (August 2026),
  on by default in current Chrome, Edge, Firefox and Safari. Certificates
  stay classical (ECDSA P-256/P-384, RSA). Let's Encrypt turned OCSP off
  (2025-08-06) and certificate lifetimes are heading to 45 days: a client
  needs a correct clock, not revocation fetching. (EXTERNAL-tls.md)
- **TCP:** RFC 9293 (2022) is the base; CUBIC is RFC 9438 (2023);
  RACK-TLP RFC 8985 (2021); BBR is still a draft (draft-ietf-ccwg-bbr-06,
  July 2026). Happy Eyeballs v3 is a draft. (EXTERNAL-tcpip-virtio.md)
- **DHCPv6 is now RFC 9915** (January 2026, obsoletes RFC 8415). RDNSS in
  router advertisements (RFC 8106) and DNR (RFC 9463, DHCPv4 option 162)
  carry resolvers; DDR (RFC 9462) upgrades a plain resolver to an
  encrypted one. (EXTERNAL-dhcp-dns-nics.md)
- **No published virtio-net throughput under HVF** was found, and slirp
  figures are anecdotal (tens of MB/s). Our targets must therefore be
  measured on this Mac, against the link's own ceiling (N5).
- **Sockets for the personalities:** AFD's IOCTLs are undocumented, so
  Winsock should sit on private calls in our own ntdll, not on an AFD
  clone. Building IOCP on a readiness model is the cheap direction; the
  reverse needs stable buffer ownership. Windows `AF_UNIX` is stream-only.
  Linux arm64 numbers (socket 198 ... io_uring 425-427) are confirmed from
  one listing; Darwin's numbers need the Mac track's usual source check.
  (EXTERNAL-socket-apis.md)
- **User-space stacks** (Genode/LionsOS, Fuchsia) pay with IPC on every
  send and receive; published numbers are thin. (EXTERNAL-socket-apis.md)

### Users and admin
- **Password hashing:** OWASP's Argon2id minimum is m = 19 MiB, t = 2,
  p = 1; RFC 9106's second recommended option is m = 64 MiB, t = 3, p = 4
  (the first, 2 GiB, is not for us). NIST SP 800-63B-4 (2025): no
  composition rules or forced changes, a blocklist, salt, at most 100
  consecutive failures, 15 characters for single-factor passwords.
  (EXTERNAL-users-auth.md)
- **Elevation:** sudo's defaults are a 5-minute ticket per terminal and 3
  tries; its worst bugs (Baron Samedit CVE-2021-3156, the 2025 chroot bug
  CVE-2025-32463) live in the **setuid binary** parsing user input with
  root rights. systemd's `run0` (v256) shows the alternative: no setuid, a
  privileged service starts the command after authorization.
  (EXTERNAL-users-auth.md)
- **Audit logs:** append-only file attributes (`chattr +a`) stop rewriting
  while the system runs; hash chains or forward-secure sealing show
  offline edits. macOS BSM audit is deprecated. (EXTERNAL-users-auth.md)
- **App permissions** that work grant access through **user intent** (a
  trusted file picker hands over one file: Flatpak portals, macOS
  powerbox), with prompts only for devices (camera, microphone, screen).

### Updates
- **A/B schemes agree on the shape:** a per-slot priority, a tries
  counter decremented **by the loader before** it boots, a success flag
  set **by the running system** after a health check, fallback when tries
  run out (ChromeOS GPT bits, Android `markBootSuccessful`, systemd-boot's
  `+3-0` file names, RAUC). Android moved to virtual A/B only to save
  space. (EXTERNAL-updates-boot.md)
- **TUF 1.0.37** names the attacks a signed index must stop: rollback,
  freeze (old but valid metadata), mix-and-match, endless data,
  fast-forward; the answers are serials, expiry, a snapshot of everything
  in one signed file, sizes in the metadata, and root rotation signed by
  the old root. (EXTERNAL-updates-boot.md)
- **Booting a slot:** QEMU `-kernel` enters our image with x0 = DTB and no
  firmware, so slot choice needs **our own first-stage loader** (or EDK2
  plus a UEFI application, the UTM path). UEFI `BootNext` is one-shot.
  (EXTERNAL-updates-boot.md)
- **Deltas:** bsdiff needs about 17x the old file in memory; chunked,
  content-addressed downloads (casync/OSTree style) need no special
  format and fit R2's "files never change" rule. (EXTERNAL-updates-boot.md)

### Clean-room trail
Only specs, RFCs, official docs, man pages, licence files and papers were
read. No stack, TLS library, sudo, systemd or bootloader source was read.
The plan names other projects only for their design ideas and licences.

## Sources
The six EXTERNAL notes hold every URL. The main ones: RFC 9846, RFC 10024,
RFC 9293, RFC 9438, RFC 8985, RFC 9915, RFC 2131, RFC 8106, RFC 9462/9463,
RFC 8484, RFC 7858, RFC 8915, RFC 9106, RFC 4890, the OASIS VIRTIO 1.3
draft, the OWASP Password Storage Cheat Sheet, NIST SP 800-63B-4, the TUF
specification 1.0.37, the Mbed TLS release pages, the sudo manual, the
systemd `run0` and boot-assessment docs, Android's A/B update docs.

---

## Recommendation

### 0. Principles for all three
1. **Pure cores, host-tested first.** Like K7's crypto and W0's parser:
   the protocol code (TCP, DHCP, DNS, TLS, slot choice, formats) is plain C
   with no kernel calls, built for the host, fuzzed under ASan/UBSan and
   checked against independent oracles, then wrapped by thin kernel or
   service glue. Most milestones can start before their kernel
   prerequisites land.
2. **Mechanism in the kernel, policy in services.** The kernel does
   packets, sockets, credentials, permission checks and slot hand-off;
   small user-space services decide (`netd`, `authd`, `updated`).
3. **No setuid, ever.** Elevation goes through one privileged service. No
   binary on C2O gains rights by being run.
4. **Least privilege for services.** Credentials carry a privilege set;
   the kernel checks privileges, not `uid == 0`.
5. **Integrity from signatures, not transport.** Every update file is
   checked against Ed25519-signed metadata; TLS adds privacy, not trust.
   So the update system does not wait for TLS to be built and tested.
6. **Every milestone reports** code size, disk size and resident RAM, and
   ends with STATUS.md rule 6's definition of done.

### 1. Network stack

#### 1.1 Shape
```
 programs ── native socket calls (fds) ──┐      personalities: Darwin/Linux calls,
                                          │      NT (our ws2_32 → private ntdll calls)
                                          ▼
 kernel:  sockets (fd objects) ─ TCP / UDP / ICMP / local sockets
          IPv4 + IPv6 (routes, ND/ARP, reassembly) ─ firewall hooks
          interface layer (queues, batching, offload flags, loopback)
          drivers: virtio-net (mmio, then pci), later real NICs
 user:    netd (DHCPv4, DHCPv6/RA policy, DNS cache + stub listener,
          encrypted DNS, NTP, firewall rules)   libc2o-net (resolver API)
          c2o-tls + c2o-http (libraries, in every program that needs them)
```
- **In the kernel, not a user-space server.** Every send and receive of a
  user-space stack costs IPC (K11b does not exist yet, and the research
  found no numbers showing it cheap); sockets must be file descriptors the
  personalities can poll, inherit and pass; and the kernel already owns
  the device. The stack is still written as a pure core (`net/core/*.c`,
  no kernel calls) with a glue layer, so it runs on the host in tests.
- **Wire protocol code in C** (`-mgeneral-regs-only` like the rest of the
  kernel); user-space services may use NEON and the crypto instructions.

#### 1.2 Drivers
- **virtio-net over virtio-mmio first** (QEMU `virt`), on the virtio core
  that G2 builds for virtio-gpu (one core shared by gpu, input, net, blk:
  the coordinator assigns it; whoever starts first builds it). Step one
  of N1 is to read the VIRTIO 1.3 network device section (5.1) in full:
  the research agent could not confirm the feature bits and header size,
  so nothing is hard-coded from memory.
- **Features in order:** `MAC`, `STATUS`, then `MRG_RXBUF`, `CSUM` and
  `GUEST_CSUM` (no checksum work in software), `EVENT_IDX` (fewer
  interrupts and kicks), `HOST_TSO4/6` and `GUEST_TSO4/6` (64 KiB
  segments to and from the device), `MQ` with one queue pair per CPU
  later. Every offer is read from the device at run time; nothing assumed.
- **virtio-net-pci** for UTM once G-utm's PCIe + virtio-pci transport
  exists (same driver, other transport).
- **Real hardware later** (N9): USB Ethernet (CDC-NCM/ECM, one class driver
  for many adapters, after xHCI), Intel `igb`/`e1000e`-class for PCs
  (QEMU emulates both, so they can be tested here), Apple Silicon
  Ethernet and Wi-Fi in phase 9. **Wi-Fi is its own project:** the Apple
  chips (BCM4378 on M1) need firmware extracted from macOS, plus 802.11
  station management, a WPA2/WPA3-SAE supplicant and a regulatory
  database; plan it with phase 9, not before.

#### 1.3 Protocols
| Layer | What | Notes |
|---|---|---|
| Link | Ethernet II, ARP (RFC 826), loopback | ARP cache with timeouts, gratuitous ARP on address change |
| IPv4 | RFC 791, ICMP (RFC 792), reassembly with limits (RFC 8900: avoid fragments, accept them carefully) | per-destination PMTU cache (RFC 1191) |
| IPv6 | RFC 8200, ICMPv6 (RFC 4443), ND (RFC 4861), SLAAC (RFC 4862 + RFC 9762), stable addresses (RFC 7217), temporary addresses (RFC 8981), RDNSS/DNSSL (RFC 8106), MLD as needed for ND | address selection RFC 6724 |
| UDP | RFC 768, IPv4 + IPv6, connected and unconnected, batched send/receive | |
| TCP | RFC 9293 base; window scaling + timestamps (RFC 7323); SACK (RFC 2018) with RACK-TLP loss detection (RFC 8985); RTO (RFC 6298); CUBIC (RFC 9438) as the default congestion control with PRR (RFC 6937); ECN (RFC 3168); ISNs per RFC 6528 and the blind-attack rules of RFC 5961; PMTU probing (RFC 8899 for packetization layer) | **no** TCP Fast Open (little gain, privacy cost); BBR only after it is an RFC and as an option |
| DHCPv4 | RFC 2131/2132, client id (RFC 4361), classless routes (option 121, RFC 3442), MTU (26), IPv6-only preferred (108, RFC 8925), DNR (162, RFC 9463) | in `netd` |
| DHCPv6 | RFC 9915, stateless first (DNS only), stateful when the RA says so | in `netd` |
| DNS | stub resolver (RFC 1035 + EDNS0 RFC 6891, random ID and port per RFC 5452, TCP fallback RFC 7766, negative caching RFC 2308), A + AAAA, search domains, `/system/etc/hosts` | cache in `netd`; Happy Eyeballs v2 (RFC 8305) in the resolver library |
| Encrypted DNS | DoT (RFC 7858, port 853), DoH (RFC 8484), discovery by DDR (RFC 9462) and DNR (RFC 9463) | option; needs N6 |
| Time | SNTP first, NTS (RFC 8915, port 4460) once TLS exists | `netd`; see 1.7 |

#### 1.4 Native socket API
- **Sockets are file descriptors.** `socket`, `bind`, `listen`, `accept`,
  `connect`, `send`/`recv` (+ address and ancillary forms), `shutdown`,
  `getsockopt`/`setsockopt`, `getsockname`/`getpeername`, `close`;
  non-blocking mode; families IPv4, IPv6 and local (`AF_UNIX`-style,
  stream and datagram, with credential and fd passing once K11b's handle
  passing exists). Numbers come from the registry (next free when built).
- **Configuration calls** (privilege `NET_ADMIN`): add/remove addresses
  and routes, set the interface up/down and its MTU, read counters; and
  send/receive on an interface that has no address yet (DHCP from 0.0.0.0,
  broadcast replies). Part of N1, used by `netd`.
- **Batching from day one:** `send_batch`/`recv_batch` (like
  `sendmmsg`/`recvmmsg`) so a DNS server, QUIC or a game sends many
  datagrams per system call.
- **Waiting:** readiness on many fds at once through **K11b's wait-many**
  (one primitive for channels, sockets, timers and devices; the desktop
  plan proposes it). No separate `poll` design here; the personalities
  build `poll`/`select`/`kqueue`/`epoll`/IOCP on it.
- **Later (N5b): a completion ring** (submission and completion queues in
  shared memory, io_uring-style) for servers and the "super optimized"
  goal; only after the readiness path is measured.
- **Options the personalities will ask for** (EXTERNAL-socket-apis.md §5):
  `TCP_NODELAY`, `SO_REUSEADDR`, `SO_KEEPALIVE`, buffer sizes,
  `IPV6_V6ONLY`, non-blocking connect, `MSG_PEEK`, no-SIGPIPE behaviour,
  unprivileged ICMP echo sockets (for `ping` without privileges).

**What the personalities put on top** (owned by the tracks; the system
side gives them service-table entries):
| Personality | On top of native sockets |
|---|---|
| Darwin | BSD socket calls map almost one to one (`svc #0x80`, numbers from the Mac track's checked table); `kqueue`/`kevent` on wait-many (M8); `getaddrinfo` in our libSystem talks to `netd`'s stub listener |
| Linux | socket calls one to one; `epoll` on wait-many; `/etc/resolv.conf` → `nameserver 127.0.0.53`-style local stub; `getifaddrs` via a small read-only interface call (no netlink clone at first) |
| NT | our `ws2_32.dll`/`mswsock.dll` call **private ntdll calls** (`svc #0x4E` numbers the nt module owns), which reach the kernel through new `S->sock_*` service-table entries; IOCP and overlapped I/O built in the nt module on readiness callbacks; `WSAPoll`/`select` on wait-many. No `\Device\Afd` clone (undocumented; keep it out of the ABI) |
| All | TLS for foreign programs (Schannel/SSPI, Security.framework, OpenSSL-shaped APIs) is a later layer over `c2o-tls`; a TLS 1.2 client is added later (question 2: yes, N6d) |

#### 1.5 TLS, certificates, root store
**Recommendation: our own clean-room TLS 1.3 library, `c2o-tls`, in user
space, with Mbed TLS and OpenSSL used only as host-side test oracles
(never shipped).** Decided (question 1).
- **Crypto speed and safety:** AES-GCM uses the AES and PMULL
  instructions when the CPU (as the guest sees it) reports them, with a
  constant-time software fallback otherwise. If ML-KEM is not ready when
  the rest is, the first release may ship X25519-only and add the hybrid
  in the next.
- **Why own:** the K7 precedent (our own SHA-512 and Ed25519, tested hard);
  TLS 1.3 only is far smaller than a general library (no renegotiation,
  no RSA key exchange, no CBC, one handshake shape); the post-quantum
  hybrid from the first version (picotls has none, Mbed TLS's ML-KEM
  support is unconfirmed); no PSA porting layer; the crypto instructions
  (AES, PMULL, SHA-256/512) used directly in user space; and updates do
  not depend on it for integrity, so it is off the critical path.
- **Why not without care:** it is new security-critical code. The
  mitigations are part of the milestone, not extras: Wycheproof vectors
  for every primitive, x509-limbo-style path-validation cases, an interop
  matrix against OpenSSL, BoringSSL-based and Mbed TLS servers on the
  host, scripted negative handshakes, 300,000+ fuzzed records and
  certificates under ASan/UBSan, constant-time checks (`ctgrind`-style
  valgrind runs or dudect timing tests) for every secret-dependent path,
  and an **Opus** review (crypto counts as hard code in the model split).
- **The alternative** if Lao prefers speed over ownership: vendor Mbed TLS
  4.1 LTS (Apache-2.0 option) as a user-space library, pinned, with a PSA
  crypto port and its notice file; larger, and its update cadence becomes
  ours.
- **Profile v1 (client):** RFC 9846; cipher suites
  `TLS_AES_128_GCM_SHA256` (mandatory), `TLS_CHACHA20_POLY1305_SHA256`,
  `TLS_AES_256_GCM_SHA384`; groups `X25519MLKEM768` (first), `X25519`,
  `secp256r1`; signatures `ecdsa_secp256r1_sha256`,
  `ecdsa_secp384r1_sha384`, `rsa_pss_rsae_sha256/384`, `ed25519`, and
  `rsa_pkcs1_sha256/384` inside certificates; SNI, ALPN (`http/1.1`,
  later `h2`), HelloRetryRequest, session tickets (resumption, no 0-RTT).
  Server mode later (N6c) for local services.
- **Certificates:** an RFC 5280 subset: DER parsing with hard limits,
  path building (several candidate paths), validity against a trusted
  clock, basic constraints, key usage and EKU, name constraints, host
  name matching (RFC 6125/9525 rules, no wildcards beyond one label), no
  OCSP/CRL fetching (stapled OCSP read if present; short lifetimes make
  revocation fetching low value). Certificate Transparency checks are a
  later option.
- **Root store:** Mozilla's store through CCADB, converted by a tool into
  a compact DER bundle in `/system/etc/tls/roots` (its size and licence
  terms are to be confirmed at N6; it is data, kept apart from our code
  with its notice). Updated with system updates. Users and admins can add
  roots (`/data/system/tls/extra-roots`, admin only).
- **HTTP:** `c2o-http`, an HTTP/1.1 client (keep-alive, chunked transfer,
  **range requests to resume downloads**, redirects within limits,
  timeouts). HTTP/2 later, for the browser question (apps session).

#### 1.6 Firewall
- **Default (question 4, decided):** drop unsolicited inbound connections and
  datagrams, allow outbound, allow replies to established flows, keep the
  ICMPv6 types RFC 4890 says must pass (and ICMPv4 errors for PMTU). The
  same default as Windows Firewall's inbound/outbound split.
- **Stateful** connection tracking in the kernel with bounded tables
  (oldest-idle eviction, per-source limits), rules set only by `netd`
  (privilege `NET_ADMIN`). A rule may match the **owning app identity**
  (U6) for per-app network permissions later.
- Listening services the user starts are allowed on the loopback; opening
  a port to the network asks an admin (via `authd`) the first time.

#### 1.7 Time
TLS certificate checks and update expiry need a wall clock (K10 brings the
RTC). `netd` runs SNTP at first and NTS once TLS exists. A **time floor**
protects both: the clock is never set earlier than the newest signed
`published` time `updated` has verified (stored in `/data`), so a dead RTC
or a lying NTP server cannot make an old, expired index look fresh. Every
image also carries its build time as a starting floor (a wiped `/data`
still has one). A `published` time more than 7 days ahead of an
NTP-confirmed clock is refused rather than taken, so a signing slip
cannot push the floor into the future.

#### 1.8 Performance
- **Batching everywhere:** one doorbell (kick) per batch of descriptors,
  `EVENT_IDX` to suppress interrupts, a receive kernel thread per queue
  that polls with a budget while traffic flows and re-arms the interrupt
  when idle (interrupt → poll → interrupt).
- **Copies:** receive buffers come from a per-device **page pool** and are
  handed up the stack by reference (no copy until `recv` copies into the
  user's buffer); transmit copies once from the user into pool pages,
  then the device reads them. User-level zero-copy (pinning user pages,
  page flipping) only if measurements show the copy matters.
- **Offloads:** checksum offload both ways, TSO/GSO (send 64 KiB to the
  device), receive coalescing of in-order segments (GRO-style) before TCP.
- **Per CPU:** with `MQ`, one queue pair per CPU and flows steered by hash
  so a connection stays on one CPU; locks per socket, never a global stack
  lock.
- **Targets (set by measurement; question 5: no `sudo`):** QEMU's backends, not
  the guest, set the ceiling, and nobody publishes HVF numbers. N2
  measures a baseline table; N5 must then reach (a) **≥ 90 % of the
  link's ceiling**, where the ceiling is measured by a raw-frame "blast"
  program on the same netdev (so the ratio is the stack's overhead), (b)
  **TCP over loopback ≥ 10 Gbit/s on one M3 core** (estimate; pure stack
  plus copy cost), and (c) a cycles-per-byte figure kept in every report.
  Backends: `user` (slirp: hermetic, no root, likely slow) and
  `stream`/`dgram` between two guests; `vmnet-shared` (closest to real;
  may need `sudo`) only as an optional check by hand.

#### 1.9 Cost (estimates until measured)
| Piece | Code (lines) | On disk | Resident RAM |
|---|---|---|---|
| Kernel stack (IPv4/6, TCP, UDP, ICMP, ARP/ND, sockets, firewall) | 12-18k | ~400 KB | ~0.5 MiB code/data + receive pool 1-2 MiB + socket buffers (auto-sized per socket, with a **global** cap of min(32 MiB, RAM/16) for all socket buffers together) |
| virtio-net (+ pci transport later) | 1.5k | ~40 KB | rings ~64 KiB |
| `netd` (DHCP, DNS cache, stub listener, NTP, firewall rules) | 4-6k | ~200 KB | ~1.5 MiB |
| `c2o-tls` (crypto 4-5k, TLS 1.3 3-4k, X.509 3-4k, ML-KEM ~1k) | 11-14k | ~300 KB shared | ~40 KiB per connection |
| Root store | data | ~200 KB (estimate) | loaded on demand |
| `c2o-http` | 1.5k | ~50 KB | per use |
| **Total** | | **~1.2 MB** of the 700 MB image | **~4-6 MiB** of the 200 MB base |

### 2. Users, login and admin

#### 2.1 Accounts and credentials
- **Ids:** 32-bit uid/gid. 0 = `root` (the system itself), 1-999 system
  services (e.g. `netd`, `updated`), people from 1000. Group `admin` lists
  who may elevate. **No usable root login** and no root password: root is
  reached only through `admin` (question 6).
- **Credentials** are an immutable, reference-counted kernel object on
  every process: uid, gid, up to 32 groups, a **privilege set** (64 bits:
  `PACKS`, `NET_ADMIN`, `USERS`, `FILES_ANY` (bypass file modes), `UPDATE`,
  `TIME`, `POWER`, `DEVICES`, `AUDIT`, `SETCRED`, `RAW_DISK`, `PROC_ANY`, `LOG`...),
  the **login session id**, and later the app identity (U6). Children
  inherit them at spawn. Only a holder of `SETCRED` (that is, `authd`)
  can start a process with other credentials. uid 0 starts with every
  privilege; services get only theirs.
- **Files** (with K10's metadata): owner uid, gid, mode bits `rwxrwxrwx`
  plus sticky (for `/tmp`), **no setuid or setgid bits**, and an
  **append-only** flag (the audit log). Checks in the VFS on open, create,
  remove, rename, chmod/chown (owner or `FILES_ANY`), exec (x bit).
  **Process rules** too: sending a signal, killing, inspecting or
  debugging another process needs the same uid **and** a target whose
  privilege set is a subset of the caller's (or the `PROC_ANY` privilege), so a user's other programs cannot kill, attach to
  or read an elevated child. Signals the terminal generates (Ctrl-C) come
  from the kernel's tty and still reach the child.
  Personalities map these to their own models: Darwin's `stat` modes and
  uid/gid directly; NT's security queries answered from them (a SID per
  uid in the nt pack, as the Windows plan already stubs).
- **Layout:** `/system` (read-only, from the active slot, owned by root),
  `/data/system` (users, settings, audit, packs; root or the owning
  service), `/home/<name>` (0700, the user's), `/tmp` (sticky).
- **User database:** `/data/system/users` (0600, root): name, uid, gid,
  groups, display name, home, shell, and the password hash as a PHC string
  (`$argon2id$v=19$m=...,t=...,p=...$salt$hash`); a public copy without
  hashes (`/data/system/users.public`, 0644) for listings. Written as a new
  file, flushed (`fsync`), renamed over the old one, directory flushed; the
  previous version kept as `users.bak`, so a crash never leaves no
  readable user list.

#### 2.2 Passwords
- **Argon2id**, our own clean-room code (RFC 9106 + BLAKE2b from RFC
  7693), 16-byte random salt (CSPRNG), 32-byte tag, compared in constant
  time. An unknown user name costs the same as a known one (a hash over a
  dummy record), so timing does not reveal which accounts exist.
- **Parameters:** RFC 9106's second option, **m = 64 MiB, t = 3, p = 4**,
  on machines with at least 1 GiB of RAM; OWASP's **m = 19 MiB, t = 2,
  p = 1** below that. Stored with each hash, so a later change
  re-hashes at the next successful login. Target ≤ 1 s per check on the
  M3 (measured in U0). At most **one** hash runs at a time (64 MiB is a
  short peak inside the 200 MB budget, freed at once).
- **Policy (question 8):** after NIST SP 800-63B-4: no composition rules,
  no forced expiry, a blocklist of common and breached passwords (a small
  compressed list on disk), **minimum 8 characters**, maximum at least 64.
- **Throttling:** a growing delay after each failure (1, 2, 4 ... capped
  at 30 s), counted **per account and per source** (the console, each
  login session), and after 100 consecutive failures from one source a
  15-minute lock **for that source only**. So a hostile program in a
  user's session can lock out its own session's `admin` prompts but never
  the console login of the only admin. Every failure is audited.

#### 2.3 Login
- **`authd`** (root, privileges `SETCRED` + `AUDIT` + `USERS`) is the only
  process that reads password hashes. Clients talk to it over a **K11b
  channel**, and the kernel attaches the sender's credentials to each
  message (unforgeable peer credentials: a K11b requirement this plan
  adds). `authd`'s endpoint is registered by `init` under a root-owned
  name; clients check that the server's peer credentials are uid 0 with
  `SETCRED` before sending anything.
- **`authd` never blocks on a client:** each request waits on its handles
  with wait-many and a timeout (60 s for a password prompt), with at most
  one pending request per login session and a small global limit, and
  console login runs apart from elevation requests.
- **TTY login:** `init` starts `login` (unprivileged) on the console;
  `login` reads the name and password with echo off and asks `authd`,
  which creates a new **login session**, then starts the user's shell with
  the user's credentials, attached to that terminal.
- **Graphical login** (with the desktop plan's G13): the greeter is an
  unprivileged process using the same `authd` messages; the lock screen
  calls `authd` to re-check the password. The session id ties devices
  (display, input) to the logged-in user (G13's "per-user devices").
- **First boot:** with no users, the console (later the greeter) runs a
  setup step: name, password, the first account joins `admin`. Test builds
  can create a test user from the kernel command line (dev builds only,
  like the dev key).

#### 2.4 The `admin` command (system side)
```
admin <command> [args...]      run one command elevated
admin shell                    an elevated shell
admin --forget                 drop this session's ticket
admin --status                 ticket state (apps shows it)
```
1. The `admin` client (unprivileged, no setuid) sends `authd` one request:
   argv, an environment, its working directory **as a directory handle**
   (not a path, so it cannot be swapped underneath), and **its
   stdin/stdout/stderr handles** (K11b handle passing), so the elevated
   program writes straight to the caller's terminal.
2. `authd` checks the sender is in group `admin`, then looks for a
   **ticket** (step 3). None: it asks for the password.
   - **On a terminal** there is no trusted path by default: any program
     in the foreground could print a fake `Password:`. So the console's
     line discipline gets a **secure attention key** (a key combination
     the kernel tty handles itself: it revokes every other opener of that
     terminal and hands it to `authd`/`login`). The help text tells users
     to press it before typing a password into anything that asks
     unexpectedly; `authd`'s own prompt names the command being elevated.
   - **In the desktop** the prompt is drawn by the window server on a
     level no app can reach (with U5/G13), never inside the asking app.
3. **Tickets** (question 7): kept only in `authd`'s memory (gone at
   reboot or when `authd` restarts), bound to **(uid, login session, the
   controlling terminal object)**: a call from another terminal, from a
   new pty the caller opened itself, or from a process with no terminal
   (a background job, a Hub app) never uses a ticket and always prompts
   (in the desktop: the secure prompt). **5 minutes from the password,
   not extended by use**, dropped by `admin --forget`, by logout and by
   locking the screen. What remains is sudo's known gap: another program
   of the same user that can type into that same terminal; process rules
   (2.1) stop the easy ways, and the help text says it.
4. `authd` starts the command as root with the full privilege set, the
   given directory, a **scrubbed environment** (an allow-list: `TERM`,
   `LANG`, `LC_*`, `COLORTERM`, `TZ`, each value checked to be a plain
   name, never a path or containing `/` or `..`; `PATH` reset to the
   system path; `HOME` set to root's home), the passed handles mapped to
   fds 0-2 at spawn (needs fd mapping in `spawnx`, P13), in a new process
   group so Ctrl-C reaches it (needs K9 signals).
5. **Answers** the client can word (apps request 1b): `granted` (with the
   child's exit value when it ends), `denied` (wrong password, after the
   delay), `cancelled` (user gave up), `not-admin`, `locked` (throttled),
   `unavailable` (`authd` not running).
6. **"Needs admin" up front** (apps request 1d): every privilege failure
   returns one error, `C2O_EPRIV` (proposed; distinct from `EACCES` for
   file modes), so commands can say "try: admin <same command>".
7. **`admin shell`** = `/bin/sh` the same way. The audit log records its
   start and end; commands typed inside are not logged one by one (said
   plainly in the help text).

#### 2.5 Audit log
- `/data/system/audit/audit.log`, written only by `authd` (other services
  send their events to it), with the kernel's **append-only flag**: no
  process without the `AUDIT` privilege can rewrite, truncate or delete
  it, and the flag can't be cleared while the system runs. **Root is not
  stopped:** an `admin shell` holds `RAW_DISK` and can edit the disk under
  the file system; the hash chain makes such edits visible, it does not
  prevent them. A boot test tampers through the raw disk and checks that
  `admin audit verify` reports it.
- **Rotation and a full disk:** at a size limit `authd` closes the file
  and starts a new one whose first record holds the last hash of the
  previous; closed files older than the retention period (90 days
  proposed) may be deleted only by `authd` (`AUDIT`). If the log cannot be
  written (disk full), **elevation fails closed** with a clear message,
  while console login keeps working (its records then go to the kernel log
  ring).
- **Truncation:** a hash chain alone cannot show its own tail being cut,
  so `authd` stores the head (record count + last hash) outside the file,
  in the boot-control partition's spare area (through `bootctl`, 3.5), at
  each write batch.
- **One record per line** in the apps session's log shape (time as ns
  since boot + wall clock, source, level, message, key=value fields), plus
  `prev=` and `h=`: **a hash chain** (`h = SHA-256(prev || record)`), so
  any offline edit shows; `admin audit verify` checks a chain.
  Forward-secure sealing (a key that evolves and forgets its past) is a
  later step: a hash chain alone can be recomputed by someone who rewrites
  the whole tail offline.
- **Recorded:** every elevation attempt (user, uid, session, terminal,
  cwd, full argv, how it was granted: password or ticket, or why it was
  refused; the child's pid, exit value and run time), logins and logouts
  and their failures, password and group changes, user add/remove, pack
  install/remove, updates, rollbacks and automatic fallbacks, firewall and
  network-admin changes, time changes. **Never a password**, not even a
  wrong one: no C2O command takes a secret as an argument (`users
  set_password` prompts), so argv is logged as given, and the help pages
  say never to put secrets on a command line.

#### 2.6 App permissions (sketch; decide later, question 9)
- **Identity:** a Hub app's identity is its pack's signing key id + pack
  name; locally built programs are "unidentified". The identity is set at
  exec (from the pack it came from) and lives in the credentials.
- **v1 (with U1):** the classic model: apps run with the user's rights.
- **Later (U6):** file access through **user intent**: a trusted file
  picker (part of the shell) hands the chosen file's handle over a channel;
  sandboxed apps see only their own folder plus what was handed to them.
  Devices (camera, microphone, screen capture, location) only through
  brokers that ask once per app and remember the answer
  (`/data/system/grants`), revocable in Settings. Network per app through
  the firewall's identity match. Foreign programs (Windows/Mac) run in
  their own prefix folder and get the same brokers.
- Kernel cost: an app-identity field in credentials, an "only via broker"
  flag on device nodes, and a per-process file-access policy (path
  allow-list or handle-only mode).

#### 2.7 Disk encryption (later milestone, U7)
- Encrypt **each user's home** with a per-user key, unlocked by the
  user's password at login (no pre-boot password screen; `/system` holds
  nothing secret, `/data/system` is protected by file modes and later by a
  device key). Keys wrapped LUKS2-style: several key slots, each the
  volume key encrypted under an Argon2id-derived key, so a password change
  rewrites one slot, not the disk.
- **AES-256-XTS** with the ARMv8 AES instructions; needs **kernel SIMD
  sections** (save/restore of FP/SIMD around kernel crypto; the kernel is
  `-mgeneral-regs-only` today). Adiantum only for CPUs without AES. Step
  one: read an HVF guest's ID registers to confirm AES/PMULL are visible.
- Hardware key sealing (Secure Enclave, TPM) with phase 9.

#### 2.8 Cost
| Piece | Code | On disk | Resident RAM |
|---|---|---|---|
| Kernel: credentials, privilege checks, file modes, append-only flag | 1.5-2.5k | ~40 KB | per process +64 B (shared object) |
| `c2o-auth` library (BLAKE2b, Argon2id, PHC, user db, audit chain) | 1.5k | ~40 KB | 64 MiB **peak** during one password check |
| `authd`, `login`, `admin`, `users` (system side) | 3-4k | ~150 KB | `authd` ~1 MiB |
| **Total** | | **~0.25 MB** | **~1 MiB** idle |

### 3. Update system

#### 3.1 Disk layout
GPT on the system disk (the disk lane's virtio-blk):
| Partition | Size | What |
|---|---|---|
| `c2o-bootctl` | 64 KiB | the **boot control block** (BCB), two copies |
| `c2o-sys-a`, `c2o-sys-b` | 1 GiB each (image target 700 MB + room) | one system image each: read-only |
| `c2o-data` | rest | users, settings, installed packs, audit log, update state |

On UTM/EDK2 an EFI system partition holds the UEFI build of the loader
(S6). A/B doubles the system's **installed** footprint (not the download
image): about 2 GiB of disk for two slots (question 11).

#### 3.2 The boot control block
- Two 4 KiB copies at fixed offsets. Each: magic, format version,
  **sequence number**, per slot (state: `empty`/`staging`/`ready`/`bad`,
  priority, tries left, successful flag, **failed boots since its last
  healthy boot**, system serial, image hash), the **security floor**
  (lowest system serial allowed), the **keys floor** (lowest keys-manifest
  serial allowed) and the accepted keys manifest's hash, the last
  fallback (which slot failed, how, which serial: so the next login can
  say what happened), the audit head (2.5), and a CRC32C.
- **Writes:** to the copy that is invalid if there is one, else to the one
  with the lower sequence number, with sequence + 1, then a device flush.
  **Reads** take the valid copy with the higher sequence number. A torn
  write leaves the other copy intact, so the state is always one of the
  two last complete states.
- **One writer at a time:** at boot only the loader writes; while the
  system runs only `bootctl` (3.5) does, serializing every
  read-modify-write. Nothing else opens the partition.
- **The rules** (ChromeOS/Android shape, plus the holes they leave):
  1. The loader picks the `ready` slot with the highest priority among
     those that are `successful` or have `tries > 0`, and whose serial is
     not below the floor.
  2. If that slot is not yet successful, the loader **decrements its
     tries and writes the BCB before** starting it. A successful slot's
     "failed boots" counter is also incremented before starting it.
  3. **Verification failure** (bad signature, hash or header): the loader
     marks that slot `bad`, records why, and goes back to rule 1.
  4. After a healthy boot (3.5) `bootctl` sets `successful` and clears
     "failed boots".
  5. A slot with `tries = 0` and not successful is skipped: the other slot
     boots, and the fallback is recorded. A **successful** slot that
     failed 3 boots in a row (a crash loop after a good boot, e.g. a
     corrupted `/data`) also yields to the other successful slot, if any.
  6. **Nothing eligible:** a last pass ignores priority, tries and the
     successful flag and boots any slot that verifies and is at or above
     the floor. If none verifies, the loader prints a recovery message
     (what failed, "reinstall from getc2o.com") on the console, and later
     the display, and halts. It never boots something below the floor or
     unsigned.
  7. **Staging:** before the first byte of a new image is written into a
     slot, `bootctl` marks it `staging` (priority 0, not successful,
     tries 0, hash cleared), so a half-written slot can never be chosen.
- **First state** (the installer, or `tools/mkdisk.py` for tests): slot A
  `ready`, successful, priority 15; slot B `empty`; floors from the image
  (3.4); the installer formats `/data`; first boot runs setup (2.3).
- The whole state machine is a pure function, checked exhaustively on the
  host: every state × every event × a crash at every write, **including
  writes that were acknowledged but lost because no flush followed** (the
  host model drops unflushed writes; the boot tests use a block shim that
  does the same).

#### 3.3 The loader: `c2o-boot`
- **QEMU front end (S1):** QEMU's `-kernel` loads `c2o-boot` instead of the
  kernel, entering at EL2 or EL1 with x0 = DTB. `c2o-boot` (position
  independent, ~64 KiB) stays at the EL it was entered at (the kernel's
  `start.S` already handles both), then:
  1. moves itself, and the DTB if it overlaps the kernel's destination,
     to a free area **above the kernel's end and below RAM + 1 GiB** (the
     kernel still needs the DTB in the first GiB of RAM at boot, and
     rejects a DTB inside its own image), so the kernel can still be
     loaded at RAM + 0x200000 where its load-address check expects it;
  2. turns on its own MMU with an identity map (RAM as normal cacheable
     memory: with the MMU off every access is Device memory, unaligned
     loads fault and hashing a large kernel is slow on real hardware);
  3. with its own tiny polled virtio-blk driver (no interrupts), reads
     the GPT and the BCB, picks the slot (3.2), writes the BCB;
  4. reads that slot's `.c2sys` header and keys manifest, checks the keys
     manifest against the root keys and the keys floor, then **verifies
     the image's signature and the kernel's SHA-512** (K7's `ed25519.c`,
     `sha512.c` and `c2sig.c`, compiled into the loader);
  5. copies the kernel, cleans the D-cache to the point of coherency,
     invalidates the I-cache (the HVF lesson), turns its MMU off, and
     jumps with x0 = DTB and **x1 = a boot-info page** (magic, version,
     size, slot, attempt number, BCB copy used, the verified image hash,
     the loader version), placed in the same reserved area as the moved
     DTB. The kernel's `start.S` saves x1 before using any register.
  Without a disk or without `c2o-boot` (development: `-kernel c2o.img`),
  the kernel boots as today with no slots.
- **UEFI front end (S6):** the same core built as a UEFI application (PE/COFF
  through W0's lld-link kit) for UTM's EDK2 firmware, reading through the
  UEFI block I/O protocol, so slot choice does not depend on UEFI
  variables (`BootNext` stays unused). Bare-metal Apple Silicon gets its own
  front end in phase 9.
- **The kernel's side (requests):** read and reserve the boot-info page
  (a K3 memory/boot file), mount `/system` from the slot it names,
  **PSCI SYSTEM_RESET** for reboot (only power-off exists today), and
  **reboot after a panic** in release builds (after showing the panic QR
  for a few seconds) so a crashing new slot reaches its fallback. A soft
  watchdog (each CPU checks the others' progress counters and reboots if
  one stalls for N seconds) covers most hangs; a single CPU stuck with
  interrupts masked is only caught by a power cut (which counts as a
  failed try) until real hardware brings a hardware watchdog.
- **The loader is outside A/B** (question 14): on QEMU it is a file
  next to the disk image, on UTM it lives on the EFI partition. It changes
  rarely, holds only the **root public keys**, and is updated only by
  reinstalling or by a separate, careful step later. So **replacing the
  root keys means reinstalling** (or that later loader-update step); the
  three-key, two-signature rule in 3.4 is what keeps one lost or leaked
  root key from forcing it.

#### 3.4 System images and the signed index
- **System image (`.c2sys`, format 1):** a header, a **signed manifest**
  (domain `"C2O-SIG-1 system\0"`, the same 80-byte block as K7): version,
  serial, device, keys-manifest serial it was signed under, the kernel's
  offset/size/SHA-512, the read-only system tree's offset/size, a
  **chunk table** (1 MiB chunks, SHA-512 each: 45 KB of hashes for
  700 MB), the security-floor flag, the **minimum index serial, minimum
  keys serial and build time** this image accepts (so a fresh install or
  a wiped `/data` can't be fed an ancient index); then **the root-signed
  keys manifest it was signed under**, so the loader can check the whole
  chain from the slot alone; then the payload. SHA-512 because K7 and the
  loader already have it (K7 has no SHA-256); the JSON indexes keep their
  `sha256` fields, checked in user space. Chunk hashes let `updated` verify **while
  downloading**, and later let deltas download only changed chunks.
  - v1 (S1-S2): the payload is the kernel with its initfs inside (what
    boots today), so the slot machinery works before an on-disk system
    tree exists.
  - Later (S5): the payload adds a read-only file system image with a
    Merkle tree, checked block by block as it is read (dm-verity idea),
    the root hash in the signed manifest.
- **Keys** (TUF's roles, kept minimal; question 10):
  | Key | Where | Signs | Rotation |
  |---|---|---|---|
  | **Root: three independent keys**, offline, kept apart (Lao) | never online | the **keys manifest** (`"C2O-SIG-1 keys\0"`): which release keys are valid, their roles, a serial; it needs **two of the three** root signatures | one lost or leaked root key can neither block nor forge a keys manifest; replacing root keys themselves needs a loader update or reinstall (3.3) |
  | **Release** (offline, Lao) | Lao's signing machine | system images, packs, `images.json`, `packs.json` | new release key = new keys manifest with a higher serial; the old one is revoked by leaving it out, enforced by the **keys floor** (the loader raises it in the BCB, the kernel and `updated` store it) once a slot signed under the newer manifest is marked successful; no kernel or loader update needed |
  | **Dev** (dev builds only) | `keys/`, gitignored | test images and packs | per checkout |
  The loader and kernel have no trusted clock, so key **expiry** is not
  used; revocation is by serial. Index expiry (freshness) is checked in
  user space only.
  The kernel's K7 keyring becomes: root keys built in, release keys
  accepted only through a root-signed keys manifest (the one the running
  slot was verified with, handed over in the boot info; a newer one may be
  loaded at run time by `bootctl`, checked against the keys floor).
  **K7 changes this needs** (k7's files, by request): new domains
  `system` and `keys` in `c2sig`'s domain list, key roles on keyring
  entries (`root`, `release`, `dev`), threshold verification for the
  keys manifest.
- **Index, schema 2** (website session, after approval):
  - top level: `schema: 2`, `serial` (goes up on every publish),
    `published` and **`expires`** (UTC; `updated` refuses an expired or
    older index), `keys_serial`;
  - each image entry: `serial`, `channel` (`stable`, `beta`, `dev`),
    `kind` (`installer` = today's `.img/.iso/.utm.zip`; `system` = a
    `.c2sys` for `c2o update`), `size`, `sha256`, `key`, `notes` (a short
    change summary, for `c2o update` check), `restart` (always true for
    `system`), `security_floor` (true when it fixes a security bug);
  - each pack entry: `serial`, `api` (module API version), `min_system`
    (lowest system serial that can load it);
  - new R2 keys: `images/<version>/<device>/c2o-<version>-<device>.c2sys`,
    `index/keys.c2keys` (binary keys manifest, parsed by the loader and
    kernel; JSON is parsed only in user space), later
    `chunks/<sha512>` (content-addressed, immutable: fits "files never
    change");
  - the Worker's `/download` page must keep listing only
    `kind: "installer"` entries (it filters on schema 1 today).
- **Serials and channels:** one system serial space across all channels.
  Moving from beta back to stable waits until stable passes the device's
  serial (as other systems do). `security_floor` is only set on a release
  published to every channel, so a beta can never strand a device above
  stable.
- **Freshness (decided by Lao, question 10):** `expires` is **90 days**
  after signing; Lao re-signs the index by hand with the offline release
  key at every release and at least once per 90 days. No online signing
  key (R2-LAYOUT's rule holds); a freeze attack works for at most 90
  days.

#### 3.5 `c2o update` (system side: `updated` + `bootctl`)
Two processes, so the one that parses network input holds no power:
- **`updated`** runs on demand (started by `init` for a check, a timer,
  or a client) as uid `updated` with **no privileges**: HTTP, TLS, JSON,
  signature checks, and it answers the `c2o` command and the Settings app
  over a channel.
- **`bootctl`** is small (no parsers beyond `.c2sys` headers), holds
  `RAW_DISK` for the two slot partitions and the boot-control partition
  only, plus `PACKS`, and offers narrow verbs: `stage` (marks the
  inactive slot `staging`, returns a **write-only handle to that slot
  only**), `switch` (re-verifies the staged slot's signature and every
  chunk itself before setting priority and tries), `healthy` (accepted
  only from `init`), `rollback`, `install_pack`. It **never lowers a
  floor** and raises one only from a manifest it verified itself. A
  compromised `updated` can at worst write garbage into the inactive
  slot, which `switch` refuses.
1. **Check:** fetch `index/keys.c2keys` (if newer), `images.json` and its
   `.sig` (HTTPS once N6 exists); verify the signature over the exact bytes
   before parsing; refuse an older `serial`, an expired index, a
   `keys_serial` older than the one stored; pick the newest `system`
   entry for this device and channel with a serial above the running one.
   Answer (apps request 2): `version`, `serial`, `download_size`, `notes`,
   `restart`, `channel`, `last_check`.
2. **Download and stage:** `bootctl stage` first (3.2 rule 7); stream the
   `.c2sys` with range requests (resumable), check the signed manifest
   first, then each chunk's hash as it arrives, and write chunks through
   `bootctl`'s handle into the **inactive slot** (never the running one,
   never all in RAM). Progress events: bytes, verify, stage. A tampered
   chunk stops the update with nothing switched.
3. **Switch:** `bootctl switch` re-reads and re-verifies the slot, then
   writes the BCB: the new slot `ready`, the higher priority, `tries = 3`,
   `successful = 0`. Ask for a restart (the user's choice; never forced).
4. **Health check after boot** (what counts as booted): `/data` mounted
   writable, every service `init` marks critical running for 30 s without
   a restart, a login prompt or greeter shown, no kernel oops logged.
   Network is **not** required (offline machines must still pass). `init`
   itself judges this and calls `bootctl healthy` (no need to start
   `updated`). If the slot carries `security_floor`, the BCB floor is
   raised to its serial **at this moment, not before**; that makes the old
   slot unbootable on purpose (it has the security bug), so the device has
   one bootable slot until the next update, and `c2o update --status` says
   so.
5. **Fallback:** the loader's tries do it (3.2); the next login and
   `c2o update --status` report "update to X failed to start, back on Y".
   The failed serial is pinned: automatic updates skip it until a newer
   one is published.
6. **`c2o rollback`:** mark the other slot active (priority up) if it holds
   a successful image at or above the floor; restart to finish. The
   version rolled back from is pinned the same way.
7. **Status** (apps request 2): current slot and serial, other slot and
   serial, `rollback_possible`, `channel`, `last_check`, `last_boot`
   (normal, or fallback with the failed serial).
- **Data formats across slots:** the other slot stays a valid rollback
  target until it is **retired**, which happens only when the next update
  starts staging over it. So a release may change `/data` formats only in
  ways the previous release still reads ("expand"); a change the previous
  release can't read is split over two releases, and its second half
  ("contract": dropping the old format) runs when the older slot is
  retired. A fallback or a `c2o rollback` never meets data it cannot
  read. (A `/data` snapshot before migrating would be the alternative once
  the disk lane's file system can snapshot.)
- **Packs across slots:** before switching, `updated` checks every
  installed pack's `api` and `min_system` against the new system; a pack
  that would not load is updated in the same transaction. **Pack sets are
  kept per system serial**: the old slot's pack versions stay on disk,
  pinned to that slot, until it is retired, and a rollback reactivates
  them. The on-disk highest-serial table (3.6) governs new installs; the
  pinned versions are kept, never re-installed, so they don't break it.
- **Threat model, said plainly:** this protects against a hostile network
  or mirror (bad files, old or frozen indexes, mixed versions), and
  against a bad release (fallback). It does **not** protect against
  someone with root or with the disk in hand: they can rewrite the BCB and
  its floor. Hardware-backed rollback storage comes with phase 9.
- **Privacy:** an update check sends nothing but plain HTTP requests: no
  device id, no installed list, no unique headers.

#### 3.6 Pack updates: `hub update`
- The same check over `packs.json` (signature, serial, expiry), then for
  each installed pack with a newer serial whose `api` and `min_system`
  fit: download, verify, **upgrade** (install the new one beside the old,
  switch, remove the old). If the old pack's module is in use, the
  upgrade is staged and applied at the next boot.
- **K7 work this needs** (k7's files, by request): a **streaming install**
  (packs over 4 MiB), the **highest-serial table on disk** (`/data`, so
  anti-rollback survives a reboot), installed packs **reloaded at boot**
  from `/data/packs` (signature checked again, file hashes checked lazily
  on first read), install/remove gated by the `PACKS` privilege, and the
  keyring's keys manifest.
- `hub` (command) and the Hub app share one library and go through
  `updated` (download, checks) and `bootctl install_pack` (the kernel
  call, which checks the pack's signature again itself), so they never
  race (apps request 5).

#### 3.7 Delta updates (later, S5)
Fixed 1 MiB chunks in the signed chunk table give **chunk deltas for
free**: `updated` hashes the running slot's chunks and downloads only the
ones it lacks (from `chunks/<sha512>`). Keeping the system tree's layout
stable between releases (files in a fixed order, aligned to chunks) keeps
most chunks identical. Byte-level patches (`zstd --patch-from`-style,
needs our zstd decoder from the formats phase) only if chunk deltas prove
too coarse. bsdiff is ruled out by its memory use.

#### 3.8 Cost
| Piece | Code | On disk | Resident RAM |
|---|---|---|---|
| `c2o-boot` (QEMU front end) | 2.5-3.5k + shared K7 crypto | ~64 KB, outside the slots | none after boot |
| Kernel: boot info, reboot, panic reboot, soft watchdog, keys manifest | 0.8-1.2k | ~20 KB | none |
| `updated` (unprivileged: HTTP, JSON, checks) | 4-5k | ~150 KB | **0 idle** (on demand); ~8-16 MiB while updating (buffers, TLS, hashing) |
| `bootctl` (privileged helper: BCB, slot writes, pack installs) | 0.8-1.2k | ~40 KB | ~0.3 MiB |
| Second system slot | | 1 GiB of disk | none |

### 4. Kernel prerequisites (all three)
New or sharpened asks; the coordinator numbers and schedules them.
| # | What | Needed by | Owner (proposed) |
|---|---|---|---|
| P1 | **CSPRNG** (`getrandom`-style call, kernel users: TCP ISNs, ports, DNS ids, salts, TLS) seeded from RNDR when present, the timer counter, device timing and the DTB's `rng-seed`; virtio-rng when QEMU offers it; a seed file in `/data` saved at shutdown and mixed in at boot; the call **blocks until first seeded**. HVF on the M3 shows no RNDR (harden's finding), so seeding matters | N1, U0 in kernel, N6 | K10 |
| P2 | **Wall clock** (PL031 RTC) + ns monotonic time + a settable system time (privilege `TIME`) | N3, N6, S2 | K10 |
| P3 | **Fd objects that are not files** (an ops table in the fd table: read/write/ready/close) and **256+ fds** | N1 | K10 (K6's fd table) |
| P4 | **Wait-many** over fds, channels and timers; **deadline timers** with sub-tick resolution (TCP pacing, delayed ACKs, DNS timeouts) | N1 (basic), N2, N3 | K11b |
| P5 | **Channels with handle passing and kernel-attached peer credentials** (uid, groups, privileges, session, app identity) | B1, U2, S2, N3 | K11b |
| P6 | **Credentials + privilege checks** in `struct process`, spawn with credentials, sessions; file owner/mode/append-only checks in the VFS; **process rules** for signal/kill/inspect/debug (2.1) | U1 | U1 (with K10's metadata) |
| P7 | **Threads + futex wait** (services with worker threads; `c2o-tls` in threaded apps) and **signals/process groups** (Ctrl-C to an elevated child) | U3, N3 | K9 |
| P8 | **Persistent disk**: virtio-blk, GPT, a block layer with flush, raw partition devices (`RAW_DISK`), the on-disk file system for `/data` with `rename`, `fsync` (file and directory) with defined crash semantics, and **owner, mode and append-only fields** stored on disk | S1 (kernel side), S2, U2 | disk lane (A) |
| P9 | **Reboot** (PSCI SYSTEM_RESET), **reboot after panic** (release builds), a soft watchdog, the **boot-info page** | S1 | kernel lane (+ `panicqr` for the panic path) |
| P10 | **Service-table entries for sockets** (`S->sock_*`, readiness callbacks) for the nt and darwin modules | N8 | k8's successor |
| P11 | **Kernel SIMD sections** (FP/SIMD save/restore around kernel crypto) | U7, optional checksum/hash speed-ups | kernel lane, later |
| P12 | The virtio core (mmio now, pci with G-utm) | N1, S1's kernel side | G2 / coordinator |
| P13 | **fd mapping at spawn** (give the child chosen handles as fds 0-2; the Windows plan's KP5 item) | U3 (`authd`), B1 | K9, with pipes |
| P14 | **Pseudo-terminals** (the desktop plan needs them for the Terminal app) | U3 tickets bound to a terminal, `admin` inside the Terminal app | desktop plan / K10-K11 |
| P15 | **Secure attention key** in the console line discipline (2.4) | U3 | U3, small edit in K6's tty files by request |

### 5. Interfaces with the `apps` session
Their note (`apps-to-sysplan.md`) asked seven things; the answers:
1. **`admin`**: request = argv + env + cwd + three handles over a channel
   to `authd`; answers `granted`/`denied`/`cancelled`/`not-admin`/
   `locked`/`unavailable`; ticket per login session, 5 minutes, not
   extended; `C2O_EPRIV` for "needs admin". (2.4)
2. **`c2o update`/`rollback`/`status`**: the fields in 3.5, with exactly
   those names (snake_case), stable from S2 on.
3. **`net`**: `netd` answers per interface `name`, `kind`, `state`, `mac`,
   `addresses` (with prefix and origin: dhcp/slaac/static/temporary),
   `gateway`, `dns`, counters (`rx_bytes`, `rx_packets`, `rx_errors`,
   `tx_*`, monotonic since boot) and change events on a waitable channel;
   `net test` = `netd` resolves getc2o.com and fetches `/api/images.json`
   (no signature needed for a reachability test).
4. **`users`**: `authd` messages `list` (name, display name, uid, admin
   flag), `add`, `remove`, `set_password`, `me`; all but `list` and `me`
   need an elevated caller.
5. **`hub` online**: one shared library; installs go through `updated`.
6. **Settings store**: apps owns the store; this plan writes the schemas
   for network, users, updates and privacy, and keys marked `admin: true`
   are written only by an elevated writer (the store's writer service
   checks the peer credentials, P5).
7. **Logs**: one record shape (theirs) for every service here; `authd`
   additionally hash-chains its audit file (2.5).

### 6. Base pieces all three need
- **B1: `init` and services.** Today `/bin/sh` is init. `init` (pid 1)
  reads service files from `/system/services/`, starts `authd`, `netd`,
  `bootctl`, the console `login` and on-demand `updated`; restarts failed
  services with back-off; knows which are critical and runs the health
  check itself (3.5: it calls `bootctl healthy`); registers each
  service's channel under a root-owned name;
  reaps orphans; shuts down in order; runs first-boot setup. Each service
  runs with its own uid and privilege set.

---

## Milestones
Sizes as in the Windows plan: **S** < 1k lines, **M** 1-3k, **L** 3-8k,
**XL** more (our code, tests excluded). Every milestone ends with STATUS.md
rule 6's definition of done (host tests, boot cases, a Sonnet high review,
Opus for crypto and the kernel stack, mutation checks on a scratch copy,
docs) and reports code, disk and RAM. "Now" means it needs no kernel work
that isn't on dev.

| # | Milestone | Depends on | Tests | Size | When |
|---|---|---|---|---|---|
| **N0** | **Net core on the host:** packet buffers, Ethernet/ARP, IPv4, ICMP, UDP, checksums, routing table; `netsim` (two stacks over a simulated link with loss, duplication, reordering, delay, bandwidth and MTU, deterministic seeds); pcap output | none | 300,000 mutated frames under ASan/UBSan; pcap files decoded by `tcpdump -vv` as an independent checker (checksums, fields) | M | **now** |
| **N1** | **First packets:** virtio core use + virtio-net (mmio), interface layer, loopback, the N0 core in the kernel, UDP and ICMP sockets as fds (blocking and non-blocking; wait-many comes with K11b and is wired in N3), native socket calls including the configuration calls | N0, P1, P3, P12 | boot: DHCP-free static setup on `-netdev user` (10.0.2.15), ARP for 10.0.2.2, UDP echo with a host Python server, ping a second C2O guest over `-netdev dgram` with QEMU's `filter-dump` pcap checked by `tcpdump`; every page back | M | after P1/P3/P12 |
| **N2** | **TCP** (RFC 9293, 7323, SACK + RACK-TLP, RTO, CUBIC + PRR, ECN, RFC 6528/5961, PMTU), in the core | N1 (kernel part), N0 (host part starts now) | host: `netsim` transfers byte-exact under every impairment; every state incl. simultaneous open/close and TIME-WAIT; blind RST/SYN tests; 1,000,000 fuzzed segments at listening and established sockets; boot: 1 GiB through slirp to a host sink (SHA-256 checked) and guest↔guest; **baseline throughput table** | L | host part **now** |
| **N3** | **`netd` and names:** DHCPv4, the DNS stub listener + cache, `libc2o-net` resolver (Happy Eyeballs v2), hosts file, SNTP + time floor, interface info and events (apps' `net`), local sockets | N2, B1, P2, P5 | host: DHCP and DNS against recorded and fuzzed answers; boot: DHCP from slirp, names from a host test DNS server (hermetic, no internet) | M | after K10, K11b |
| **N4** | **IPv6:** ND, SLAAC (RFC 4862/9762, 7217, 8981), ICMPv6, RDNSS/DNSSL, DHCPv6 stateless (RFC 9915), address selection | N3 | `netsim` v6 cases; boot on slirp with IPv6 on | M | after N3 |
| **N5** | **Speed:** offloads (CSUM, TSO/GSO, MRG_RXBUF), `EVENT_IDX`, poll budget, page pool, receive coalescing, batch calls, `MQ` + per-CPU queues; N5b: completion ring | N2 | the targets in 1.8 on this Mac, cycles per byte; no regression in `netsim` | M (+M for N5b) | after N2 |
| **N6** | **`c2o-tls` + `c2o-http`:** a) crypto (X25519, ML-KEM-768, AES-GCM with AES/PMULL, ChaCha20-Poly1305, SHA-256/384, HKDF, ECDSA P-256/384 and RSA verify), b) TLS 1.3 client + X.509 + root store + HTTP/1.1, c) server mode, d) TLS 1.2 client (ECDHE + AEAD only) | a/b: none (host); live use after N2 | Wycheproof; RFC 9846 and RFC 10024 vectors; interop with OpenSSL/BoringSSL/Mbed TLS servers on the host; path-validation suite; fuzzing; constant-time checks; Opus review | XL | **now** (host) |
| **N7** | **Firewall + encrypted DNS + NTS:** stateful filter, default policy, per-app hook; DoT/DoH with DDR/DNR; NTS | N3, N6 | rule matrix on `netsim`; unsolicited inbound dropped; RFC 4890 types pass | M | after N3 + N6 |
| **N8** | **Personality sockets (system side):** `S->sock_*` entries, readiness callbacks, credential and fd passing on local sockets; the tracks build Darwin/Linux/NT on them | N3, P10 | a test module using every entry | S | with M3+/W5+ |
| **N9** | **Real NICs:** virtio-net-pci (UTM, with G-utm), USB CDC-NCM/ECM (after xHCI), `igb`/`e1000e` (QEMU-testable); Wi-Fi with phase 9 | N5, G-utm | per driver | L each | later |
| **U0** | **`c2o-auth` on the host:** BLAKE2b, Argon2id, PHC strings, user-db parser, audit record + hash chain | none | RFC 7693 and RFC 9106 vectors; cross-checks against a reference implementation on the host; fuzzed parsers; timing of the chosen parameters on the M3 | S | **now** |
| **U1** | **Credentials and file permissions** (kernel): uid/gid/groups/privileges/session per process, spawn with credentials, VFS owner/mode/append-only checks, `C2O_EPRIV`, `getcred` | K10 metadata | host: a permission model checked against 200,000 random operations (like K6's VFS model); boot: a permission matrix as two users | M | after K10 |
| **B1** | **`init` + service manager** | K9, P5, U1 | boot: services started, killed and restarted; ordered shutdown | M | after K9, K11b |
| **U2** | **`authd` + login:** TTY login, sessions, user db on disk, `users` (system side), first-boot setup, throttling | U0, U1, B1, P8 | boot: scripted logins over the serial line, wrong-password delays (with a test clock), lock after 100 | M | after B1 + disk |
| **U3** | **`admin`:** tickets, scrubbed environment, handle passing, `admin shell`, audit log with the append-only flag | U2, P7 | boot: elevate, ticket expiry, `--forget`, refused for non-admins, audit chain verified, tamper attempts (truncate, rewrite, chmod) refused while running | M | after U2 |
| **U4** | **Privileges everywhere:** packs (`PACKS`), network admin, update, time, power, raw disk; each service runs least-privileged | U3, S3, N3 | boot: each privileged call refused without its privilege | S | after U3 |
| **U5** | **Graphical login and lock** (system side of the desktop plan's G13): greeter and lock-screen messages, secure prompt for `admin` in the desktop, per-session devices | U3, G9 | with G13 | S | with G13 |
| **U6** | **App permissions:** identity in credentials, file picker hand-off, device brokers, grants store, per-app network rules | U5, N7, K11b | per broker | L | later (decide first) |
| **U7** | **Home encryption:** per-user keys, key slots, AES-256-XTS with kernel SIMD sections (P11) | U2, P11 | known-answer tests, key-slot changes, crash during re-key | L | later |
| **S0** | **Formats and the slot state machine on the host:** `.c2sys`, BCB, keys manifest, index schema 2 parser; `tools/mksys.py`, `tools/mkdisk.py` (GPT + BCB + slots + data) | none | exhaustive BCB model (every state × event × crash point); 300,000 fuzzed `.c2sys`/keys/index inputs under ASan; signatures with throw-away keys | M | **now** |
| **S1** | **`c2o-boot` (QEMU front end) + kernel side:** slot choice, tries, signature and keys-manifest check, DTB move, boot info, reboot, panic reboot, soft watchdog | S0, P9; a disk image from `mkdisk.py` (the loader's own polled virtio-blk needs nothing from the disk lane) | boot: A boots; B with tries counts down; a corrupt kernel in B is marked bad and A boots; both slots bad → recovery message; a torn BCB copy uses the other; a crash loop in a successful slot yields; EL1/EL2; 512 MiB and 4 GiB RAM (DTB placement); **HVF on the M3** (cache maintenance after the copy) | M | **now** (loader); kernel side by request |
| **S2** | **`updated` + `bootctl` + `c2o update`/`rollback`/`status`** against a local test server | S1, N3, U1, B1, P8 | the update kill tests below | L | after N3 + disk |
| **S3** | **`hub update`:** streaming install, serials on disk, packs reloaded at boot, upgrade/staging, pack sets per system serial | S2, K7 files by request | boot: upgrade in use (staged), API mismatch caught before switching, serial survives reboot | M | after S2 |
| **S4** | **Key hierarchy:** keys manifest in the loader and kernel keyring, rotation and revocation drills | S2 | rotate the release key; revoke a key; an old system still trusting only root accepts the new key | M | after S2 |
| **S5** | **Verified system tree + chunk deltas:** read-only image with a Merkle tree checked on read, chunk-level downloads from `chunks/` | S4, disk lane's file system | a flipped block in `/system` fails the read; delta downloads only changed chunks | L | later |
| **S6** | **UEFI front end** for UTM/EDK2 (PE/COFF via the W0 kit, block I/O protocol); channels (stable/beta/dev) | S1 | boot under EDK2 in QEMU, then UTM by hand | M | after S2 |

**Update kill tests (S2), all on QEMU with a disk image and a local test
server on the host (reached as 10.0.2.2 through `-netdev user`), never the
internet:** `upd-switch` (install B, reboot, B marked successful),
`upd-fallback-panic` (B's kernel panics before the health check → three
tries → A boots and reports the failure), `upd-fallback-hang` (B hangs;
the harness kills QEMU after a timeout three times: a power cut),
`upd-powercut` (QEMU killed at 50 random moments during download, slot
write and BCB write, with a block shim that drops writes not yet flushed:
A always boots, a later retry completes), `upd-garbage` (a stand-in for a
compromised `updated` writes junk into the staged slot: `bootctl switch`
refuses), `upd-crashloop` (a successful slot that then panics three boots
in a row yields to the other),
`upd-tamper` (one chunk flipped on the server: refused, nothing switched),
`upd-replay` (an older index serial), `upd-expired`, `upd-wrong-device`,
`upd-wrong-key`, `upd-rollback` (`c2o rollback` to A), `upd-floor` (a
security-floor release blocks rolling back below it), `upd-data-compat`
(B migrates `/data` only after its mark; a fallback to A still reads it).

### Order and what runs in parallel
- **Now, beside K8/K9/K10 (host-only or loader-only, no kernel files):**
  N0, N2's host part, N6 (the biggest, so start early), U0, S0, S1's
  loader. Five independent lanes; one heavy build at a time on the Mac
  (rule 3).
- **After K10 (CSPRNG, clock, fd objects, metadata) + the virtio core:**
  N1 → N2 (kernel) ; U1.
- **After K9 + K11b + the disk lane:** B1 → U2 → U3 ; N3 → N4, N5, N7 ;
  S1's kernel side → S2 → S3, S4 → U4.
- **Later:** N8 (with the tracks' M3+/W5+), N9, U5 (with G13), U6, U7, S5,
  S6.
- **Critical path to a working `c2o update` in QEMU:** S0 → S1 →
  (K10 + virtio core) N1 → N2 and U1 → (K9 + K11b + disk) B1 → N3 → S2. Over the
  internet from getc2o.com it also needs N6 (HTTPS) and the website's
  schema 2.
- **Critical path to `admin`:** U0 → (K10) U1 → (K9 + K11b + disk) B1 →
  U2 → U3.

### Totals (estimates; each milestone measures)
| | Code | Image | Resident RAM (idle) |
|---|---|---|---|
| Network (N0-N7) | ~30-40k lines | ~1.2 MB | ~4-6 MiB |
| Users (U0-U4) | ~7-9k lines | ~0.25 MB | ~1 MiB (+64 MiB peak per login check) |
| Updates (S0-S4) + B1 | ~10-13k lines | ~0.3 MB (+ loader outside) | ~0.5 MiB (`updated` on demand) |
| **All** | **~50-60k lines** | **~2 MB of 700 MB** | **~6-8 MiB of 200 MB** |
Disk: the second system slot (1 GiB) on installed systems.

## Questions (all decided)
Lao asked (2026-12-01) that this session decide what it can and ask only
what it can't. Questions 1-9 and 11-15 decided by `sysplan`, 2026-12-01; question 10 answered by Lao (listed last):
1. **TLS:** our own `c2o-tls` (1.5). Mbed TLS and OpenSSL stay host-side
   test oracles only.
2. **TLS 1.2 client:** yes, later, ECDHE + AEAD suites only, as N6d after
   the TLS 1.3 client; needed for foreign programs and older servers.
3. **DNS default:** the network's resolver, upgraded to encrypted when the
   network advertises it (DDR/DNR); a DoH/DoT provider is an opt-in
   setting; **no** third-party resolver by default.
4. **Firewall default:** drop unsolicited inbound, allow outbound, the RFC
   4890 ICMPv6 types open (1.6).
5. **Benchmarks:** `-netdev user` and guest↔guest (`stream`/`dgram`) only;
   nothing runs QEMU with `sudo`. `vmnet-shared` stays an optional by-hand
   check if a test can't do without it.
6. **No root login, no setuid bits ever:** root only through `admin`.
7. **`admin` ticket:** 5 minutes per (session, terminal), not extended by
   use, dropped on lock, logout and `admin --forget` (2.4).
8. **Password minimum:** 8 characters, maximum at least 64, no
   composition rules, no forced changes, a blocklist of common and
   breached passwords. NIST's 15 is for password-only access to remote
   services; a desktop login with throttling and (later) disk encryption
   tied to it is the common 8-character case.
9. **App permissions:** classic user rights for now; the sandbox design
   (U6) is decided when U5 is near, with its own brief.
11. **Disk:** two 1 GiB system slots on installed systems.
12. **No plain HTTP** from getc2o.com: until `c2o-tls` lands, updates are
    tested only against a local mirror.
13. **`c2o rollback`:** allowed to any successful older slot, except below
    a security floor raised by releases marked as security fixes.
14. **The loader** is updated only by reinstalling for now; a safe loader
    update step is planned with S6.
15. **Automatic updates:** check once a day and download in the
    background; install only when the user restarts and says yes; a
    setting turns background downloads off. Checks send no device id.

10. **Update signing (Lao, 2026-12-01: "longer period by hand"):** keys
    stay fully offline (R2-LAYOUT's rule holds): three offline root keys
    (any two sign the keys manifest; replacing root keys means
    reinstalling) and an offline release key. The index **expires after
    90 days** and Lao re-signs it by hand, at every release and at least
    once per 90 days. The trade-off accepted: a freeze attack (serving an
    old but valid index) works for at most 90 days. If the index lapses,
    `c2o update` says "the update list has expired" and installs nothing
    until it is re-signed. A reminder: the website session may show the
    current index's expiry date on the download page, and `tools/mksys.py
    sign-index` prints it.

## Checklist (approved 2026-12-01)
- [ ] Coordinator numbers the kernel prerequisites P1-P15 into K10, K11b,
      the disk lane, the kernel lane, and assigns the virtio core.
- [ ] Website session: index schema 2 and the new R2 keys (3.4).
- [ ] k7's files: streaming install, serials on disk, reload at boot,
      `PACKS` privilege, keys manifest, `system`/`keys` domains, key
      roles, threshold verification (3.4, 3.6).
- [ ] `apps` session: interfaces in section 5 confirmed.
- [ ] Start N0, N6, U0, S0 and S1's loader in parallel (separate
      sessions, separate new files).
- [ ] `research/README.md` lists this brief (coordinator's file).
