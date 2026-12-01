# External research: DHCP, DNS, time, real NICs, firewall defaults

Gathered 2026-12-01 by a research agent. Facts only, no code. Items marked **unconfirmed** could not be checked against a primary source in this pass.

## 1. DHCPv4 and DHCPv6, IPv6 addressing and NDP

**DHCPv4 (RFC 2131)**
- Client states: INIT, SELECTING, REQUESTING, BOUND, RENEWING, REBINDING, INIT-REBOOT, REBOOTING (Fig. 5, Sec. 4.4). Source: https://www.rfc-editor.org/rfc/rfc2131
- Basic exchange: DHCPDISCOVER, DHCPOFFER (yiaddr), DHCPREQUEST with server identifier, DHCPACK or DHCPNAK (Sec. 3.1, 3.2). Source: https://www.rfc-editor.org/rfc/rfc2131
- T1 default = 0.5 x lease, T2 default = 0.875 x lease; server may override via options; should add random fuzz (Sec. 4.4.5). Source: https://www.rfc-editor.org/rfc/rfc2131
- Option codes confirmed: 1 subnet mask, 3 router, 6 DNS servers, 26 interface MTU, 51 lease time, 58 T1, 59 T2, 61 client identifier (RFC 2132, March 1997). Source: https://www.rfc-editor.org/rfc/rfc2132
- Option 121 (classless static route) is defined in RFC 3442 (Dec 2002), which updates RFC 2132 and obsoletes option 33. Source: https://www.rfc-editor.org/rfc/rfc3442
- Client identifier (option 61) per RFC 4361 (Feb 2006): type 255 + 4-byte IAID + DUID, so one identity serves DHCPv4 and DHCPv6; clients must not rely on MAC-based IDs. Source: https://www.rfc-editor.org/rfc/rfc4361

**IPv6-only preferred (RFC 8925, Oct 2020, Proposed Standard)**
- DHCPv4 option 108, 4 bytes. Client lists 108 in its parameter request list. If the offer carries it, the client declines the IPv4 address and waits V6ONLY_WAIT. Source: https://www.rfc-editor.org/rfc/rfc8925
- V6ONLY_WAIT default 1800 s, minimum 300 s (Sec. 3.4). Source: https://www.rfc-editor.org/rfc/rfc8925

**DHCPv6**
- RFC 8415 (Nov 2018) is obsoleted by RFC 9915 (Jan 2026), titled "Dynamic Host Configuration Protocol for IPv6 (DHCPv6)". Build against RFC 9915. Source: https://www.rfc-editor.org/rfc/rfc9915 (checked: obsoletes RFC 8415).
- Four-message exchange: Solicit, Advertise, Request, Reply; Rapid Commit shortcut (RFC 8415 Sec. 5.1, 5.2). Ports: client UDP 546, server/relay UDP 547 (Sec. 7.2). Source: https://www.rfc-editor.org/rfc/rfc8415
- Stateless mode: Information-request and Reply only, for DNS servers without an address (Sec. 5.1, 6.1). Source: https://www.rfc-editor.org/rfc/rfc8415
- Note: the RFC 9915 text was checked only at its header and abstract; section details were not re-verified against the new document.

**SLAAC (RFC 4862, Sept 2007)**
- DAD is mandatory before any unicast address is assigned, default DupAddrDetectTransmits = 1 (Sec. 5.1, 5.4). Source: https://www.rfc-editor.org/rfc/rfc4862
- Prefix length plus interface-ID length must equal 128, or the PIO is ignored. The 64-bit figure is not in the RFC text itself (Sec. 5.3, 5.5.3). Source: https://www.rfc-editor.org/rfc/rfc4862
- Valid-lifetime DoS rule: values under 2 h are ignored unless authenticated (Sec. 5.5.3). Source: https://www.rfc-editor.org/rfc/rfc4862
- RFC 9762 (June 2025) updates RFC 4862 and RFC 4861: hosts ignore the autonomous flag when the P flag is set. Source: https://www.rfc-editor.org/rfc/rfc9762

**NDP (RFC 4861)**
- Not fetched in this pass. Message types from RFC 4890 list below cover NDP message numbers. **unconfirmed** for the RFC 4861 text itself.

**RDNSS and DNSSL in RAs (RFC 8106, March 2017)**
- RDNSS = RA option type 25; DNSSL = type 31 (Sec. 5.1, 5.2). Source: https://www.rfc-editor.org/rfc/rfc8106
- Lifetime should be at least 3 x MaxRtrAdvInterval by default; all-ones = infinity, zero = stop using (Sec. 5.1, 5.2). Source: https://www.rfc-editor.org/rfc/rfc8106
- DHCP-provided DNS takes precedence over RA data; SEND-protected RAs preferred (Sec. 5.3.1). Source: https://www.rfc-editor.org/rfc/rfc8106

**Temporary addresses (RFC 8981, Feb 2021, obsoletes RFC 4941)**
- Defaults: TEMP_PREFERRED_LIFETIME 1 day, TEMP_VALID_LIFETIME 2 days, TEMP_IDGEN_RETRIES 3 (Sec. 3.8). Source: https://www.rfc-editor.org/rfc/rfc8981
- DESYNC_FACTOR random, up to 0.4 x TEMP_PREFERRED_LIFETIME; temporary addresses are not disabled by default (Sec. 3.4, 3.8, 5). Source: https://www.rfc-editor.org/rfc/rfc8981

**Stable opaque IIDs (RFC 7217, April 2014)**
- IID = PRF(Prefix, Net_Iface, Network_ID, DAD_Counter, secret_key); secret at least 128 bits; SHA-1 or SHA-256 suggested, MD5 ruled out (Sec. 5). Source: https://www.rfc-editor.org/rfc/rfc7217
- Stable within one network, changes when the network changes (Sec. 1, 4). Source: https://www.rfc-editor.org/rfc/rfc7217

## 2. DNS stub resolver and encrypted DNS

**Core and stub behaviour**
- EDNS0 (RFC 6891, April 2013, STD 75): OPT pseudo-RR type 41; one OPT per message; CLASS field carries UDP payload size; values below 512 are treated as 512; 4096 is the suggested start; fallback 1280-1410, then 512 (Sec. 6.1, 6.2.3, 6.2.5). Source: https://www.rfc-editor.org/rfc/rfc6891
- Randomized source port and 16-bit query ID; query must match ID, name, class, type, and address/port (Sec. 4.2, 9.1, 9.2). Source: https://www.rfc-editor.org/rfc/rfc5452
- Entropy: ID alone about 32768 tries on average; with ports, the search space grows by about 64000x (Sec. 4.3, 4.5, 8). Source: https://www.rfc-editor.org/rfc/rfc5452
- **0x20 bit-randomization of query names**: not covered in RFC 5452. **unconfirmed** (no source checked in this pass).
- TCP: mandatory for general-purpose DNS implementations; stub resolvers must support TCP and should reuse connections and pipeline (Sec. 5, 6.2.1, 6.2.1.1). Source: https://www.rfc-editor.org/rfc/rfc7766
- Negative caching (RFC 2308, March 1998): negative TTL = min(SOA TTL, SOA MINIMUM); responses without SOA should not be cached; NXDOMAIN cached per name, NODATA per name+type; 1-3 h suggested cap (Sec. 2.1, 2.2, 3, 5). Source: https://www.rfc-editor.org/rfc/rfc2308
- Search domains, AAAA plus A, RFC 1035 wire format: not fetched in this pass. **unconfirmed** here.

**DNSSEC in a stub**
- Not researched in this pass. **unconfirmed**. Recommendation to decide later: a stub without a validating upstream cannot check signatures itself; validation is usually done by the recursive resolver, with the stub trusting an authenticated channel (DoT/DoH). Verify before relying on this.

**Encrypted transports**
- DoT (RFC 7858, May 2016): TCP port 853; TLS handshake first; 2-octet length prefix; cleartext must never be sent on 853; clients should remember servers without DoT and avoid retrying for a while (about 1 h); opportunistic and key-pinned profiles (Sec. 3.1, 3.3, 3.4, 4.1, 4.2). Source: https://www.rfc-editor.org/rfc/rfc7858
- DoH (RFC 8484, Oct 2018): URI template, GET with base64url `dns=` parameter, POST with raw body, media type application/dns-message, HTTP/2 minimum recommended, DNS ID 0 advised for caching (Sec. 4.1, 5.2, 6, 7.1). Source: https://www.rfc-editor.org/rfc/rfc8484
- DoQ (RFC 9250, May 2022): ALPN "doq", UDP port 853 by default, one query per QUIC stream, 2-octet length prefix, DNS message ID must be 0 (Sec. 4.1.1, 4.2, 4.2.1, 4.3.3). Source: https://www.rfc-editor.org/rfc/rfc9250
- DDR (RFC 9462, Nov 2023): client queries `_dns.resolver.arpa` SVCB (type 64) to learn designated encrypted resolvers; verified discovery requires the cert to list the unencrypted resolver's IP (Sec. 4, 4.2, 4.3). Source: https://www.rfc-editor.org/rfc/rfc9462
- DNR (RFC 9463, Nov 2023): network-provided encrypted resolver options. DHCPv4 option 162, DHCPv6 option 144, RA option type 144; carries ADN and SvcParams; ipv4hint/ipv6hint must not be included (Sec. 3.1.5, 3.1.8, 4.1, 5.1, 6.1). Source: https://www.rfc-editor.org/rfc/rfc9463

**Public resolvers (URLs as published)**
- Cloudflare: DoH template on developers.cloudflare.com lists security filter `https://security.cloudflare-dns.com/dns-query` and family `https://family.cloudflare-dns.com/dns-query`; DoT hostnames `security.cloudflare-dns.com` and `family.cloudflare-dns.com`, port 853. The plain 1.1.1.1 DoH/DoT hostname was not on the page fetched; the general 1.1.1.1 DoH endpoint `https://cloudflare-dns.com/dns-query` is **unconfirmed** in this pass. No DoQ hostname listed. Sources: https://developers.cloudflare.com/1.1.1.1/setup/ , https://developers.cloudflare.com/1.1.1.1/encryption/dns-over-https/
- Quad9 (official service table): 9.9.9.9 (IPv4 9.9.9.9, 149.112.112.112; IPv6 2620:fe::fe, 2620:fe::9): DoH `https://dns.quad9.net/dns-query`, DoT `tls://dns.quad9.net`. 9.9.9.11 (secured with ECS): DoH `https://dns11.quad9.net/dns-query`, DoT `tls://dns11.quad9.net`. DNSSEC validation and malware blocking on in both. Source: https://quad9.net/service/service-addresses-and-features/
- Quad9 DoQ and DoH/3: a search summary says DoQ and HTTP/3 are on Quad9 services since 31 March 2026 on port 853, and that HTTP/1.1 DoH was disabled on 15 Dec 2025. Both **unconfirmed**; check https://quad9.net/news/blog/quad9-enables-dns-over-http-3-and-dns-over-quic/ and https://docs.quad9.net/services/.

**Platform defaults (2025-2026)**
- Windows 11: Microsoft's server-side DoH page (updated 2026-02-12) describes client DoH; for Windows Server 2025 DoH on the DNS Server role arrived with the 2026-06 update (KB5094125). Source: https://learn.microsoft.com/en-us/windows-server/networking/dns/dns-encryption-dns-over-https. Client-side default state: **unconfirmed**. A third-party guide says Windows 11 enables DoH by default only for a predefined provider list. Verify in Settings on a Windows 11 machine. Zero Trust DNS is GA on Windows 11 Enterprise and Education (enforced, separate from the consumer setting). Source: https://techcommunity.microsoft.com/blog/networkingblog/-/4468743
- macOS / iOS: Apple's DNS settings payload (DNSSettings) since iOS 14 / macOS 11 (Apple developer docs). Newer declarative DNS settings (DoH or DoT) listed for iOS 27 / macOS 27, no supervision required, applies per on-demand rules; the page says the settings always apply when no on-demand rules are set; no stated default-on state. Source: https://support.apple.com/guide/deployment/dep7e19a4b12/web and https://developer.apple.com/documentation/devicemanagement/dnssettings.md . No native consumer "encrypted DNS" toggle default confirmed. **unconfirmed** for the default state on consumer macOS.
- Android: Private DNS (DoT) since Android 9 (2018 blog). Default "Automatic" mode is opportunistic: tries DoT on 853 and falls back to plaintext on 53. Sources are from 2018 (Android developers blog and Internet Society). Current default behaviour in Android 16/17: **unconfirmed**. Source: https://android-developers.googleblog.com/2018/04/dns-over-tls-support-in-android-p.html and https://www.internetsociety.org/blog/2018/08/dns-privacy-in-new-android-9/
- Chrome for Android Secure DNS: upgrades to DoH only when the current resolver supports it; not confirmed for 2025-2026. **unconfirmed**.
- mDNS (RFC 6762, Feb 2013): UDP 5353, IPv4 224.0.0.251, IPv6 ff02::fb, `.local` link-local; one-shot queries must not use source port 5353 (Sec. 3, 5.1). Source: https://www.rfc-editor.org/rfc/rfc6762
- DNS-SD (RFC 6763): not fetched. **unconfirmed**. Note only: needed later for local service names, not for the first stub.

## 3. Time (NTP, SNTP, NTS, roughtime)

- NTPv4 (RFC 5905, June 2010, Standards Track; updated by several later RFCs): UDP port 123; four timestamps (origin, receive, transmit, destination) (Sec. 7.2, 7.3). Source: https://www.rfc-editor.org/rfc/rfc5905
- SNTPv4 (RFC 4330, Jan 2006): Informational, a simplified client subset of NTP; clients should not use symmetric modes; RFC 4330 says servers are stateless stratum-1 style. Obsolete now, pointing to RFC 5905. Source: https://www.rfc-editor.org/rfc/rfc4330
- NTS (RFC 8915, Sept 2020, Proposed Standard): NTS-KE over TCP port 4460 with TLS 1.3 and ALPN "ntske/1"; mandatory AEAD is AEAD_AES_SIV_CMAC_256 (ID 15); keys exported from TLS; server holds no per-client state, cookies carry it; NTS-NAK kiss code "NTSN" triggers a new KE (Sec. 3, 4.1.5, 4.3, 5.7, 1.3). Source: https://www.rfc-editor.org/rfc/rfc8915
- NTS public servers: Cloudflare time.cloudflare.com supports NTS (Cloudflare's developer docs, search summary). Netnod runs nts.netnod.se and regional hosts (sth1/sth2, svl1/svl2, others); official NTS port 4460, with 3443 and 4443 still accepted for compatibility. Sources: https://developers.cloudflare.com/time-services/nts/ , https://www.netnod.se/nts/network-time-security , https://www.netnod.se/netnod-time/how-to-use-nts . Hostnames and ports were confirmed in search snippets only; **re-check the Cloudflare and Netnod pages before shipping**.
- NTS client support: Chrony, NTPsec, ntpd-rs (search summary). **unconfirmed** beyond the summary.
- Roughtime: IETF draft status **unconfirmed** (not researched in this pass).
- Why time matters: TLS certificate validity uses the clock (notBefore/notAfter), and NTS-KE needs a valid cert before the clock is set (RFC 8915 Sec. 8.5). Update-signature expiry, if used, is the same issue. Source: https://www.rfc-editor.org/rfc/rfc8915

## 4. Real NIC path (facts only)

**(a) UTM on Apple Silicon**
- UTM's docs recommend virtio-net-pci as the network card; some guests need extra drivers. Source: https://docs.getutm.app/settings-qemu/devices/network/network
- Fallbacks reported in third-party guides: e1000 (Intel GbE) as "good", rtl8139 as "legacy". Source: community guides from the search (https://davidtkeane.github.io/posts/utm-kali-linux-network-troubleshooting).
- Default mode is Shared Network (NAT) in one user's report; no primary UTM source for the default card or mode. **unconfirmed**.
- Shared mode is NAT (NAT66 for IPv6 per one guide). **unconfirmed** beyond that guide.

**(b) Apple Silicon Macs**
- Wi-Fi: M1 Wi-Fi is Broadcom BCM4378 (Asahi bring-up, brcmfmac). Firmware is taken from macOS: Asahi's bring-up guide runs the firmware extraction on macOS's `/usr/share/firmware/wifi` and unpacks the result into the Linux firmware path. Sources: https://asahilinux.org/docs/sw/linux-bringup-wifi/ , https://asahilinux.org/docs/SW-Linux-WiFi . The M1 variant uses a per-device calibration blob supplied via device tree. Source: https://patchwork.kernel.org/project/netdevbpf/cover/20211226153624.162281-1-marcan@marcan.st/mbox
- BCM4387: M1 Pro/Max (802.11ax). Source: https://lkml.iu.edu/hypermail/linux/kernel/2310.0/06657.html (search summary).
- BCM4388: upstream series "Add BCM4388 support" needs new PCIe init. Source: https://lwn.net/Articles/1096795/ (search summary). Which Apple models ship BCM4388: **unconfirmed**.
- M2/M3 Wi-Fi: Asahi 2024 progress updates say work continued; chip per model: **unconfirmed**. Wi-Fi 6E and Bluetooth status: **unconfirmed**.
- Wi-Fi firmware has to come from a Mac: this is the key constraint for a non-Mac C2O install.
- Ethernet: Mac mini base is 10/100/1000BASE-T; 10Gb Ethernet (Nbase-T, 1/2.5/5/10 Gb) is a configuration option on the M4 Pro Mac mini. Source: https://www.apple.com/md/mac-mini/specs/ (search summary). Ethernet controller vendor (Broadcom, Marvell, Aquantia) for any Mac: **unconfirmed**. Mac Studio networking: **unconfirmed**.

**(c) Common PC laptops**
- Intel Wi-Fi (iwlwifi): firmware ships with linux-firmware under LICENCE.iwlwifi_firmware; packagers describe it as redistributable without permission to modify. The exact licence text was not read in this pass. Source: https://kernel.googlesource.com/pub/scm/linux/kernel/git/firmware/linux-firmware (read LICENCE.iwlwifi_firmware and WHENCE there). **Unconfirmed** wording.
- Intel Ethernet: I219 is handled by e1000e in the kernel (Intel no longer publishes a standalone e1000e driver; last standalone release v3.8.7, Oct 2020). I225/I226 use igc. Whether I226-IT has igc coverage: **unconfirmed**. Sources: https://www.intel.com/content/www/us/en/support/products/210588.html , https://www.intel.com/content/www/us/en/support/articles/000055236/ethernet-products/gigabit-ethernet-controllers-up-to-2-5gbe.html
- Realtek RTL8111/8168/8411: r8169 is the usual in-kernel driver; some users switch to Realtek's out-of-tree r8168. Search summary only. **unconfirmed** for current quality.
- MediaTek MT7925: mainline mt76 driver family. MT7927 (Filogic 380) support was still in review (v5 posted 2026-04-25, per mailing list). Source: https://lists.infradead.org/pipermail/linux-mediatek/2026-April/106333.html (search summary).

**USB Ethernet (easiest first real-hardware path)**
- CDC-ECM: USB-IF "CDC Subclass Specification for Ethernet Emulation Model Devices 1.0" dated 02/02/2005. Source: https://usb.org/documents (listing), via search https://usb.org/node/1655 .
- CDC-NCM: revision 1.2 suspected from a driver header; no USB-IF page checked. **unconfirmed**. Source to check: https://usb.org/documents .

**(d) Wi-Fi station stack**
- IEEE Std 802.11-2020 published 26 Feb 2021; superseded by 802.11-2024. Source: https://standards.ieee.org/ieee/802.11/10548/ and the 802.11 WG email announcement (https://ieee802.org/11/email/stds-802-11/msg05240.html).
- WPA3 specification (Wi-Fi Alliance): v1.0 2018-04-09, v2.0 2019-12-20, v3.0 2020-12-14 (adds SAE-PK), v3.1 2022-11-23; a v3.4 file exists, date **unconfirmed**. Source: https://www.wi-fi.org/system/files/WPA3%20Specification%20v3.1.pdf , https://www.wi-fi.org/system/files/WPA3%20Specification%20v3.4.pdf
- SAE / Dragonfly (RFC 7664): **unconfirmed** (not returned in search).
- wpa_supplicant / hostapd: BSD-3-Clause only (since 2012 per COPYING); copyright Jouni Malinen and contributors, 2002-2022 per the README. Sources: https://web.mit.edu/freebsd/head/contrib/wpa/COPYING , https://docs.netgate.com/pfsense/en/latest/licensing/licensetext/wpa_supplicant_BSD3CLAUSE.html . SAE support in hostapd: **unconfirmed**. Code size as a scale reference: **unconfirmed** (no source checked).
- Regulatory database: wireless-regdb is ISC licensed; the wiki says unmaintained, while kernel.org shows maintainership taken over and commits into 2023. Source: https://wireless.wiki.kernel.org/en/developers/regulatory/wireless-regdb , https://www.kernel.org/pub/scm/linux/kernel/git/sforshee/wireless-regdb.git/stats/LICENSE . Data-file licence wording: **unconfirmed**.

## 5. Firewall defaults

- Windows Defender Firewall: on by default. Default: block all unsolicited inbound unless a rule allows it, allow outbound unless a rule blocks it. Three profiles: domain, private, public (Microsoft Learn overview). Explicit allow rules override the default block; explicit block overrides allow. Sources: https://learn.microsoft.com/windows/security/operating-system-security/network-security/windows-firewall/rules and https://learn.microsoft.com/windows/security/operating-system-security/network-security/windows-firewall
- macOS application firewall: Apple's guide documents turning it on and the "Block all incoming connections" and stealth mode options. The default state (on or off) was **not** confirmed. Source: https://support.apple.com/guide/mac-help/change-firewall-preferences-on-mac-mh11783/mac and https://support.apple.com/guide/mac-help/mh34041/mac
- Linux desktop defaults: not researched in this pass. **unconfirmed**.
- ICMPv6 that must not be dropped (RFC 4890, May 2007): Destination Unreachable (1), Packet Too Big (2), Time Exceeded (3, code 0), Parameter Problem (4, codes 1 and 2), Echo Request (128), Echo Reply (129) in transit; on firewall interfaces also Router Solicitation (133), Router Advertisement (134), Neighbor Solicitation (135), Neighbor Advertisement (136), Inverse ND (141, 142), MLD (130, 131, 132, 143), SEND certificate path (148, 149), multicast router discovery (151-153). Redirect (137) needs a per-case policy. Source: https://www.rfc-editor.org/rfc/rfc4890
- Recommended desktop default (design, not a sourced fact): deny unsolicited inbound by default; allow outbound; allow related and established return traffic through connection tracking; always allow the RFC 4890 ICMPv6 set above on the link side; keep DHCP client replies (UDP 68) and DHCPv6 replies (UDP 546) and mDNS only when the user opts in.

## Sources

| Source | URL | What it gave |
|---|---|---|
| RFC 2131 | https://www.rfc-editor.org/rfc/rfc2131 | DHCPv4 states, messages, T1/T2 defaults (4.4.5) |
| RFC 2132 | https://www.rfc-editor.org/rfc/rfc2132 | DHCP option codes 1, 3, 6, 26, 51, 58, 59, 61 |
| RFC 3442 | https://www.rfc-editor.org/rfc/rfc3442 | Option 121 classless static routes |
| RFC 4361 | https://www.rfc-editor.org/rfc/rfc4361 | DUID-based client identifier (option 61) |
| RFC 8925 | https://www.rfc-editor.org/rfc/rfc8925 | IPv6-only preferred option 108, V6ONLY_WAIT |
| RFC 8415 | https://www.rfc-editor.org/rfc/rfc8415 | DHCPv6 messages, ports, stateless mode |
| RFC 9915 | https://www.rfc-editor.org/rfc/rfc9915 | DHCPv6 successor to RFC 8415 (Jan 2026) |
| RFC 4862 | https://www.rfc-editor.org/rfc/rfc4862 | SLAAC, DAD, lifetimes |
| RFC 9762 | https://www.rfc-editor.org/rfc/rfc9762 | Updates RFC 4862/4861 (June 2025) |
| RFC 4861 | https://www.rfc-editor.org/rfc/rfc4861 | NDP (not fetched) |
| RFC 8106 | https://www.rfc-editor.org/rfc/rfc8106 | RDNSS (25), DNSSL (31) in RAs |
| RFC 8981 | https://www.rfc-editor.org/rfc/rfc8981 | Temporary addresses, default lifetimes |
| RFC 7217 | https://www.rfc-editor.org/rfc/rfc7217 | Stable opaque IIDs |
| RFC 6891 | https://www.rfc-editor.org/rfc/rfc6891 | EDNS0, payload sizes |
| RFC 5452 | https://www.rfc-editor.org/rfc/rfc5452 | Query ID and source port randomization |
| RFC 7766 | https://www.rfc-editor.org/rfc/rfc7766 | DNS over TCP requirements |
| RFC 2308 | https://www.rfc-editor.org/rfc/rfc2308 | Negative caching |
| RFC 7858 | https://www.rfc-editor.org/rfc/rfc7858 | DoT, port 853 |
| RFC 8484 | https://www.rfc-editor.org/rfc/rfc8484 | DoH, GET dns=, media type |
| RFC 9250 | https://www.rfc-editor.org/rfc/rfc9250 | DoQ, ALPN doq, ID 0 |
| RFC 9462 | https://www.rfc-editor.org/rfc/rfc9462 | DDR, _dns.resolver.arpa |
| RFC 9463 | https://www.rfc-editor.org/rfc/rfc9463 | DNR options 162/144 |
| RFC 6762 | https://www.rfc-editor.org/rfc/rfc6762 | mDNS, port 5353 |
| RFC 4330 | https://www.rfc-editor.org/rfc/rfc4330 | SNTP, informational |
| RFC 5905 | https://www.rfc-editor.org/rfc/rfc5905 | NTPv4, port 123 |
| RFC 8915 | https://www.rfc-editor.org/rfc/rfc8915 | NTS, port 4460, AEAD |
| RFC 4890 | https://www.rfc-editor.org/rfc/rfc4890 | ICMPv6 filtering rules |
| Cloudflare DoH/DoT docs | https://developers.cloudflare.com/1.1.1.1/encryption/dns-over-https/ | Family/security DoH and DoT hostnames |
| Cloudflare setup | https://developers.cloudflare.com/1.1.1.1/setup/ | DoH template list |
| Cloudflare NTS | https://developers.cloudflare.com/time-services/nts/ | time.cloudflare.com NTS (search) |
| Quad9 services | https://quad9.net/service/service-addresses-and-features/ | 9.9.9.9 and 9.9.9.11 endpoints, DNSSEC, malware |
| Quad9 blog (DoQ/H3) | https://quad9.net/news/blog/quad9-enables-dns-over-http-3-and-dns-over-quic/ | DoQ/H3 claims (unconfirmed) |
| Netnod NTS | https://www.netnod.se/nts/network-time-security | Port 4460, legacy 3443/4443 (search) |
| Microsoft DoH server | https://learn.microsoft.com/en-us/windows-server/networking/dns/dns-encryption-dns-over-https | Server DoH, KB5094125 |
| Microsoft ZTDNS | https://techcommunity.microsoft.com/blog/networkingblog/-/4468743 | Zero Trust DNS, Enterprise/Education (search) |
| Apple DNS settings | https://support.apple.com/guide/deployment/dep7e19a4b12/web | Declarative DNS, iOS/macOS 27 |
| Android DoT 2018 | https://android-developers.googleblog.com/2018/04/dns-over-tls-support-in-android-p.html | Automatic = opportunistic DoT (2018) |
| UTM network | https://docs.getutm.app/settings-qemu/devices/network/network | virtio-net-pci recommended |
| Asahi Wi-Fi bring-up | https://asahilinux.org/docs/sw/linux-bringup-wifi/ | Firmware from macOS |
| Asahi SW Wi-Fi | https://asahilinux.org/docs/SW-Linux-WiFi | Firmware workflow |
| brcmfmac M1 patches | https://patchwork.kernel.org/project/netdevbpf/cover/20211226153624.162281-1-marcan@marcan.st/mbox | BCM4378 M1 calibration via device tree |
| Mac mini specs | https://www.apple.com/md/mac-mini/specs/ | 1GbE base, 10GbE option |
| Intel Ethernet | https://www.intel.com/content/www/us/en/support/products/210588.html | e1000e/igc coverage |
| linux-firmware | https://kernel.googlesource.com/pub/scm/linux/kernel/git/firmware/linux-firmware | LICENCE.iwlwifi_firmware location |
| USB-IF documents | https://usb.org/documents | CDC-ECM 1.0 (2005), CDC-NCM not checked |
| IEEE 802.11-2020 | https://standards.ieee.org/ieee/802.11/10548/ | Published 26 Feb 2021, superseded |
| WPA3 spec v3.1 | https://www.wi-fi.org/system/files/WPA3%20Specification%20v3.1.pdf | Version history |
| wpa_supplicant COPYING | https://web.mit.edu/freebsd/head/contrib/wpa/COPYING | BSD-only licence |
| wireless-regdb | https://wireless.wiki.kernel.org/en/developers/regulatory/wireless-regdb | ISC licence, maintenance |
| Windows Firewall | https://learn.microsoft.com/windows/security/operating-system-security/network-security/windows-firewall | Default inbound block, outbound allow |
| Apple firewall | https://support.apple.com/guide/mac-help/change-firewall-preferences-on-mac-mh11783/mac | Block all incoming, stealth mode (default unconfirmed) |
