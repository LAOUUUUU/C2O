# TLS 1.3 for C2O: external research

Gathered 2026-12-01 by a research agent.

Rules applied: every claim cites a URL. Anything not confirmed on a page is marked **unconfirmed**. No version, date or licence is taken from memory. Sources read via search snippets only are marked "(search snippet)".

---

## 1. BearSSL

- Latest release is 0.6, dated 2018-08-14. Changelog: https://www.bearssl.org/changelog.html
- The changelog has no entries after 0.6. Confirmed as of the fetch; no newer release was found. Maintenance beyond that is **unconfirmed**.
- TLS 1.3 is **not implemented**. The TLS 1.3 status page says "is not implemented yet in BearSSL" and lists it as planned. Source: https://www.bearssl.org/tls13.html
- The status page says TLS 1.2 support will not be deprecated. Source: https://www.bearssl.org/tls13.html
- Planned pieces: HKDF (already generic), a new TLS 1.3 record format, RSA-PSS, EdDSA, the handshake, and the X.509 changes. 0-RTT is likely excluded at first. Source: https://www.bearssl.org/tls13.html
- Licence: **unconfirmed** on a fetched page. Search results describe BearSSL as MIT-style; not verified.
- Verdict: unsuitable for TLS 1.3 without writing the missing parts ourselves.

## 2. Mbed TLS (and TF-PSA-Crypto)

### Releases and LTS
- Latest Mbed TLS 4.x is 4.3.0, marked "Latest". Source: https://github.com/Mbed-TLS/mbedtls/releases
- Mbed TLS 4.3.0 was released 16 November 2026 (the page gives "16 Nov"; the year 2026 comes from the advisory IDs and page footer). Source: https://github.com/Mbed-TLS/mbedtls/releases/tag/mbedtls-4.3.0
- Current LTS branches per the releases page:
  - **4.1 LTS**, supported until at least **March 2029**. Latest 4.1.2 (16 Nov 2026). Source: https://github.com/Mbed-TLS/mbedtls/releases
  - **3.6 LTS**, supported until **28 March 2027**. Latest 3.6.8 (16 Nov 2026). Source: https://github.com/Mbed-TLS/mbedtls/releases
- So the current LTS line is 4.1, not 3.6 or 4.0. The 3.6 line ends in March 2027, so it is a short-lived pick.
- Other releases listed: 4.2.0 and 4.1.1 and 3.6.7 (7 Jul 2026, year from context); 4.3.0 is not LTS. Source: https://github.com/Mbed-TLS/mbedtls/releases (search snippet also lists 4.0.0 with TF-PSA-Crypto 1.0.0 released together, dated 2025-10-15 by a Zephyr issue): https://newreleases.io/project/github/Mbed-TLS/mbedtls/release/mbedtls-4.0.0 (search snippet)

### 4.0 change: PSA Crypto split
- Mbed TLS 4.0 moved PSA Crypto into its own repository, TF-PSA-Crypto. TLS and X.509 remain in Mbed TLS. The 4.0 release has breaking API changes; a migration guide exists. Source: https://pigweed.googlesource.com/third_party/github/ARMmbed/mbedtls/+/676d74e4c74ce71a38b321f4567dfa8a20f30ff7/docs/4.0-migration-guide.md (search snippet, mirror)
- Repository for the split: https://github.com/Mbed-TLS/TF-PSA-Crypto. Its README describes an implementation of the PSA Crypto API 1.2 with a driver interface. Latest release not shown on the page.

### Licence
- Dual **Apache-2.0 OR GPL-2.0-or-later** (SPDX). Source: https://github.com/Mbed-TLS/mbedtls and https://github.com/Mbed-TLS/TF-PSA-Crypto (both pages state the dual licence).
- Embedding under Apache-2.0 is the option we would take. GPL-2.0-or-later is not compatible with a proprietary licence.

### TLS 1.3 status
- Mbed TLS supports TLS 1.3 (client and server). The repository page itself does **not** list PSK, 0-RTT or HelloRetryRequest as features; those are **unconfirmed** from the repository page. Check the TLS 1.3 docs in the repo.
- Security fixes in 4.3.0 touched TLS 1.3 server HelloRetryRequest (SNI-bypass fix), server PSK resumption memory leak, and a client version-confusion fix (accepting 0x0304 in a TLS 1.2 ServerHello). Source: https://github.com/Mbed-TLS/mbedtls/releases/tag/mbedtls-4.3.0
- Practical note: these are the kind of state-machine bugs a from-scratch TLS 1.3 client would need to avoid.

### Not confirmed for Mbed TLS
- ML-KEM / X25519MLKEM768 support: **unconfirmed**. Not on the repository page.
- ARMv8 crypto extension (AES, SHA-256, SHA-512) support: **unconfirmed** on fetched pages; the TF-PSA-Crypto driver interface is the likely hook. Check the repo's ARM docs.
- X25519 and Ed25519: **unconfirmed** on fetched pages.
- Code size of a minimal TLS 1.3 client: **unconfirmed** (no published figure found).

## 3. wolfSSL

- Licence per https://wolfssl.com/license (fetched): **GPLv3** for open source use; commercial licence **$7,500 USD per end product or SKU**. The page states no GPL exception.
- Earlier search snippets mention a GPLv2 exception list and a Debian LICENSING file; these conflict with wolfssl.com. Treat the wolfssl.com page as current. Debian file: https://sources.debian.org/src/wolfssl/5.9.0-0.2/LICENSING (search snippet)
- wolfSSL supports TLS 1.3 and DTLS 1.3, client and server. Source: https://www.st.com/en/partner-products-and-services/wolfssl.html (search snippet)
- Code size: **unconfirmed**.
- Verdict: GPLv3 or $7,500 per product. Not suitable for a free OS unless we pay; GPLv3 is also a poor fit for a kernel we want to licence freely.

## 4. picotls (h2o)

- Licence: **MIT** for the TLS protocol implementation. Crypto bindings have separate terms: minicrypto uses CC0 and 2-clause BSD; OpenSSL binding uses the OpenSSL licence. Source: https://github.com/h2o/picotls
- Described as a TLS 1.3 (RFC 8446) stack. The page does not say "TLS 1.3 only" explicitly and does not mention TLS 1.2. Source: https://github.com/h2o/picotls (**TLS 1.3 only: unconfirmed**)
- Crypto backends: OpenSSL (libcrypto), minicrypto (cifra and micro-ecc), a "fusion" AES-GCM engine, libaegis. Source: https://github.com/h2o/picotls
- Key exchange: OpenSSL binding: secp256r1, secp384r1, secp521r1, x25519. Minicrypto: secp256r1, x25519. **No ML-KEM or hybrid** mentioned. Source: https://github.com/h2o/picotls
- Maintenance: 2,655 commits on master; latest commit date not shown on the page. Recent merges by Kazuho Oku appear on a mirror (date unreliable). Source: https://github.com/h2o/picotls ; https://pigweed.googlesource.com/third_party/github/h2o/picotls/ (search snippet)
- Size: **unconfirmed**.
- Verdict: the closest fit for a small, MIT-licensed, TLS 1.3-focused C stack with a minicrypto path that does not need OpenSSL. Biggest question: it depends on a crypto backend (minicrypto is the one to examine for a non-POSIX OS).

## 5. Other libraries

### s2n-tls (AWS)
- Licence: **Apache-2.0**. TLS 1.3 supported. Also supports TLS 1.0–1.2 and SSLv3. Source: https://github.com/aws/s2n-tls
- Crypto backend is modular: AWS-LC, OpenSSL, LibreSSL or BoringSSL. Not standalone. Source: https://github.com/aws/s2n-tls
- Not a fit for embedding without a crypto library underneath.

### BoringSSL
- Licence: changed to Apache-2.0 per a commit titled "Switch the license to Apache 2.0, matching OpenSSL upstream". Source: https://boringssl.googlesource.com/boringssl/+/33d1049b1f730d2725bb09b2256fd5fe4c46b17e (search snippet). Current LICENSE file **unconfirmed** (not fetched).
- Not designed as a stable library for third parties; no API stability promise (**unconfirmed** source; general knowledge, flagged).
- Size and POSIX dependencies: **unconfirmed**.

### LibreSSL
- Licences per a Wikipedia comparison: Apache-1.0, BSD-4-Clause, ISC, public domain. Source: https://www.wikipedia.org/wiki/Secure_Transport (search snippet; page is the comparison table). **Unconfirmed** on the LibreSSL repo.
- Large POSIX-oriented codebase; not a fit for a non-POSIX embed without porting. **unconfirmed** on specifics.

### rustls and rustls-ffi
- rustls licence: dual or tri-licensed, Apache-2.0, MIT or ISC (your choice). Source: https://github.com/rustls/rustls
- rustls supports TLS 1.2 and TLS 1.3, client and server. Source: https://github.com/rustls/rustls
- rustls-ffi licence: Apache-2.0, ISC, MIT (per GitHub "3 other licenses found"). Source: https://github.com/rustls/rustls-ffi
- rustls-ffi gives a C API over rustls. X25519MLKEM768 is offered by default with the aws-lc-rs provider (not with ring). Source: https://github.com/rustls/rustls-ffi
- Needs Rust toolchain and a std-dependent runtime (**unconfirmed** for no_std status). Hard to embed in a kernel without a Rust port.

### tlse (eduardsui)
- Licence: "Public domain, BSD, MIT. Choose one." Source: https://github.com/eduardsui/tlse
- TLS 1.3, 1.2, 1.1, 1.0 and DTLS 1.2/1.0 in the README. Client-side TLS 1.3 is marked **experimental**; **0-RTT not implemented**. Source: https://github.com/eduardsui/tlse
- Latest release not shown; maintenance **unconfirmed** (663 commits, no last-commit date).
- Verdict: small and permissive, but client TLS 1.3 is experimental. Not production-grade by its own README.

### Monocypher (crypto only, not TLS)
- Licence: CC0-1.0 with a 2-clause BSD alternative. Source: https://monocypher.org/
- Primitives: X25519, Ed25519 (optional variant using SHA-512), XChaCha20-Poly1305, BLAKE2b, Argon2i. Source: https://monocypher.org/
- Latest version 4.0.3; release date not stated on page. Source: https://monocypher.org/
- Use: crypto primitives only (would still need a TLS layer). A candidate for X25519 and ChaCha20-Poly1305 without a big crypto library.

## 6. Post-quantum hybrid key exchange (X25519MLKEM768)

- IETF document: draft-ietf-tls-ecdhe-mlkem became **RFC 10024**, "Post-quantum hybrid ECDHE-MLKEM key agreement for TLS 1.3", Proposed Standard, published **August 2026**. Source: https://www.rfc-editor.org/rfc/rfc10024 (fetched)
- Code point for X25519MLKEM768: **4588 (0x11EC)**. Source: https://www.rfc-editor.org/rfc/rfc10024
- Also defines SecP256r1MLKEM768 and SecP384r1MLKEM1024. Source: IETF datatracker search snippet https://datatracker.ietf.org/doc/draft-ietf-tls-ecdhe-mlkem/history/ (search snippet)
- FIPS 203 (ML-KEM): published **13 August 2024**, "Module-Lattice-Based Key-Encapsulation Mechanism Standard". Source: https://csrc.nist.gov/pubs/fips/203/final (fetched)
- Browser defaults (Cloudflare PQC support page, fetched):
  - Chrome: default from **131+**. Source: https://developers.cloudflare.com/ssl/post-quantum-cryptography/pqc-support/
  - Edge: 131+. Same source.
  - Firefox desktop: 132+; Firefox Android: 145+. Same source.
  - Safari: 26+; iOS 26 system-wide. Same source.
- Certificate signatures are still classical everywhere. Chrome plans Merkle Tree Certificates rather than standard PQ X.509 in its root store. Source: https://developers.cloudflare.com/ssl/post-quantum-cryptography/pqc-support/
- Open issue: Mozilla bug 2039134 reports intermittent fallback to plain X25519 in Firefox (filed against Firefox 150). Status **unconfirmed**. Source: https://bugzilla.mozilla.org/show_bug.cgi?id=2039134 (search snippet)
- ML-KEM support by library:
  - rustls via aws-lc-rs: yes, default highest priority. Source: https://github.com/rustls/rustls-ffi
  - Mbed TLS: **unconfirmed**.
  - picotls: **no** (not listed). Source: https://github.com/h2o/picotls
  - BearSSL: no (no TLS 1.3 at all). Source: https://www.bearssl.org/tls13.html
  - s2n-tls: depends on AWS-LC backend; **unconfirmed** for direct ML-KEM.
  - wolfSSL, tlse, Monocypher: **unconfirmed**.

## 7. Protocol version

- RFC 8446 (TLS 1.3), August 2018, Proposed Standard, by E. Rescorla. Source: https://www.rfc-editor.org/rfc/rfc8446
- RFC 9846 (TLS 1.3, consolidated), **July 2026**, Proposed Standard. Obsoletes RFC 8446, RFC 5246 (TLS 1.2), RFC 5077, RFC 6961, RFC 7627, RFC 8422. Source: https://www.rfc-editor.org/rfc/rfc9846 (fetched)
- So implement against **RFC 9846**, and cite RFC 8446 only for history.

## 8. Certificate validation

- **OCSP:** Let's Encrypt stopped putting OCSP URLs in certificates on **7 May 2025**, and turned off its OCSP responders on **6 August 2025**. Source: https://letsencrypt.org/2025/08/06/ocsp-service-has-reached-end-of-life (search snippet; sources agree)
- Revocation is CRL-based now at Let's Encrypt. Source: https://letsencrypt.org/2024/07/23/replacing-ocsp-with-crls.html (search snippet)
- **Certificate lifetime:** 90 days now. Plan: opt-in 45-day profile from **13 May 2026**; default becomes 64-day on **10 February 2027**; 45-day by **16 February 2028**. Source: https://letsencrypt.org/2025/12/02/from-90-to-45 (fetched)
- **Certificate Transparency:**
  - Chrome requires SCTs on certificates chaining to Chrome-trusted roots. Source: https://googlechrome.github.io/CertificateTransparency/ct_policy.html (search snippet; not opened)
  - From **Chrome 148** (released 5 May 2026), SCTs delivered in a stapled OCSP response no longer count. Source: https://groups.google.com/a/chromium.org/g/ct-policy/c/6ewCgspeyZE (search snippet)
  - CAs must log all precertificates by **15 June 2026**, per a DigiCert KB article (search snippet, secondary). Source: https://knowledge.digicert.com/alerts/digicert-enforce-ct-logging-for-all-public-tls-certificates (search snippet)
- Name constraints and full RFC 5280 path building: rules are in RFC 5280 (**not fetched**, so not cited here). Confirm before implementing.
- Minimal X.509 validator scope (our estimate, **unconfirmed** against a source): chain building, signature check, validity period, basic constraints, key usage, SAN name matching, name constraints, CRL checks.

## 9. Root store

- Mozilla's root list is in `certdata.txt` in Mozilla's source tree, and the same data is published as CCADB reports (PEM, HTML, CSV). Source: https://wiki.mozilla.org/CA/Included_Certificates (fetched)
- Licence of the root data: the page does not state a licence and links to "CCADB Data Usage Terms". **Unconfirmed** whether this is MPL-2.0. The certdata.txt file is in the MPL-2.0 tree; check the header of the file itself.
- Number of roots: **unconfirmed** (not on the page; the page gives no count or date).
- Update frequency: root additions and removals happen several times a year; 2026 removals of website trust bits are listed on https://wiki.mozilla.org/CA/Root_CA_Lifecycles (search snippet, table not read). **Unconfirmed** on counts.
- Chrome Root Store: Chrome Root Program Policy limits roots per CA owner (version 1.8 per a third-party article; official page not fetched). Source: https://googlechrome.github.io/chromerootprogram/ (search snippet; not read). Chrome's store is not published as a free file under a known licence; **unconfirmed**.
- Practical note: a small OS would ship a curated subset, not the full bundle. Size estimate: **unconfirmed**.

## 10. Effort and pitfalls

- Published line counts for a full TLS 1.3 client: **unconfirmed** (no source found in this search).
- Known pitfalls, from fetched sources:
  - Version confusion: TLS 1.2 ServerHello with 0x0304 in legacy_version accepted by clients (fixed in Mbed TLS 4.3.0). Source: https://github.com/Mbed-TLS/mbedtls/releases/tag/mbedtls-4.3.0
  - HelloRetryRequest state reset: inconsistent SNI, cipher suite, and key share must be rejected. Same source.
  - PSK ticket resource leaks on the server side. Same source.
- Constant-time requirements: CVE fixes in TLS libraries are often timing or state bugs. Specific constant-time guidance: **unconfirmed** (not fetched).
- Side channels: no source fetched.

## Recommendation for C2O (for the lead to decide)

- Do not embed BearSSL (no TLS 1.3) or wolfSSL (GPLv3 or $7,500 per product).
- Realistic candidates to evaluate: **picotls with the minicrypto backend** (MIT, TLS 1.3 only in intent, no ML-KEM), **Mbed TLS 4.1 LTS** (Apache-2.0 option, the most complete TLS 1.3, larger, needs a PSA crypto port), **rustls** (only if Rust is accepted in the kernel toolchain).
- Clean-room TLS 1.3 is viable if we stay on RFC 9846 and use Monocypher or a small crypto core for X25519, ChaCha20-Poly1305, and SHA-256/384. Effort: **unconfirmed**.
- Post-quantum: X25519MLKEM768 (0x11EC) is needed for interop with current browsers and CDNs. None of picotls, BearSSL or tlse supports it; Mbed TLS and rustls are the only candidates to check.

---

## Sources

| Source | URL | What it gave |
|---|---|---|
| BearSSL TLS 1.3 status | https://www.bearssl.org/tls13.html | TLS 1.3 not implemented, planned |
| BearSSL changelog | https://www.bearssl.org/changelog.html | Latest 0.6, 2018-08-14 |
| Mbed TLS releases | https://github.com/Mbed-TLS/mbedtls/releases | 4.3.0 latest; 4.1 LTS to 2029-03; 3.6 LTS to 2027-03-28 |
| Mbed TLS 4.3.0 tag | https://github.com/Mbed-TLS/mbedtls/releases/tag/mbedtls-4.3.0 | 2026-11-16; TLS 1.3 CVE fixes |
| Mbed TLS repo | https://github.com/Mbed-TLS/mbedtls | Apache-2.0 OR GPL-2.0-or-later |
| TF-PSA-Crypto repo | https://github.com/Mbed-TLS/TF-PSA-Crypto | PSA split, dual licence |
| Mbed TLS 4.0 migration (mirror) | https://pigweed.googlesource.com/third_party/github/ARMmbed/mbedtls/+/676d74e4c74ce71a38b321f4567dfa8a20f30ff7/docs/4.0-migration-guide.md | PSA split (search snippet) |
| wolfSSL licence | https://wolfssl.com/license | GPLv3, $7,500 per product |
| wolfSSL on ST | https://www.st.com/en/partner-products-and-services/wolfssl.html | TLS 1.3 and DTLS 1.3 (search snippet) |
| picotls | https://github.com/h2o/picotls | MIT, backends, x25519 only |
| s2n-tls | https://github.com/aws/s2n-tls | Apache-2.0, TLS 1.3, modular backend |
| rustls | https://github.com/rustls/rustls | Apache-2.0/MIT/ISC, TLS 1.2+1.3 |
| rustls-ffi | https://github.com/rustls/rustls-ffi | X25519MLKEM768 default with aws-lc-rs |
| BoringSSL licence commit | https://boringssl.googlesource.com/boringssl/+/33d1049b1f730d2725bb09b2256fd5fe4c46b17e | Apache-2.0 switch (search snippet) |
| tlse | https://github.com/eduardsui/tlse | Public domain/BSD/MIT; client TLS 1.3 experimental; no 0-RTT |
| Monocypher | https://monocypher.org/ | CC0 / BSD-2; X25519, Ed25519, XChaCha20-Poly1305; v4.0.3 |
| RFC 8446 | https://www.rfc-editor.org/rfc/rfc8446 | TLS 1.3, 2018-08, obsoleted |
| RFC 9846 | https://www.rfc-editor.org/rfc/rfc9846 | TLS 1.3 consolidated, 2026-07 |
| RFC 10024 | https://www.rfc-editor.org/rfc/rfc10024 | X25519MLKEM768 0x11EC, 2026-08 |
| FIPS 203 | https://csrc.nist.gov/pubs/fips/203/final | ML-KEM, 2024-08-13 |
| Cloudflare PQC support | https://developers.cloudflare.com/ssl/post-quantum-cryptography/pqc-support/ | Browser default versions |
| Mozilla bug 2039134 | https://bugzilla.mozilla.org/show_bug.cgi?id=2039134 | Firefox X25519 fallback report (search snippet) |
| Let's Encrypt OCSP EOL | https://letsencrypt.org/2025/08/06/ocsp-service-has-reached-end-of-life | OCSP off 2025-08-06 (search snippet) |
| Let's Encrypt 90 to 45 | https://letsencrypt.org/2025/12/02/from-90-to-45 | Lifetime timeline |
| Chrome CT OCSP SCT change | https://groups.google.com/a/chromium.org/g/ct-policy/c/6ewCgspeyZE | Chrome 148 SCT change (search snippet) |
| Mozilla included CAs | https://wiki.mozilla.org/CA/Included_Certificates | certdata.txt, CCADB; no count |
| Chrome Root Program | https://googlechrome.github.io/chromerootprogram/ | Root policy (search snippet only) |
</content>
