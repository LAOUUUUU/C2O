# External research: Ed25519 verify-only (clean-room, hobby kernel)
**Date:** 2026-12-01

## Key findings
- RFC 8032 (Jan 2017, Informational) s5.1.7 step 1: decode R and S; S is an integer with `0 <= s < L`; "If any of the decodings fail (including S being out of range), the signature is invalid." (https://www.rfc-editor.org/rfc/rfc8032.txt, read 2026-12-01)
- RFC 8032 s5.1.7 step 2: "interpret the 64-octet digest as a little-endian integer k." No mod L in this step (same source).
- RFC 8032 s5.1.7 step 3: "Check the group equation [8][S]B = [8]R + [8][k]A'." The cofactorless form is "sufficient, but not required" (same source).
- FIPS 186-5 (3 Feb 2023) s7.7 verification: decode R and Q (any failure rejects); require `0 <= t < n`; `digest = SHA-512(R || Q || M)` read as little-endian integer u; check `[2^c t]G = [2^c]R + [2^c u]Q'` (c=3 for Ed25519). Cofactorless `[t]G = R + [u]Q'` is "sufficient, but not required". (https://nvlpubs.nist.gov/nistpubs/FIPS/NIST.FIPS.186-5.pdf, document p.29, read from page images)
- FIPS 186-5 s7.3 decoding: y is taken with the top bit cleared; "If the resulting value is ≥ p, decoding fails." and "if x = 0 and x0 = 1, point decoding fails." Same rules as RFC 8032 s5.1.3.
- The Taming paper (Chalkias, Garillot, Nikolaenko, SSR 2020, ePrint 2020/1244) recommends the cofactored verification algorithm. It rejects non-canonical A and R encodings. It says a small-order public-key check "is not part of any standard" but helps strong binding of keys to signatures (SBS). Source: the paper as summarized in arXiv 2308.15009 (https://ar5iv.labs.arxiv.org/html/2308.15009). The paper PDF could not be read directly.
- Edge-case vectors: 12 vectors (indices 0-11) in the ed25519-speccheck project (https://github.com/novifinancial/ed25519-speccheck, cited by the paper; mirrored at https://github.com/jedisct1/ed25519-speccheck, archived 2024-02-22). Vectors 0-2 test small-order A/R; 3-4 mixed-order, cofactored vs cofactorless (vector 4 is "the main indicator for a cofactored verification equation"); 5 pre-reduced scalar; 6-7 S >= L; 8-9 non-canonical R; 10-11 non-canonical A.
- RFC 8032 errata 7031 (held, see table) proposes adding the Taming vectors as 100-111. Not adopted.
- C2SP CCTV (https://pkg.go.dev/c2sp.org/CCTV/ed25519, read 2026-12-01) says RFC 8032 and FIPS 186-5 require rejecting non-canonical A and R, and are silent on other edge cases. Common ref10-derived behaviour: reject non-canonical R and low-order residue, accept the rest. Go, ed25519-dalek and OpenSSL are listed as following this.

## Current best practices (verifier decisions)
- Use one equation and state it. Cofactored `[8][S]B = [8]R + [8][k]A` is the form FIPS 186-5 and the Taming paper use. The cofactorless check is the RFC's "sufficient" check and accepts a strict subset of signatures.
- Reject S >= L before any other work (RFC 8032 s5.1.7 step 1; FIPS `0 <= t < n`).
- Reject y >= p in both R and A (non-canonical). Both standards require this.
- Reject x = 0 with sign bit 1 (both standards).
- Decode A and R, then fail closed on any failure. Never accept a point you did not decode.
- Small-order A: not required by any standard. Rejecting it is the strong-binding option (Taming paper). Decide and document it; speccheck 0-2 test it.
- Test against: RFC 8032 s7.1 (5 vectors), speccheck (12 vectors), Wycheproof and CCTV `ed25519vectors.json` (flags NonCanonicalR, NonCanonicalA, LowOrderResidue etc.). Accept/reject expectations must match your chosen policy.

## Breaking changes / gotchas
- Cofactored and cofactorless verifiers disagree on signatures whose R or A has a small-torsion component (speccheck 3-4). Pick one; do not mix.
- Reduction of k mod L: RFC 8032 s5.1.7 step 2 does not reduce; the reduction appears in s5.1.6 (signing, "reduce k modulo L first") and the s6 code. FIPS 7.7 also has no reduction step. Inference, not stated in either spec: with the cofactored check, `[8k]A` equals `[8(k mod L)]A` for every on-curve A, because 8L times any point is the identity on this curve. So reduction should not change verification results under the cofactored check. speccheck 5 (pre-reduced scalar) is there to catch implementations that get this wrong. Test it rather than rely on the inference.
- Libraries disagree. Go's `crypto/ed25519` accepts non-canonical A and recomputes R rather than decoding it (Go test comment). ed25519-dalek `verify` rejects non-canonical R; `verify_strict` also rejects weak (small-order) keys and small-torsion R.
- RFC 8032 errata list is not clean (see table). Errata 5968 changed the S range wording to `0 <= S <= L-1`, consistent with `0 <= s < L`.
- Square root needs the sqrt(-1) fix-up for p = 5 mod 8 (below). Without it, valid y values fail to decode.
- Constant-time arithmetic is outside the scope of this summary; all verification inputs are public.

## Field facts (RFC 8032 s5.1, App. A)
| Item | Value | Source / status |
|---|---|---|
| p | 2^255 - 19 | RFC 8032 s5.1 (read) |
| d | -121665/121666 = 37095705934669439343138083508754565189542113879843219016388785533085940283555 (decimal, joined from the RFC table) | RFC s5.1 and App. A `d=-base_field.make(121665)/base_field.make(121666)` (read). Hex `52036cee2b6ffe738cc740797779e89800700a4d4141d8ab75eb4dca135978a3` is from a third-party cross-check (node-forge limb list), not the RFC. Recompute with `-121665 * inv(121666) mod p` before use. |
| L | 2^252 + 27742317777372353535851937790883648493; hex `1000000000000000000000000000000014def9dea2f79cd65812631a5cf5d3ed` | RFC s5.1 decimal; hex from RFC App. A `l()` (read) |
| B x (decimal) | 15112221349535400772501151409588531511454012693041857206046113283949847762202 | RFC s5.1 table (read) |
| B y (decimal) | 46316835694926478169428394003475163141307993866256225615783033603165251855960 | RFC s5.1 table (read) |
| B x (hex) | `216936D3CD6E53FEC0A4E231FDD6DC5C692CC7609525A7B2C9562D608F25D51A` | RFC App. A `xb` (read) |
| B y (hex) | `6666666666666666666666666666666666666666666666666666666666666658` | RFC App. A `yb` (read); y = 4/5 mod p (RFC s6) |

Square roots (RFC 8032 s5.1.1 and s5.1.3; FIPS 186-5 s7.3):
- Candidate: `x = (u/v)^((p+3)/8)` with `u = y^2 - 1`, `v = d y^2 + 1`. FIPS form: `w = u v^3 (u v^7)^((p-5)/8) mod p`.
- Case 1: "If v x^2 = u (mod p), x is a square root."
- Case 2: "If v x^2 = -u (mod p), set x <-- x * 2^((p-1)/4)." (RFC 8032 s5.1.3 step 3 wording; FIPS: "x = w x 2^((p-1)/4)".)
- RFC 8032 s6 names it: `modp_sqrt_m1 = pow(2, (p-1) // 4, p)` ("Square root of -1").
- Then: if `x mod 2 != x0`, set `x <- p - x`. If `x = 0` and `x0 = 1`, fail.

## Test vectors (RFC 8032 s7.1, read 2026-12-01; hex double-read)
Section 7.1 has 5 vectors: TEST 1, TEST 2, TEST 3, TEST 1024, TEST SHA(abc).

TEST 1 (message empty)
- SECRET KEY: `9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60`
- PUBLIC KEY: `d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a`
- SIGNATURE: `e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155` `5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b`

TEST 2 (message 1 byte: `72`)
- SECRET KEY: `4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb`
- PUBLIC KEY: `3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c`
- SIGNATURE: `92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da` `085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00`

TEST 3, TEST 1024 and TEST SHA(abc) were not copied.

## Edge-case test sets
| Set | URL | File(s) | Count | Status |
|---|---|---|---|---|
| Taming / speccheck | https://github.com/novifinancial/ed25519-speccheck ; https://github.com/jedisct1/ed25519-speccheck | `cases.json`, `cases.txt`, `results.md`, `run.sh` | 12 (0-11) | Read (jedisct1 fork, archived 2024-02-22) |
| Wycheproof | https://github.com/C2SP/wycheproof (Go test loads `ed25519_test.json`: https://tip.golang.org/src/crypto/ed25519/ed25519_wycheproof_test.go) | `testvectors_v1/ed25519_test.json` | not counted | JSON not readable (403/404/503). Directory layout inconsistent on the page. |
| CCTV | https://pkg.go.dev/c2sp.org/CCTV/ed25519 | `ed25519vectors.json` (Go source `ed25519vectors.go`) | not counted | Read the page; flags: NonCanonicalR, NonCanonicalA, LowOrderResidue |

## Unverified
- Taming paper's own verification text and its 12-vector list: read only via arXiv 2308.15009 (2023) and the speccheck README. The paper PDF returned 403 and the Springer page redirected to login.
- FIPS 186-5 s7.7 exponent placement (`2^c t`, `2^c u`): read from the rendered PDF page, not from extracted text.
- Errata table: from a summarizer over errata.rfc-editor.org (11 entries: 6 Verified, 4 Held, 1 Rejected). Check the page directly before citing individual IDs.
- Wycheproof `ed25519_test.json`: vector count and flags not verified.
- The d hex value (third-party cross-check only).
- Speccheck commit 82d9301 (from search snippet only).
- Cofactored-check reduction inference (see gotchas): reasoned, not stated in a source.

## Errata for RFC 8032 (https://errata.rfc-editor.org/rfc8032)
| ID | Status | Section | Type | What it changes |
|---|---|---|---|---|
| 5757 | Rejected | 3.1 | Tech | Proposed sign bit = LSB of x; original kept |
| 5758 | Held | 5.1 | Tech | Alternative sqrt exponent for Ed25519 decoding (efficiency) |
| 5759 | Held | 5.2 | Tech | Same for Ed448 |
| 5930 | Verified | 6 | Tech | Adds missing `raise` in sample verify code |
| 5968 | Verified | 3.1 | Tech | S range to `0 <= S <= L-1` to match 5.1.7 |
| 6306 | Held | 5.1.7 | Tech | Separates decoded R' from encoding R (editorial) |
| 6348 | Verified | 3.4 | Tech | Writes `[2^c] R` notation |
| 8197 | Verified | 5.1.4 | Tech | Fixes cross-reference to Edwards-revisited |
| 5519 | Verified | 5.1.7 | Editorial | `s` to `S` |
| 6851 | Verified | 8.7 | Editorial | IFU to IUF |
| 7031 | Held | 7.1 | Tech | Adds Taming vectors 100-111; verifier says adds constraints, not a fix |

No verified erratum changes point decoding (non-canonical y or x=0 sign bit) or the RFC 7.1 test vectors.

## Sources
- https://www.rfc-editor.org/rfc/rfc8032.txt: RFC 8032 (Jan 2017). Read s5.1, s5.1.1, s5.1.3, s5.1.7, s6, s7.1, App. A.
- https://errata.rfc-editor.org/rfc8032: errata list (summarized). Redirects from www.rfc-editor.org/errata/rfc8032.
- https://nvlpubs.nist.gov/nistpubs/FIPS/NIST.FIPS.186-5.pdf: FIPS 186-5 (3 Feb 2023), s7.3 and s7.7 read from page images. Landing page https://csrc.nist.gov/pubs/fips/186-5/final.
- https://eprint.iacr.org/2020/1244: Taming the many EdDSAs (SSR 2020, DOI 10.1007/978-3-030-64357-7_4). Abstract only; last revised 2021-12-02 per search snippet.
- https://ar5iv.labs.arxiv.org/html/2308.15009: arXiv 2308.15009 (2023), summarizes the Taming paper and quotes RFC/FIPS on non-canonical encodings.
- https://github.com/jedisct1/ed25519-speccheck: 12 vectors, README (archived 2024-02-22).
- https://pkg.go.dev/c2sp.org/CCTV/ed25519: C2SP CCTV page; non-canonical rules and common practice.
- https://tip.golang.org/src/crypto/ed25519/ed25519_wycheproof_test.go and https://go.googlesource.com/go/+/refs/heads/master/src/crypto/ed25519/ed25519vectors_test.go: Go tests (Wycheproof and CCTV loading; NonCanonicalR and LowOrderResidue expectations).
- https://docs.rs/ed25519-dalek/2.2.0/src/ed25519_dalek/verifying.rs.html: ed25519-dalek 2.2.0 verify and verify_strict doc comments.
- https://github.com/C2SP/wycheproof: repository page (directory layout inconsistent).

## Ten-line verifier decision summary
1. Equation: cofactored `[8][S]B = [8]R + [8][k]A` (FIPS 186-5 and Taming). Cofactorless is a strict subset; do not mix.
2. S must satisfy `0 <= S < L` (FIPS: `0 <= t < n`); reject before any point work.
3. Decode A and R; reject any decoding failure (fail closed).
4. Reject y >= p (non-canonical) for both A and R.
5. Reject x = 0 with sign bit 1.
6. k = SHA-512(R || A || M) as a little-endian integer (RFC 8032 s5.1.7 step 2, no mod L). Reduction mod L does not change the cofactored result (inference); test speccheck 5.
7. Small-order A: not required by any standard; reject it for strong binding (Taming). Decide and document.
8. Non-canonical R: RFC and FIPS say reject; ref10-style libraries also reject. Reject.
9. Test: RFC 8032 s7.1 (5 vectors), speccheck 0-11, Wycheproof, CCTV; expectations must match your policy.
10. Constant-time arithmetic is out of scope here; all verification inputs are public.
