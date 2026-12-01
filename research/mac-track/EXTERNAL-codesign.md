# Mac track: LC_CODE_SIGNATURE research (raw notes)

Read date for every source: 2026-12-01. Clean-room: notes are in own words. No code pasted.
Status tags: [verified] = read from the source on 2026-12-01; [unverified] = from memory or inferred, needs a primary-source check.

## Source access log (what worked, what did not)

- apple-oss xnu `osfmk/kern/cs_blobs.h` via raw.githubusercontent.com: ECONNRESET (x2). Via github.com blob URL: HTTP 503. NOT read. Re-try needed.
- opensource.apple.com Security `sigblob.h` (58286.230.21): HTTP 404. NOT read.
- Apple TN3125, TN3126, TN3127, "Mac code signing in depth" (not found as such), Code Signing Guide, Entitlements, Hardened Runtime, Embedding a profile: developer.apple.com pages returned title only or 404. Content NOT read. Treat all Apple developer-doc claims below as unverified.
- llvm MachO.h raw URL: ECONNRESET. NOT read.
- docs.rs apple-codesign 0.27.0 specification.rs (HTML): module doc only, no struct tables.
- Usable verified sources: Go toolchain codesign.go (go.dev), Apple Platform Security guide (support.apple.com), search snippets from LLVM D96164 / Apple DTS forum posts, Apple notarization doc snippets (search result only).

## 1. LC_CODE_SIGNATURE and blob layout

- LC_CODE_SIGNATURE is a linkedit_data_command pointing at the signature inside __LINKEDIT. Fields: cmd, cmdsize, dataoff, datasize. [unverified: numeric cmd value 0x1d; struct fields from memory]
  - Source for "signature lives in __LINKEDIT, pointed to by LC_CODE_SIGNATURE": https://go.dev/src/cmd/internal/codesign/codesign.go and search snippets citing lld D96164 [verified in part]
- SuperBlob: magic 0xfade0cc0 (CSMAGIC_EMBEDDED_SIGNATURE), then length, count, then count index entries of (type, offset). All fields big-endian. [verified: Go codesign.go writes magic 0xfade0cc0, count 1, index entry; byte order big-endian per Go impl and search snippet of cscdefs/cs_blobs]
  - Source: https://go.dev/src/cmd/internal/codesign/codesign.go ; search snippet of opensource.apple.com cscdefs.h
- Slot types (index "type" field):
  - 0 = CodeDirectory [verified via Go]
  - 2 = Requirements [unverified]
  - 5 = Entitlements (XML plist) [unverified]
  - 7 = DER-encoded entitlements [unverified]
  - 0x1000 + n = alternate CodeDirectories (e.g. SHA-256 alongside SHA-1) [unverified]
  - 0x10000 = CMS signature (SignedData, BER, RFC 5652) [unverified; search snippet from apple-codesign docs says CMS SignedData in signature slot]
  - Special hash slots use negative indices in the CodeDirectory (e.g. -1 Info.plist, -2 requirements, -3 resource dir, -5 entitlements, -7 DER entitlements) [unverified, from memory]
- CodeDirectory: magic 0xfade0c02 [verified via Go].
  - Versioned layout. Version constants I recall: 0x20001 (scatter), 0x20100 (scatter offset), 0x20200 (teamID), 0x20300 (64-bit codeLimit), 0x20400 (execSeg fields), 0x20500 (runtime version / pre-encrypt) [unverified]. Go ad-hoc writer uses version 0x20400 [verified].
  - Fields, in base order: magic, length, version, flags, hashOffset, identOffset, nSpecialSlots, nCodeSlots, codeLimit, hashSize, hashType, platform, pageSize, spare, then version-gated fields [unverified ordering beyond the Go writer's set].
  - Go ad-hoc writer (verified): flags 0x20002 (comment says adhoc | linker-signed); hashType 2 = SHA-256; pageSize 12 (log2, so 4 KB); nSpecialSlots 0; nCodeSlots = ceil(codeSize / 4096); codeLimit = codeSize (32-bit); identOffset = fixed header size (88 bytes in Go's struct); hashOffset = identOffset + len(identifier)+1 (identifier is NUL-terminated); execSeg base/limit = text segment; execSegFlags bit 0x1 = main binary.
    - Source: https://go.dev/src/cmd/internal/codesign/codesign.go [verified]
  - Flag values: CS_ADHOC = 0x2, CS_LINKER_SIGNED = 0x20000 [verified via LLVM D96164 review snippet, search only]. https://reviews.llvm.org/D96164 (via search result, not fetched).
  - Hash types: 1 = SHA-1, 2 = SHA-256 [verified: Go uses 2 = SHA-256; SHA-1 = 1 unverified]. SHA-384 / truncated SHA-256 exist [unverified].
  - Page hashes: data split into pages of 2^pageSize bytes (4 KB in Go writer; Apple arm64 binaries commonly use 16 KB pages [unverified]); each page hashed; last page is partial [verified in Go].
  - Hashed range: from file start up to codeLimit, i.e. the file bytes before the signature blob. The signature itself is not hashed [verified in Go: codeLimit = codeSize, signature appended after].
- Total ad-hoc size per Go writer: 20-byte SuperBlob header+index, plus 88-byte CodeDirectory header, plus identifier, plus 32 bytes per page hash [verified in Go].

## 2. Mandatory signing on Apple silicon

- Apple Platform Security guide (rev. published 2021-02-18 per the page): "A Mac with Apple silicon doesn't permit native arm64 code to execute unless a valid signature is attached." An ad-hoc signature satisfies this (no identity, measures the binary only). [verified: https://support.apple.com/guide/security/secebb113be1/web ]
- Same guide: kernel checks CodeDirectory page hashes of translated x86_64 pages as they load; mismatch triggers a remediation policy. It does NOT describe the native arm64 page-hash path. [verified for the text read; the native path is unverified]
- Linker-signed: linkers (lld, Apple ld) emit an ad-hoc CodeDirectory with the linker-signed flag, so arm64 programs run with no extra step. lld added this for arm64 macOS in Feb 2021 (D96164). [verified via search snippets only]
  - https://reviews.llvm.org/D96164 ; https://developer.apple.com/forums/thread/697361 (Apple DTS: flags "adhoc,linker-signed", search snippet)
- Rejection of unsigned arm64 code: AMFI-driven kill, error -67062 seen in forum reports on macOS 15 for nested unsigned code [verified via search snippets, forum threads 825362 / 825378, not fetched].
- What the kernel checks at exec and page-in [unverified in detail]: XNU's code-signing subsystem (cs_* in osfmk/vm) validates the CodeDirectory at exec and validates code pages lazily on page-in against the page hash table. Apple's ld does not change this.
- What AMFI / amfid check [unverified]: AMFI is a kernel-side policy module that enforces entitlement and signing policy at exec and on task ports. amfid is a user-space daemon that performs the trust evaluation (certificate chain, provisioning, trust cache lookup). Restricted entitlements without authorization get the process killed (forum 791996, 706442 snippets).
- Notarization and Gatekeeper: user-space policy (syspolicyd / Gatekeeper). It checks Developer ID chain and a notarization ticket fetched from Apple (stapled ticket optional). Not checked by the kernel at exec. [partially verified via search snippet of Apple notarization page: https://developer.apple.com/documentation/security/notarizing-macos-software-before-distribution (not fetched)]
- Apple's own note in search snippets: ad-hoc signing is not tamper protection, since anyone can re-sign. [verified via forum snippet, low weight]

## 3. Signature and modification

- Any change to a hashed byte breaks the page hash of that page; any change to the CodeDirectory or the signature breaks the signature. [unverified as a stated Apple rule; follows from the design, verified structure in Go]
- codesign -s - (ad-hoc) recomputes the CodeDirectory and replaces the signature blob; it can be run after patching. strip and install_name_tool invalidate signatures; a linker-signed file gets re-signed by these tools [unverified; one LLVM review quote].
- Loader fixups in memory: relocations or chained-fixup pages that are written after mapping do not change the file bytes, so the on-disk hashes still match. Pages that were code and are later written are no longer clean; the kernel stops validating them (and may kill the process if it enforces code-signing on dirty pages) [unverified]. For C2O, which has no Apple kernel: this matters only if C2O chooses to verify hashes itself. Verify against the file image (pre-fixup bytes), not the in-memory pages.
- Practical rule for C2O: if the loader writes fixups into file-backed pages before any hash check, the hash check must run first on the raw file bytes (or the verifier must undo fixups). [design note, unverified against Apple]

## 4. Entitlements

- Storage: XML plist in slot 5 (Entitlements); DER copy in slot 7 (DER entitlements) [unverified slot numbers; the form itself is plausible].
- Apple docs say entitlements are XML plist embedded in the signature [unverified; Apple Entitlements page returned title only].
- Keys that matter for behavior [unverified from memory; Apple pages not read]:
  - com.apple.security.app-sandbox (boolean): enables the App Sandbox. Other com.apple.security.* keys grant capabilities inside it (network.client, files.user-selected.read-write).
  - Hardened runtime exceptions (com.apple.security.cs.*): allow-jit (MAP_JIT writable+exec), allow-unsigned-executable-memory (broader W+X), disable-library-validation, allow-dyld-environment-variables, disable-executable-page-protection, debugger (task_for_pid).
- Hardened runtime flag in the CodeDirectory is the runtime option bit (CS_RUNTIME = 0x10000 in flags) [unverified].
- Restricted entitlements: AMFI rejects binaries that carry entitlements they are not authorized for; processes are killed [forum snippets, low weight].
- Non-Apple OS policy use: C2O can read the plist and map keys to its own capabilities (e.g. map allow-jit to a W+X mapping rule). It is not Apple's enforcement and must not be presented as such. Read-only, parse-only is cheap.

## 5. Recommendation inputs

- Cost of SHA-256 page hashing at load [estimate, unverified]: arm64 with SHA extensions does roughly 1-2 GB/s per core; a 10 MB binary is about 5-10 ms eager, or spread out lazily per page-in. Lazy per-page check on fault is cheaper for big binaries; eager check gives a clear load-time reject. Needs benchmarking on C2O's target.
- Parse-and-ignore: zero cost, but no integrity. Ad-hoc hash check: moderate cost, catches corruption and accidental patching; does not stop a deliberate re-sign (anyone can ad-hoc sign). This matches Apple's own threat model for ad-hoc.
- Verify Apple certificate chains (Developer ID / CMS): feasibility and sense for a third-party OS:
  - Needs Apple root and intermediate CA certificates, plus X.509/CMS/PKCS#7 parsing, plus revocation (OCSP/CRL) and timestamp checks. [unverified requirements list]
  - Notarization ticket validation needs Apple's service or an offline ticket; policy is Apple's, not a local decision.
  - Legal/practical: Apple's root certificates are public, but redistribution terms for bundling them and the notarization policy are not verified here. Ask Lao / check licence before bundling.
  - Sensible? Only if C2O wants to run Developer-ID-signed macOS apps as trusted by Apple's policy. For a new OS, a simpler policy (hash check plus user trust list of signing keys, or no check for unsigned dev binaries) is more predictable.
- Entitlements read-only parse: cheap and useful for capability mapping.

## Unresolved (needs retry)

- Exact CodeDirectory struct field table per version, CSSLOT_* table, CS_* flag table (incl. CS_RUNTIME bit), hash type table. Primary: xnu osfmk/kern/cs_blobs.h (retry raw URL later) and opensource.apple.com Security cscdefs.h / codedirectory.h.
- LC_CODE_SIGNATURE numeric value and linkedit_data_command field order: llvm BinaryFormat/MachO.h (retry).
- TN3125/TN3126/TN3127 contents: all developer.apple.com technote URLs returned title only. Retry or use the Apple Developer app.
- Jonathan Levin (newosxbook) material: not found by search. Not read.
- Kernel vs AMFI vs amfid exact split, and what is checked at page-in on arm64 native code: not confirmed from primary sources.
