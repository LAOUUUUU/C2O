# External research: TCP/IP stack and virtio-net first driver

Gathered 2026-12-01 by a research agent.

Scope: specs, RFCs, official docs and design write-ups only. No Linux, BSD, lwIP or other stack source was read or quoted. Anything not confirmed from a fetched or search-snippet source is marked **unconfirmed**. Search snippets were used where a full page was not fetched; this is noted per item.

---

## 1. virtio-net

- **VIRTIO spec versions seen:** v1.0, v1.1, v1.2 and v1.3 are all published on the OASIS docs site. The v1.3 HTML page is dated 06 October 2023 and is labelled "Committee Specification Draft 01". Whether a later, approved v1.3 exists is **unconfirmed**; check the OASIS TC page before pinning a version.
  - https://docs.oasis-open.org/virtio/virtio/v1.3/virtio-v1.3.html (WebFetch, 2026-12-01)
  - https://docs.oasis-open.org/virtio/virtio/v1.2/virtio-v1.2.html (search result)
  - https://www.oasis-open.org/apps/org/workgroup/virtio/ (search result)
- **Network device section location:** the v1.3 HTML table of contents lists the network device as section 5.1 with subsections 5.1.1 Device ID, 5.1.2 Virtqueues, 5.1.3 Feature bits, 5.1.4 Device configuration layout, 5.1.5 Device Initialization, 5.1.6 Device Operation. The fetch cut off before section 5 (the page is about 334,500 characters; only the first 100,000 were read), so the normative bit definitions are **unconfirmed** from the fetched text.
  - https://docs.oasis-open.org/virtio/virtio/v1.3/virtio-v1.3.html
- **Working source:** the spec is built from TeX sources; a January 2023 commit moved the network device text into its own file (device-types/virtio-network/device.tex). Source repo is referenced from the TC page.
  - https://www.oasis-open.org/archives/virtio-dev/202301/msg00103.html (search snippet, commit message not read)
- **Feature bits (from search snippet of the OASIS draft, not the full spec text):**
  - VIRTIO_NET_F_GUEST_CSUM: driver handles packets with partial checksum (bit 1 per snippet). Snippet says GUEST_TSO4 and GUEST_TSO6 each require GUEST_CSUM.
  - VIRTIO_NET_F_MRG_RXBUF: lets the driver merge receive buffers (bit 15 per snippet). **Wording conflict:** the OASIS draft wording and the Linux UAPI header wording disagree about which side holds the capability. Check the normative text before relying on either.
  - VIRTIO_NET_F_MAC, CSUM, HOST_TSO4/6, MQ, STATUS, CTRL_VQ: named in the scope; bit numbers and semantics **unconfirmed** from fetched text.
  - Packed ring (VIRTIO_F_RING_PACKED), EVENT_IDX, notification data: **unconfirmed** in this pass.
  - https://lists.oasis-open.org/archives/virtio-dev/202301/msg00003.html (search snippet)
  - https://docs.nvidia.com/networking/display/bluefieldvirtionetv190/virtio-net+feature+bits (search snippet; vendor doc, cites VIRTIO 1.2 for full definitions)
- **virtio_net_hdr layout:** the Linux UAPI header (read only as a search snippet, not as code to reuse) has fields flags, gso_type, hdr_len, gso_size, csum_start, csum_offset, and a variant with num_buffers for merged RX buffers. Flag names are VIRTIO_NET_HDR_F_* and gso type names are VIRTIO_NET_HDR_GSO_*.
  - **Header size: unconfirmed.** General knowledge suggests 10 bytes for the base header and 12 bytes with num_buffers, but this must be checked against the spec's header section before use. Do not hard-code without confirming.
  - https://lists.oasis-open.org/archives/virtio-dev/202301/msg00003.html (search snippet)
- **Receive buffer rules, notification data, packed ring rules:** **unconfirmed**; needs the spec's Virtqueues and Device Operation subsections (5.1.2, 5.1.6).
- **virtio-mmio vs virtio-pci:** not researched in depth in this pass. **Unconfirmed** beyond the brief: QEMU `virt` machine exposes virtio-mmio, and UTM attaches devices over PCI. Verify with QEMU docs before design.
- **What QEMU offers with `-netdev user` and `-netdev vmnet-shared`:** not confirmed. Feature offers should be probed at runtime from the device's feature register on the actual QEMU build, not assumed.

## 2. QEMU networking on macOS

- **Slirp / `-netdev user` (libslirp):**
  - Throughput: no clean published Mbit/s table found. One 2022 mailing-list thread reports 15-30 MB/s on a Windows host with libslirp; treat as anecdotal (single setup). A passt benchmark script exists that compares `-net user` (slirp) against passt and pasta with 60-second iperf3 runs; its numbers were not retrieved.
    - https://lists.nongnu.org/archive/html/qemu-discuss/2022-04/msg00019.html (search snippet)
    - https://patchew.org/QEMU/20250618083930.451313-1-lvivier@redhat.com (search snippet)
  - Port forwarding: `hostfwd` is the documented libslirp option; exact syntax **unconfirmed** in this pass (check QEMU `qemu-options` for the installed version).
- **`-netdev vmnet-shared` / `vmnet-bridged`:**
  - Added by a vmnet.framework backend series from Vladislav Yaroshchuk (patch series 2021-2022). The QAPI version tag was changed to 7.1 during review, which suggests first release in QEMU 7.1. **Likely, not confirmed** against a release note.
    - https://lore.kernel.org/qemu-devel/?q=vmnet-shared (vmnet.framework backend series, January 2022) (search snippet)
    - https://qemu.googlesource.com/qemu/+/07b2c8e034d80ff92e202405c494d2ff80fcf848/net/vmnet-shared.c (search snippet)
  - Behaviour per snippets: shared mode gives NAT to the outside network, guest-to-guest traffic, and a macOS-provided DHCP server with configurable subnet and range. Host-only mode gives no internet access.
  - Requirements per series: macOS 11 API (not usable on Catalina 10.15); some options gated on macOS 11.0. The series notes early builds required root, i.e. running QEMU with sudo or a suitable entitlement. **Current entitlement requirement: unconfirmed** (check Apple's vmnet documentation).
    - https://developer.apple.com/documentation/vmnet.md (search snippet, Apple doc, not fetched)
- **passt / pasta:**
  - QEMU added a `passt` netdev backend in mid-2025 (patch series June-July 2025). It launches the passt helper itself with `-nic passt` (per patch cover letters).
    - https://patchew.org/QEMU/20250714053423.10415-1-jasowang@redhat.com/20250714053423.10415-13-jasowang@redhat.com (search snippet)
  - Man page says passt works with QEMU 7.2 and later, with a qrap wrapper for older QEMU.
    - https://man.archlinux.org/man/passt.1.en (search snippet)
  - Red Hat plans passt/pasta as default userspace networking in RHEL 10, replacing libslirp.
    - https://issues.redhat.com/browse/RHEL-45241 (search snippet)
  - **macOS support of passt/pasta: unconfirmed.** Every result is Linux-oriented. Do not plan on it for macOS without checking passt.top.
- **UTM "Shared Network":** the UTM docs page found covers Emulated VLAN (userspace, traffic appears to come from the UTM process). The Shared Network section was not retrieved. Blog and mailing-list sources say UTM's shared mode resembles QEMU's vmnet-shared (NAT plus macOS DHCP). **Mapping to vmnet-shared: likely, not confirmed.** A UTM issue reports QEMU failing to start with a custom guest subnet under Shared Network advanced settings.
  - https://docs.getutm.app/settings-qemu/devices/network/network (search snippet)
  - https://github.com/utmapp/UTM/issues/5128 (search snippet)
- **Published virtio-net throughput under QEMU+HVF on Apple Silicon:** none found in this pass. **Unconfirmed / no source.**

## 3. TCP RFCs

- **RFC 9293, Transmission Control Protocol (TCP), August 2022.** STD 7, Standards Track, by W. Eddy. Obsoletes RFC 793, 879, 2873, 6093, 6429, 6528, 6691. Updates RFC 1011, 1122, 5961. Describes the basic functionality expected in modern TCP and is the baseline "minimum modern TCP".
  - https://www.rfc-editor.org/rfc/rfc9293.html (search results; date and metadata from snippets)
  - https://www.rfc-editor.org/errata/rfc9293 (errata page exists; some reports still pending)
- **RFC 7323, TCP Extensions for High Performance (window scale, timestamps):** **unconfirmed in this pass.** Needed; check RFC Editor.
- **RFC 2018, TCP Selective Acknowledgment Options:** **unconfirmed in this pass.**
- **RFC 6675, A Conservative SACK-based Loss Recovery Algorithm for TCP:** named in RFC 8985's text as a SACK-based algorithm; no dedicated page retrieved. **Title and date unconfirmed.**
- **RFC 8985, The RACK-TLP Loss Detection Algorithm for TCP, February 2021.** Standards Track, Google authors (Cheng, Cardwell, Dukkipati, Jha). Recommended alternative to duplicate-ACK counting.
  - https://www.rfc-editor.org/rfc/rfc8985.html
- **RFC 6298 (RTO computation), RFC 5681 (congestion control), RFC 6937 (PRR), RFC 3168 (ECN):** titles and dates **unconfirmed in this pass**. RFC 9293 updates the control-bit handling from RFC 3168. RFC 5681 is updated by RFC 9438.
- **RFC 9438, CUBIC for Fast and Long-Distance Networks, August 2023.** Proposed Standard by L. Xu, S. Ha, I. Rhee, V. Goel, L. Eggert (editor). Obsoletes RFC 8312, updates RFC 5681. CUBIC is the default in Linux, Windows and Apple stacks (per the RFC's own text as summarised by the search snippet).
  - https://www.rfc-editor.org/rfc/rfc9438.html
- **BBR:** the IETF CCWG draft is `draft-ietf-ccwg-bbr`. Versions seen: -00 (October 2024), -04 (October 2025), -05 (March 2026), -06 (July 2026, expires 7 January 2027 per its header). The -00 abstract says the document specifies BBRv3. It is still an Internet-Draft, not an RFC. Treat BBR as experimental for this OS.
  - https://datatracker.ietf.org/doc/draft-ietf-ccwg-bbr/ (search results; -06 seen in search results only)
- **RFC 6528 (ISN generation):** obsoleted by RFC 9293 (per RFC 9293 metadata). Use RFC 9293's guidance; the RFC 6528 mechanism text itself is **unconfirmed here**.
- **RFC 5961 (blind-attack mitigation):** updated by RFC 9293 (SYN-RECEIVED reset clarification). Mechanism text **unconfirmed here**.
- **RFC 7413 (TCP Fast Open):** **unconfirmed in this pass**; worth deciding after the base stack works. Not required by RFC 9293.
- **RFC 8899 (Packetization Layer PMTUD), RFC 4821 (PLPMTUD), RFC 1191 (PMTUD for IPv4):** titles and dates **unconfirmed in this pass**.
- **Nagle (RFC 896) and delayed ACK (RFC 1122 / RFC 9293 guidance):** **unconfirmed in this pass** for exact text.
- **Roadmap:** RFC 7414 (A Roadmap for TCP Specification Documents) was named in the brief; **unconfirmed in this pass**, not fetched.

## 4. IP layer

- RFC 791 (IPv4), RFC 792 (ICMP), RFC 826 (ARP), RFC 4443 (ICMPv6), RFC 4291 (IPv6 addressing), RFC 8200 (IPv6), RFC 6724 (address selection), RFC 8900 (IP fragmentation considered fragile), RFC 1071 (Internet checksum): **titles and numbers unconfirmed in this pass**; all need one RFC Editor check each before citing.
- **Happy Eyeballs:** RFC 8305 (HEv2) is the published version. The successor is **draft-ietf-happy-happyeyeballs-v3** ("Happy Eyeballs Version 3: Better Connectivity Using Concurrency"), a HAPPY WG Internet-Draft, not an RFC. It adds SVCB/HTTPS record support. Revisions seen: -00 (earlier individual draft, February 2025 as draft-pauly), -01 (July 2025), -03 (March 2026), -04 (dated July 2026 in snippet). Current revision and status: check Datatracker.
  - https://datatracker.ietf.org/doc/draft-ietf-happy-happyeyeballs-v3/ (search results)
- Checksum: RFC 9293 covers the TCP checksum; the Internet checksum definition is RFC 1071 (**unconfirmed here**).

## 5. Performance designs (ideas, not code)

- **Van Jacobson, "network channels" (2006):** presented at linux.conf.au 2006 and in the kernel summit slides dated January 2006. Idea: lock-free per-channel packet queues, TCP processing closer to the application. A 2006 blog post reports up to 6x faster TCP processing on an SMP box (secondary source; not verified against the talk).
  - https://kernel.org/doc/ols/2006/slides/lwn/mgp00027.txt (search snippet)
  - https://www.fi.muni.cz/~kas/blog/index.cgi/computers/network-channels.html (secondary)
- **netmap (Rizzo, USENIX ATC 2012):** Best Paper; pages 101-112; a single 900 MHz core can handle 14.88 Mpps per the paper. Implemented on FreeBSD and Linux for several 1-10 Gbit/s NICs. Relevant as a model for raw-ring, zero-copy packet I/O.
  - https://www.usenix.org/conference/atc12/technical-sessions/presentation/rizzo (search results)
  - https://people.eecs.berkeley.edu/~sylvia/cs268-2016/papers/netmap-atc12.pdf (paper copy)
- **io_uring zero-copy receive (ZC Rx):** merged in Linux 6.15 via the `for-6.15/io_uring-rx-zc` pull. Shares netdev core with devmem TCP. Requires header/data split (headers to kernel memory, payloads to user memory) and flow steering configured by the user. Later kernels (6.19 per one paper) add a syscall-based API; **the 6.19 detail is from one paper line, unconfirmed**. Zero-copy send status for 2024-2025: **unconfirmed in this pass**.
  - https://docs.kernel.org/6.15/networking/iou-zcrx.html
  - https://netdevconf.info/0x1A/docs/netdev-0x1a-paper41-talk-paper.pdf
- **Fuchsia netstack3:** Rust, split into a platform-agnostic "core" crate and a Fuchsia "bindings" crate. Design tenets live in src/connectivity/network/netstack3/docs. **License: unconfirmed in this pass** (check the Fuchsia root LICENSE and file headers).
  - https://fuchsia.dev/docs/contribute/roadmap/2021/netstack3
  - https://fuchsia.googlesource.com/fuchsia/+/main/src/connectivity/network/netstack3/docs/ (directory listing)
- **GRO/GSO/TSO batching, checksum offload:** the virtio-net offloads above (GSO/TSO, GUEST_CSUM) are the virtio-side equivalent. Design-level only; no further source gathered.
- **Published throughput for own stacks (smoltcp, netstack3):** none found in this pass. **Unconfirmed / no source.**
- **mTCP / Seastar per-core designs:** not researched in this pass. **Unconfirmed.**

## 6. Small stacks for scope reference

- **lwIP:** BSD-family licence (ST doc says BSD 3-Clause; Wikipedia says Modified BSD). Features per lwIP README (search snippet): TCP with congestion control, RTT estimation, fast retransmit/recovery, and sending SACKs. Window scaling: **unconfirmed**. Size: no line count found; a project states it targets about 40 KB of code ROM (secondary, vendor-specific).
  - https://fuchsia.googlesource.com/third_party/lwip/+/refs/heads/main/README (search snippet; Fuchsia's vendored copy, README only)
  - https://dev.st.com/stm32cube-docs/mw-lwip/2.0.0/en/overview.html
- **smoltcp:** 0BSD licence (README and LICENSE-0BSD.txt; earlier releases were MIT/Apache-2.0 for 0.1.0, 0BSD from 0.2.0). Window scaling: older READMEs say not supported (0.3.0); 0.11.0 README says negotiated. SACK: no current README statement found, **unconfirmed**. IPv4 and IPv6 both supported via `proto-ipv4` and `proto-ipv6` features; latest docs.rs snippet (0.13.1) also mentions 6LoWPAN.
  - https://docs.rs/crate/smoltcp/latest (search snippet)
  - https://docs.rs/crate/smoltcp/0.11.0 (search snippet)
- **picoTCP:** status and licence **unconfirmed in this pass**.
- **Fuchsia netstack3:** see section 5; licence **unconfirmed**.
- **gVisor netstack:** licence (Apache-2.0 is expected) **unconfirmed in this pass**.

---

## Open items for the next pass

1. Fetch the normative virtio 1.3 section 5.1 (feature bits, virtio_net_hdr size, virtqueue rules) with WebFetch offset 100000 onward.
2. Confirm each RFC title and date on rfc-editor.org: 7323, 2018, 6675, 6298, 5681, 6937, 3168, 5961, 6528, 7413, 8899, 4821, 1191, 791, 792, 826, 4443, 4291, 8200, 6724, 8900, 1071, 7414.
3. Check QEMU release notes for vmnet-shared (expected 7.1) and passt backend version; check Apple vmnet entitlement requirement.
4. Check UTM Shared Network docs section directly.
5. Find published throughput for smoltcp or netstack3 and for libslirp (passt benchmark script).
6. Check Fuchsia and picoTCP licences from their repositories.

## Sources

| Source | URL | What it gave |
|---|---|---|
| OASIS VIRTIO v1.3 CSD01 (fetched) | https://docs.oasis-open.org/virtio/virtio/v1.3/virtio-v1.3.html | Date 06 Oct 2023, CSD01; net device TOC (5.1.1-5.1.6); body not read past 100k chars |
| OASIS VIRTIO v1.2 | https://docs.oasis-open.org/virtio/virtio/v1.2/virtio-v1.2.html | Exists (search only) |
| OASIS virtio-dev list, 2023-01 | https://lists.oasis-open.org/archives/virtio-dev/202301/msg00003.html | Feature bit snippets: GUEST_CSUM, MRG_RXBUF, GUEST_TSO dependency |
| OASIS virtio-dev list, 2023-01 commit | https://www.oasis-open.org/archives/virtio-dev/202301/msg00103.html | Net device text moved to own source file |
| NVIDIA BlueField virtio-net feature bits | https://docs.nvidia.com/networking/display/bluefieldvirtionetv190/virtio-net+feature+bits | Vendor feature list, points to VIRTIO 1.2 |
| QEMU vmnet-shared source (snippet only) | https://qemu.googlesource.com/qemu/+/07b2c8e034d80ff92e202405c494d2ff80fcf848/net/vmnet-shared.c | Backend exists; shared mode NAT and DHCP |
| vmnet backend patch series (Yaroshchuk) | https://lore.kernel.org/qemu-devel/?q=vmnet-shared (vmnet.framework backend series, January 2022) | Origin of vmnet backend; QAPI 7.1 tag; root and macOS 11 notes |
| Apple vmnet docs (snippet) | https://developer.apple.com/documentation/vmnet.md | Framework modes; not fetched |
| QEMU passt backend patch (2025) | https://patchew.org/QEMU/20250714053423.10415-1-jasowang@redhat.com/20250714053423.10415-13-jasowang@redhat.com | passt netdev backend, -nic passt |
| passt man page (Arch) | https://man.archlinux.org/man/passt.1.en | passt needs QEMU 7.2+ (qrap for older) |
| Red Hat RHEL-45241 | https://issues.redhat.com/browse/RHEL-45241 | passt/pasta planned to replace libslirp in RHEL 10 |
| qemu-discuss 2022-04 (slirp speed) | https://lists.nongnu.org/archive/html/qemu-discuss/2022-04/msg00019.html | Anecdotal 15-30 MB/s with libslirp |
| UTM network docs (snippet) | https://docs.getutm.app/settings-qemu/devices/network/network | Emulated VLAN described; Shared Network section not retrieved |
| UTM issue 5128 (snippet) | https://github.com/utmapp/UTM/issues/5128 | Shared Network subnet startup issue |
| RFC 9293 | https://www.rfc-editor.org/rfc/rfc9293.html | TCP STD 7, Aug 2022, obsoletes 6528, updates 5961 |
| RFC 9293 errata | https://www.rfc-editor.org/errata/rfc9293 | Pending errata |
| RFC 8985 | https://www.rfc-editor.org/rfc/rfc8985.html | RACK-TLP, Feb 2021 |
| RFC 9438 | https://www.rfc-editor.org/rfc/rfc9438.html | CUBIC, Aug 2023, obsoletes 8312, updates 5681 |
| draft-ietf-ccwg-bbr (Datatracker) | https://datatracker.ietf.org/doc/draft-ietf-ccwg-bbr/ | -00 Oct 2024 to -06 Jul 2026 (search snippets) |
| draft-ietf-happy-happyeyeballs-v3 | https://datatracker.ietf.org/doc/draft-ietf-happy-happyeyeballs-v3/ | HEv3 draft, SVCB support, -01 to -04 seen |
| io_uring ZC Rx (kernel 6.15 docs) | https://docs.kernel.org/6.15/networking/iou-zcrx.html | Merged in 6.15; header/data split and flow steering needed |
| netdev 0x1A paper 41 | https://netdevconf.info/0x1A/docs/netdev-0x1a-paper41-talk-paper.pdf | ZC Rx evolution; 6.19 syscall API (one line only) |
| netmap ATC 2012 | https://www.usenix.org/conference/atc12/technical-sessions/presentation/rizzo | Best Paper, pp. 101-112, 14.88 Mpps at 900 MHz |
| Van Jacobson net channels slides | https://kernel.org/doc/ols/2006/slides/lwn/mgp00027.txt | 2006 talk, network channels idea |
| Fuchsia netstack3 roadmap | https://fuchsia.dev/docs/contribute/roadmap/2021/netstack3 | Rust netstack, core and bindings split |
| lwIP README (Fuchsia copy) | https://fuchsia.googlesource.com/third_party/lwip/+/refs/heads/main/README | Features: TCP, congestion control, SACK sending |
| ST lwIP overview | https://dev.st.com/stm32cube-docs/mw-lwip/2.0.0/en/overview.html | BSD 3-Clause statement |
| smoltcp docs.rs | https://docs.rs/crate/smoltcp/latest | 0BSD, IPv4/IPv6 features, 6LoWPAN mention |
| smoltcp 0.11.0 docs.rs | https://docs.rs/crate/smoltcp/0.11.0 | Window scaling negotiated |
