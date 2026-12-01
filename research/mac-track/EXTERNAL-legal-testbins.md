# EXTERNAL research: legal status and test-binary toolchain (mac-track)

Raw notes. Research only, not legal advice. Read date for every source: 2026-12-01.
Marking: CONFIRMED = text read in a fetch or search result. PARTIAL = only a fragment or secondary summary was read. UNVERIFIED = from memory or not read this session.

## Fetch and search failures (important)

- developer.apple.com/support/terms/apple-developer-agreement/ returned a "Page Not Found" page. No text read.
- developer.apple.com/terms/ fetched. It links the Xcode and Apple SDKs Agreement at https://www.apple.com/legal/sla/docs/xcode.pdf but the summary did not include its text.
- https://www.apple.com/legal/sla/docs/xcode.pdf fetched as PDF. Returned binary content; no readable section text. A copy was saved by the fetch tool under the session tool-results folder (not in the repo).
- apple.com/legal/sla/ fetched. Returned the index page only, with no macOS SLA text.
- Search for macOS Tahoe SLA "Apple-branded hardware" clause: no macOS SLA text returned. Only Keynote and visionOS SLA fragments (see section 2 below).
- supremecourt.gov 18-956 PDF fetched: binary, not readable. Fallback to law.cornell.edu text worked (section 3).
- EUR-Lex 2009/24/EC fetch returned empty content. No article text read.
- curia.europa.eu C-406/10 redirected to infocuria; the redirected fetch was not completed. No text read.
- lld.llvm.org/MachO/index.html fetched: no option-level content. ld64-vs-lld page fetched (partial, see section 5).
- apple.com/legal/opensource/APSL-2.0.txt: HTTP 404. Not read.
- winehq.org/license: HTTP 403. Not read.
- raw.githubusercontent.com (Swift LICENSE, ICU LICENSE, libc++ LICENSE.TXT): connection reset (ECONNRESET). Not read.
- Apache-2.0 license page fetched successfully (CONFIRMED, section 7).

## 1. Xcode and Apple SDKs Agreement

Status: PARTIAL. Section numbers below come from one search snippet of an unofficial copy, not from the official text.

- Official location (CONFIRMED as a link on developer.apple.com/terms, read 2026-12-01): https://www.apple.com/legal/sla/docs/xcode.pdf
- Search snippet (PARTIAL, search result 2026-12-01, source apple.com.cn copy of the same PDF: https://apple.com.cn/legal/sla/docs/xcode.pdf):
  - Section 2 titled "Internal Use License and Restrictions"; 2.1 "Authority to Enter into Agreements".
  - Grant wording: "a limited, non-exclusive, personal, revocable, non-sublicensable, non-transferable, and internal use license" (quote is over 15 words; short phrase: "non-transferable, and internal use license").
  - Libraries for non-iOS/watchOS/tvOS apps: the snippet says the "Application" definition excludes libraries for iOS, watchOS or tvOS apps, which "can be developed by You only under the terms of the Apple Developer Program License". Section number not shown.
  - Defined term "macOS SDK" appears in the preamble: "Apple-proprietary Software Development Kits (SDKs)".
- Not confirmed (UNVERIFIED): whether headers and .tbd stubs are named explicitly; whether output may be used only for Apple platforms; any clause on running the SDK on non-Apple hardware. Developer forum thread (https://developer.apple.com/forums/thread/114179) notes that the Linux cross-compile question is a legal question not settled by forum answers.
- Action: read the PDF text directly (pdftotext on a downloaded copy in a scratch folder) and grep for "Apple-branded", "Apple hardware", "non-Apple", "header", "stub", "output". Do this before any claim is written into project docs.

## 2. macOS Software License Agreement (macOS 26 Tahoe / 27)

Status: NOT CONFIRMED for macOS. Only fragments from other products.

- apple.com/legal/sla/ index fetched: no macOS text (URL read 2026-12-01).
- Search snippet (PARTIAL, Keynote SLA, https://images.apple.com/legal/sla/docs/Keynote.pdf, read via search 2026-12-01): "Apple Software is supported only on Apple-branded hardware that meets specified system requirements". This is NOT the macOS SLA; do not cite it as macOS text.
- Search snippet (PARTIAL, visionOS 26 SLA, https://www.apple.com.cn/legal/sla/docs/visionOS26.pdf): the license does not allow the software on more than one Apple-branded device at a time. Different product.
- macOS Tahoe 26 guide pages say use of the device means accepting the software licence terms at Software License Agreements (support.apple.com guide, read via search 2026-12-01). Pointer only.
- Question "does macOS SLA say anything about running macOS applications elsewhere": NOT ANSWERED. Need the macOS 26 SLA text from apple.com/legal/sla (select macOS). Note the project does not ship macOS itself, so the clause to check is the one on running macOS software on non-Apple hardware, and whether it restricts running third-party or non-Apple binaries (it is about the OS, not about apps).

## 3. Reimplementing APIs: legal status

### Google LLC v. Oracle America, Inc., 593 U.S. ___ (2021), No. 18-956 (CONFIRMED)
- Source: https://www.law.cornell.edu/supremecourt/text/18-956 (read 2026-12-01). The PDF at supremecourt.gov/opinions/20pdf/18-956_d18f.pdf was binary and not readable.
- Holding: Google's copying of roughly 11,500 lines of declaring code from the Sun Java API was a fair use as a matter of law. The Court assumed without deciding that the code was copyrightable.
- Key sentence: "Google's copying of the Sun Java API was a fair use" (11 words).
- Vote 6-2. Dissent: Justice Thomas, joined by Justice Alito. Justice Barrett took no part. Opinion by Justice Breyer.
- Scope limit: the decision is about this copying of declaring code in this context. It does not say API declarations are unprotectable in general.

### EU Software Directive 2009/24/EC (PARTIAL / UNVERIFIED)
- Official text: https://eur-lex.europa.eu/legal-content/EN/TXT/?uri=CELEX:32009L0024 (fetch returned empty; text not read).
- From memory, UNVERIFIED: Art. 1(2) says ideas and principles underlying a program, including interfaces, are not protected. Art. 5(3) on functionality/analysis. Art. 6 allows decompilation for interoperability under conditions (indispensable, limited to necessary parts, not used to develop a substantially similar program, not used in a way that prejudices the rightholder). Must verify text before citing.

### CJEU C-406/10 SAS Institute v. World Programming (2 May 2012) (UNVERIFIED)
- Source: curia redirect not completed; not read this session.
- From memory, UNVERIFIED: functionality, programming language and data file formats are not protected by copyright in the program; studying and observing a program to reproduce its functionality is lawful if no copy of the code or documentation is used beyond what the licence permits.

### Wine (LGPL) and Darling (GPL-3)
- Darling: own homepage (darlinghq.org, search result 2026-12-01) says the project is developed on GitHub and distributed under GPL v3. Kernel component: a modified XNU (APSL) wrapped in a GPL Linux kernel module (search result summary, PARTIAL).
- LWN (https://lwn.net/Articles/975908/ and https://lwn.net/SubscriberLink/794871/30a740aea0b6c9cc/, read via search 2026-12-01) reports Darling's position: it uses only parts of Darwin released as free software and so does not violate the EULA. A contributor disagreed, and LWN noted it is unclear this extends to the kernel module. (Secondary report.)
- Wine license page: not read (403). From memory, UNVERIFIED: Wine is LGPL-2.1 or later.

### Apple legal action against Darling or similar
- Search (2026-12-01) found no report of a cease-and-desist or lawsuit against Darling. Not confirmed either way; primary sources not found. Facts only: no such action found in the sources read.

## 4. Headers and APSL 2.0

- Apple SDK headers: copyrightability NOT CONFIRMED in this session. Under Google v. Oracle the Court assumed copyrightability; it did not decide it. Declaring code and interfaces are treated as functional. Whether a clean-room project may write its own headers with the same function names and struct layouts is a legal question not answered by the sources read. Layouts and names are often required for binary compatibility; that is a functional/interop argument, not a settled rule (UNVERIFIED).
- APSL 2.0: URL 404 (not read). From memory, UNVERIFIED: APSL 2.0 covers modifications/derivative works of covered code and requires source disclosure for those; reading source to learn behaviour without copying code is commonly treated as "reference" rather than "derivative", but APSL 2.0 text should be checked for reference-only wording before deciding. Note for project: keep a written clean-room process (no copying of APSL source into C2O).
- Darling's note above: APSL is described as free-software licensed but incompatible with GPL per FSF (LWN secondary, PARTIAL).

## 5. Building test Mach-O binaries without Apple's SDK (LLVM lld)

Status: PARTIAL. The lld docs read this session did not list option-level details.

- https://lld.llvm.org/MachO/index.html (CONFIRMED read 2026-12-01): lld's Mach-O linker is described as "a drop-in replacement for Apple's Mach-O linker, ld64, that accepts the same command line arguments." Usage: `-fuse-ld=lld --ld-path=/path/to/ld64.lld`.
- https://lld.llvm.org/MachO/ld64-vs-lld.html (PARTIAL, read 2026-12-01): differences include dead-strip-duplicates default (LLD does the opposite of ld64), -no_deduplicate also disables string merging in LLD, ObjC duplicate symbol handling differs, aliases resolved differently, hermetic ZERO_AR_DATE default, and missing MH_SUBSECTIONS_VIA_SYMBOLS treated as monolithic.
- Not confirmed from sources read: -static, -e, -dylib, -fixup_chains, -adhoc_codesign, -platform_version, linking against .tbd or .dylib, LC_UNIXTHREAD support, and the LLVM 19/20/21 status for each. Treat each as UNVERIFIED until checked against `ld64.lld --help` on the installed LLVM and the lld-macho sources.
- Search snippet (PARTIAL, search 2026-12-01): Chromium uses lld for macOS and iOS builds; one Chromium doc says LTO support in LLD for macOS is not complete (https://chromium.googlesource.com/chromium/src/+/f50f4894dea1be4945ef214ba8ae544d613fb69e/docs/mac_lld.md, dated older snapshot).
- Search snippet (PARTIAL, informal GitHub comment, not Apple docs): on arm64 the kernel requires executables to use the dynamic linker; static executables are allowed on x86_64 only. UNVERIFIED. Must test directly on a Mac.
- Search snippet (PARTIAL): lld's Mach-O port ad-hoc signs arm64 executables to match ld64 (discourse / reviews.llvm.org D97994 area).
- Practical plan (not sourced; test required): build with `clang -target arm64-apple-macos -nostdlib -ffreestanding` and `-fuse-ld=lld --ld-path=...`, then inspect with `otool -l` and check whether the load commands use LC_UNIXTHREAD or LC_MAIN. Check each option with `ld64.lld --help` in the pinned LLVM version.

## 6. Apple toolchain (ld-prime) and static arm64 executables

Status: PARTIAL.

- Search results (2026-12-01), Apple developer forums and other threads: on Apple silicon, unsigned arm64 code is killed (SIGKILL, "Code Signature Invalid"). One Apple DTS engineer says all code on Apple silicon must be signed; ad hoc signing is fine if not distributing (https://developer.apple.com/forums/thread/825362 and related threads, read via search 2026-12-01).
- Linker-added ad-hoc signature is generally enough, unless a later step modifies the binary. Re-sign after post-processing: `codesign -f -s - <binary>` (GNU bug 44774 and Go issue 63997 are examples, read via search).
- Static executables with ld-prime: NOT CONFIRMED. Whether `-static -e _start -nostdlib` builds and runs on current macOS arm64 is UNVERIFIED. The informal GitHub comment above says the arm64 kernel requires dynamic linker use. Test on the Mac with: `clang -target arm64-apple-macos -nostdlib -static -e _start`, then `codesign -s -` if needed, and `./binary`.
- Ad-hoc signing is automatic on Apple-silicon toolchain output: PARTIAL (linker-signed by default per search summary); verify with `codesign -dv`.

## 7. Licences (ship or port candidates)

- Apache License 2.0: CONFIRMED by fetch of https://www.apache.org/licenses/LICENSE-2.0 (read 2026-12-01).
- Swift runtime and stdlib: Apache-2.0 with Runtime Library Exception. UNVERIFIED (raw.githubusercontent fetch failed with connection reset). Source to check: https://github.com/swiftlang/swift/blob/main/LICENSE.txt
- swift-corelibs-foundation: Apache-2.0 (UNVERIFIED; check its LICENSE.txt).
- ICU: Unicode License (UNVERIFIED; fetch failed). Check icu4c/LICENSE.
- libc++, libc++abi, compiler-rt: Apache-2.0 with LLVM Exception (UNVERIFIED; fetch failed). Check libcxx/LICENSE.TXT.
- FreeBSD libc: BSD-2/BSD-3 clauses per file (UNVERIFIED from memory). Project clean-room rules forbid copying from BSDs; licence recorded only.
- musl libc: MIT (UNVERIFIED from memory; check COPYRIGHT).
- APSL 2.0: see section 4 (UNVERIFIED; URL 404).

## Open items for the next pass

1. Download the Xcode and Apple SDKs Agreement PDF into a scratch folder and extract text (pdftotext); grep for section 2 and the hardware/header/output wording.
2. Obtain the macOS 26 SLA text from apple.com/legal/sla (macOS entry) and check the Apple-hardware and running-elsewhere clauses.
3. Retry EUR-Lex 2009/24/EC and CURIA C-406/10 (infocuria URL) for Art. 1(2), Art. 6 and the SAS holding.
4. Retry raw.githubusercontent fetches for Swift, ICU and libc++ licences; retry APSL 2.0 and Wine license at other URLs.
5. Run the lld and codesign tests on a Mac; record `ld64.lld --help` output for the pinned LLVM version.
