# Research: the Mac track (roadmap phase 3)
**Date:** 2026-12-01
**Status:** Approved by Lao (2026-12-01); the open questions below are still open, and the recommended answer stands until Lao says otherwise
**Researcher:** Claude Code (session `mac`, Opus; web research by Haiku agents; reviewed by Sonnet, effort high, and its findings fixed)

## Question
How does C2O run macOS arm64 programs, from a raw-syscall console program
up to an `.app` bundle, as a signed **Mac Support** `.c2pack` (a kernel
module plus our own user-space libraries), without shipping or copying
anything of Apple's? What is the milestone order, what does each need from
the kernel, and how do we test it?

## Context
- Roadmap phase 3 ([docs/roadmap.md](../../docs/roadmap.md)): Mach-O loader,
  Darwin personality, libSystem + dyld, ObjC runtime, Foundation, AppKit,
  `.app` launch, `.dmg`/`.pkg`. ARM64 first; Intel apps wait for the shared
  x86-64 translator (phase 5).
- Earlier overview: [../mac-linux-layers/RESEARCH.md](../mac-linux-layers/RESEARCH.md).
  This brief deepens its "Mac apps" section and settles its *unverified*
  items.
- Hooks that exist (K5, [decision 004](../../docs/decisions/004-processes-personalities-binfmt.md)):
  `struct binfmt { probe; load → exec_image }` and
  `struct personality { name; svc_imm; nr_reg; dispatch(frame) }`, picked
  once at exec; a wrong SVC immediate kills the process.
- K6 (A's, [files.md](../../docs/modules/files.md), decision 005, on `dev`):
  VFS, ramfs, devfs, initfs, console tty, `spawn`/`exec` by path with
  argv (no environment), `/bin/sh`.
- K7 (session `k7`, brief waiting for approval): ELF relocatable kernel
  modules that import only a kernel **export table**, signed `.c2pack`
  packs, registry locks and unregister in part 2.
- Raw notes: [EXTERNAL-local-probes.md](EXTERNAL-local-probes.md) (what this
  session measured on the Mac and checked in the public SDK headers and
  XNU source; **these override the other notes where they disagree**),
  [EXTERNAL-macho.md](EXTERNAL-macho.md), [EXTERNAL-fixups.md](EXTERNAL-fixups.md),
  [EXTERNAL-codesign.md](EXTERNAL-codesign.md),
  [EXTERNAL-darwin-syscalls.md](EXTERNAL-darwin-syscalls.md),
  [EXTERNAL-mach-ipc.md](EXTERNAL-mach-ipc.md),
  [EXTERNAL-dyld-libsystem.md](EXTERNAL-dyld-libsystem.md),
  [EXTERNAL-objc-foundation.md](EXTERNAL-objc-foundation.md),
  [EXTERNAL-bundles.md](EXTERNAL-bundles.md),
  [EXTERNAL-legal-testbins.md](EXTERNAL-legal-testbins.md).
  Many web fetches by the agents failed (GitHub raw and Apple doc pages
  reset or 404); every number this plan relies on was re-checked locally.

## Findings

### Internal: what the kernel lacks for Darwin programs
The kernel plan ends at K7. A program linked against any libSystem (ours
included) needs things no milestone has yet:

| Missing | Who needs it | Today |
|---|---|---|
| `mmap`/`munmap`/`mprotect`, anonymous and file-backed, at fixed or hinted addresses; regions that stay reserved (the 4 GiB `__PAGEZERO`) | dyld (maps every dylib), malloc, every Mac milestone from M2 | none; exec copies the file into fresh pages |
| Programs bigger than 4 MiB | real apps (tens to hundreds of MiB of `__TEXT`) | exec reads the whole file into one heap block (4 MiB); segments capped at 256 MiB |
| An environment block for spawn/exec (`envp`) | every Darwin program (`apple[]` comes after it) | argv only |
| Several threads per process, a futex-style wait (`ulock_wait`/`ulock_wake`) | pthreads, Foundation, GCD (M5 on) | one thread per process |
| Signals with a user trampoline and `sigreturn`, pipes, `dup2`, `kill`, `wait4` | `abort()`, shells, `make`-class programs (M4) | none |
| Per-thread `TPIDRRO_EL0` (Darwin's TLS base) save/restore | libSystem, dyld, ObjC | only `TPIDR_EL0` is switched |
| Per-process personality state and hooks (exec, exit, thread create) | Mach port space, Darwin signal state | `struct personality` has none |
| I-cache sync when a page *becomes* executable through `mmap`/`mprotect` | dyld mapping dylibs (MacxOS HVF lesson) | only at exec |
| Symbolic links, file times, owners/modes in `stat` | framework bundles (`Versions/Current`), `ls -l` | none |
| A window server | AppKit (M9) | none (graphics is roadmap phase 8) |

The Windows track needs almost the same list (memory mapping, threads and
waits, environment). These belong in **native kernel milestones shared by
all foreign tracks**, not inside the Mac pack: see recommendation 9.

### External: what Mach-O programs look like today (measured 2026-12-01)
Built with our own few-line sources on macOS 27.2.1, Apple clang 21
(CLT 27.2) and LLD 23.1.6; details in [EXTERNAL-local-probes.md](EXTERNAL-local-probes.md).
- **A printf hello** from Xcode has 17 load commands: `__PAGEZERO`
  (vmaddr 0, 4 GiB, no access), `__TEXT` at 0x100000000, `__DATA_CONST`,
  `__LINKEDIT`, `LC_DYLD_CHAINED_FIXUPS`, `LC_DYLD_EXPORTS_TRIE`, symtab,
  `LC_LOAD_DYLINKER /usr/lib/dyld`, `LC_BUILD_VERSION` (platform 1),
  `LC_MAIN` (entry offset), `LC_LOAD_DYLIB /usr/lib/libSystem.B.dylib`,
  function starts, data-in-code, `LC_CODE_SIGNATURE` (linker ad-hoc).
  Flags `NOUNDEFS DYLDLINK TWOLEVEL PIE`. Segments are 16 KiB aligned.
- **Fixups:** pointer format 6 (`DYLD_CHAINED_PTR_64_OFFSET`), import
  format 1, page size 0x4000, all binds through `__got` and done eagerly;
  no lazy pointers, no `dyld_stub_binder`.
- **Static binaries:** Apple `ld -static -e _start` makes an 8-command file
  with `LC_UNIXTHREAD` (flavor 6) and no signature or build version.
  **macOS kills it, signed or not.** A raw-syscall program in normal
  dynamic form (links libSystem, imports nothing) **runs on macOS**: that
  file is a differential oracle we can run on both systems.
- **ld64.lld builds Mach-O with no Apple SDK:** our own dylib with install
  name `/usr/lib/libSystem.B.dylib` and an executable linked against it
  come out identical in shape to Xcode's (chained fixups, ad-hoc
  signature). `-static` and `-dylinker` are "not yet implemented" in
  lld 23, so static fixtures need Apple's `ld` (on the Mac) or a small
  writer of our own.
- **Fat files:** big-endian `FAT_MAGIC`, slices 16 KiB aligned; an arm64e
  slice has subtype 2 with the pointer-auth ABI bits set.
- **Import surfaces** (the ABI each layer must provide): a coreutils-class C
  program imports 15 plain libc names (`___error ___stderrp _opendir
  _readdir _stat _getopt _optind ...`; **no `$INODE64`/`$UNIX2003`
  suffixes on arm64**); an ObjC/Foundation program imports ~22 symbols
  including `_objc_msgSend`, `_objc_opt_new`, `_objc_storeStrong`,
  `_objc_claimAutoreleasedReturnValue`, `___CFConstantStringClassReference`
  and the Xcode 15+ constant-literal classes `NSConstantArray` and
  `NSConstantIntegerNumber` (sections `__objc_intobj`, `__objc_arrayobj`,
  `__objc_arraydata`), plus `__objc_stubs`; an AppKit window imports only
  10 symbols because every method goes through `objc_msgSend`: the real
  surface is the selector list. Swift links `/usr/lib/swift/libswiftCore.dylib`.

### External: the Darwin system call ABI (measured and read 2026-12-01)
- **Entry:** `svc`, number in **x16**, arguments x0-x7, result in x0 (x1 for
  a few calls). **Error = carry flag set and x0 = the positive errno**
  (probe: `write(99)` → C=1, x0=9). Success clears carry.
- **XNU ignores the SVC immediate:** `svc #0`, `#1`, `#0x7E`, `#0x80`,
  `#0x81`, `#0xC2` all worked as system calls on macOS. Apple's libraries
  and toolchains always emit `#0x80`.
- **Only the low 32 bits of x16 count**, as a signed int: x16 =
  0x1_0000_0014 ran `getpid` (review probe).
- **Dispatch on x16** (XNU `handle_svc`, read as a spec): `0x80000000` =
  platform call with a selector in x3 (2 = set the thread's TSD base,
  3 = get it); negative = Mach trap, with -3 (`mach_absolute_time`) and -4
  (continuous time) served inline; positive = BSD call.
- **Unknown BSD number → the process gets SIGSYS** (probe: exit status 140).
- **TLS:** `TPIDRRO_EL0` holds each thread's TSD base (read-only at EL0,
  set through the platform call; low bits 0 in every probe). `TPIDR_EL0`
  holds a small value that changes between runs (0x3 and 0x1004-0x1007
  seen): nothing to build on. The older "CPU number in TPIDRRO's low bits"
  write-ups describe earlier releases.
- **Start:** `main(argc, argv, envp, apple)`; `apple[]` follows envp's NULL
  and carries `executable_path=`, `ptr_munge=`, `main_stack=`,
  `executable_file=`, `dyld_file=`, `executable_cdhash=`, `th_port=`, ...
- Numbers for the BSD calls (`SYS_MAXSYSCALL` 558), errno (`ELAST` 107),
  Mach traps (-10 … -100), `mach_msg` options/dispositions/returns and the
  MIG subsystem bases (host 200, mach_port 3200, task 3400, thread_act 3600,
  mach_vm 4800) are tabled in [EXTERNAL-local-probes.md](EXTERNAL-local-probes.md).

### External: dyld, libSystem, the shared cache
- Since macOS 11 the system dylibs exist only inside the dyld shared cache,
  not as files; programs still name them by path
  (`/usr/lib/libSystem.B.dylib`,
  `/System/Library/Frameworks/Foundation.framework/Versions/C/Foundation`).
  Our dyld maps those names to our own files; no cache is needed.
- Two-level namespace: each bind names a dylib by its ordinal in the
  program's `LC_LOAD_DYLIB` list; libSystem.B re-exports its parts
  (libsystem_c, _kernel, _malloc, _pthread, libdyld, ...), so a program
  only ever names libSystem. **One real dylib of ours with that install
  name is enough** for programs that link only libSystem.
- Deployment targets before macOS 12 get the older `LC_DYLD_INFO` opcode
  tables (rebase/bind/lazy-bind) instead of chained fixups. For arm64 the
  oldest target is macOS 11, and many real apps still use it (universal
  apps that also run on older Intel Macs), so our dyld needs both.
- Text-based stubs (`.tbd` v4 YAML / v5 JSON, public via LLVM TextAPI and
  Apple's man page) let programs link against a library without the
  library: we can publish a `.tbd` of our own libSystem made from our own
  export list.
- Thread-local variables use `__thread_vars` descriptors (thunk, key,
  offset) that dyld fills in; the runtime supplies the thunk.

### External: code signatures
- `LC_CODE_SIGNATURE` points at a big-endian SuperBlob (magic 0xfade0cc0)
  holding a CodeDirectory (0xfade0c02: page size, SHA-256 page hashes,
  flags such as ad-hoc 0x2 and linker-signed 0x20000), requirements,
  entitlements (XML and DER) and, for Developer ID apps, a CMS signature.
- On Apple Silicon all code must carry at least an ad-hoc signature; the
  linker adds one. Trust (Developer ID, notarization, Gatekeeper) is
  user-space policy on macOS. Fixups don't break hashes (hashes cover the
  file, not the fixed-up memory).

### External: Mach IPC
- Ports are per-task 32-bit names for kernel-held rights (receive, send,
  send-once, port set, dead name). `mach_msg` moves a header (bits with
  dispositions, size, remote/local/voucher ports, id) plus optional
  descriptors (ports, out-of-line memory). MIG routines are messages whose
  ids start at a per-subsystem base; replies are id + 100.
- Ordinary apps call few Mach APIs directly (`mach_absolute_time`,
  `mach_timebase_info`, `mach_task_self`, `task_info`, `host_statistics`,
  semaphores), and they reach them through libSystem, which is ours. The
  heavy users are **multi-process apps that pass ports between processes**:
  Chromium and every Electron app (bootstrap check-in/look-up, port
  rights in messages, shared memory). Darling runs Mach IPC in a user-space
  server because it sits on Linux; we own the kernel.

### External: the ObjC / Foundation / AppKit path
- Apple's modern ObjC ABI is fixed by what the compiler emits: section
  names, `class_t`/`class_ro_t`, relative ("small") method lists (flag
  0x80000000, since Xcode 12), non-fragile ivar offsets the runtime must
  slide, `__objc_stubs` (Xcode 14+, plain code that jumps to
  `objc_msgSend`), ARC entry points with the `mov x29, x29` marker,
  constant CFStrings (`__cfstring`) and Xcode 15+ constant
  `NSArray`/`NSNumber` literals. `NSObject` itself lives in libobjc.
- Public specs: the clang ARC and Block ABI documents; objc4 (APSL) only
  as a reference for layouts. Byte-exact layouts must be confirmed by
  dumping our own Xcode-built test binaries, since the agents could not
  fetch objc4.
- Licences: swift-corelibs-foundation and the Swift runtime are
  Apache-2.0 with a runtime exception (but today's corelibs Foundation is
  Swift-native and does not provide the ObjC classes Xcode binaries
  link against); CF/CF-Lite are APSL 2.0 (read only); GNUstep is LGPL and
  barred by CLEANROOM.md.
- SwiftUI and most of AppKit sit on closed frameworks; AppKit is the
  largest single job of the track (unchanged from the earlier overview).

### External: bundles and installers
- `.app`: `Contents/{Info.plist, MacOS/, Resources/, Frameworks/,
  _CodeSignature/}`; frameworks use `Versions/A` plus `Current` symlinks.
- Plists: XML or `bplist00` (8-byte magic, object table, offset table,
  32-byte trailer). Icons: `.icns`.
- `.dmg` (UDIF): 512-byte `koly` trailer, a plist of `blkx` chunk tables,
  chunks raw/zero/zlib/bzip2/LZFSE/LZMA; inside is HFS+ (TN1150) or APFS
  (Apple's public *Apple File System Reference*).
- `.pkg`: XAR (`xar!`, zlib XML TOC, heap) holding `Distribution`,
  `PackageInfo`, `Bom`, `Payload` (pbzx-wrapped xz chunks around a cpio
  archive) and optional scripts.

## Sources
Read 2026-12-01. "Local" = checked on Lao's Mac in the public SDK
(`MacOSX.sdk` 27.2) or by our own probe programs.

| Source | URL / place | Key takeaway |
|---|---|---|
| SDK `mach-o/loader.h`, `fat.h`, `fixup-chains.h`, `mach/machine.h` | local | load command, flag, fixup and CPU numbers |
| SDK `sys/syscall.h`, `sys/errno.h` | local | BSD numbers 1-557, errno 1-107 |
| SDK `mach/message.h`, MIG headers in `mach/` | local | mach_msg constants, subsystem bases |
| XNU `osfmk/arm64/sleh.c`, `machine_routines.c`, `mach/arm/traps.h`, `kern/syscall_sw.c` | https://github.com/apple-oss-distributions/xnu (via `gh api`) | x16 dispatch, platform call selectors, Mach trap table |
| Our probe programs | local, macOS 27.2.1 | carry flag, SIGSYS, immediate ignored, TPIDRRO, apple[], static killed |
| lld Mach-O docs | https://lld.llvm.org/MachO/index.html, https://lld.llvm.org/MachO/ld64-vs-lld.html | drop-in for ld64 |
| dyld repo (APSL, reference) | https://github.com/apple-oss-distributions/dyld | chained fixups, TLV, startup |
| TAPI `.tbd` v5 | https://keith.github.io/xcode-man-pages/tapi-tbdv5.1.html | text stubs format |
| Symbol variants note | https://developer.apple.com/library/archive/releasenotes/Darwin/SymbolVariantsRelNotes | `$UNIX2003`/`$INODE64` (not on arm64) |
| clang ARC spec | https://clang.llvm.org/docs/AutomaticReferenceCounting.html | ARC runtime calls |
| clang Block ABI | https://clang.llvm.org/docs/Block-ABI-Apple.html | block layout and flags |
| objc4 (APSL, reference) | https://github.com/apple-oss-distributions/objc4 | runtime layouts (not fetched; confirm by dumping) |
| Swift licence | https://github.com/swiftlang/swift/blob/main/LICENSE.txt | Apache-2.0 + runtime exception |
| Go codesign writer | https://go.dev/src/cmd/internal/codesign/codesign.go | ad-hoc CodeDirectory fields |
| Mach overview (archive) | https://developer.apple.com/library/mac/documentation/Darwin/Conceptual/KernelProgramming/Mach/Mach.html | ports, rights |
| Darling internals (facts only) | https://docs.darlinghq.org/internals/darlingserver/index.html | user-space Mach server design |
| Bundle types, TN2206 | https://developer.apple.com/library/archive/documentation/CoreFoundation/Conceptual/CFBundles/BundleTypes/BundleTypes.html | `.app` and framework layout |
| TN1150 (HFS+) | https://developer.apple.com/library/archive/technotes/tn/tn1150.html | HFS+ on-disk format |
| Apple File System Reference | https://developer.apple.com/support/apple-file-system/Apple-File-System-Reference.pdf | APFS on-disk format |
| XAR format | https://github.com/mackyle/xar/wiki/xarformat | `.pkg` container |
| LZFSE | https://github.com/lzfse/lzfse | BSD-3 reference codec |
| Google v. Oracle (2021) | https://www.law.cornell.edu/supremecourt/text/18-956 | reimplementing declaring code was fair use |
| Xcode and SDK agreement | https://www.apple.com/legal/sla/docs/xcode.pdf | **not read** (PDF did not load); see open question 8 |

## Recommendation

### 1. Shape of the Mac Support pack
```
mac.c2pack
  module   darwin.ko        Mach-O binfmt + Darwin personality + Mach ports
  library  /usr/lib/dyld    our dynamic loader (a Mach-O file)
  library  /usr/lib/libSystem.B.dylib, libobjc.A.dylib, libc++.1.dylib (later)
  library  /System/Library/Frameworks/{CoreFoundation,Foundation,AppKit}.framework/...
  file     .tbd stubs of our libraries (for building against them)
```
- Pack files install under the pack's own root (for example
  `/packs/mac/root/usr/lib/dyld`), never at C2O's real `/usr/lib`, which a
  Linux pack will want. Darwin processes see that root through a **path
  overlay** (recommendation 6).
- The **kernel part stays small**: parse and map the main executable and
  dyld, the Darwin system call table, Mach ports. **dyld, every dylib and
  all frameworks are user space**, like on macOS. The kernel never applies
  fixups.
- Everything in the pack is our own code built with clang + ld64.lld on the
  box. No Apple binary, header or `.tbd` is shipped or committed.

### 2. Mach-O in the kernel binfmt: what we accept
- **Probe** (sees at most 256 bytes and no file size, `binfmt.h`):
  `MH_MAGIC_64` (0xfeedfacf, little-endian) with `CPU_TYPE_ARM64`, or
  `FAT_MAGIC` / `FAT_MAGIC_64` (big-endian 0xcafebabe/0xcafebabf) with a
  slice count of 1-16 (a Java class file has its minor version there, 0-3
  in practice; still a heuristic) and a sane first entry. **Everything else
  is checked in `load`**, which has the whole file: every slice inside the
  file, aligned to its `align`, no overlaps, and each slice's own header
  agreeing with its table entry (cputype and subtype).
- **Fat files:** pick the `CPU_TYPE_ARM64` slice whose subtype, masked with
  `~CPU_SUBTYPE_MASK` (the high byte holds capability bits), is ALL or V8.
  If only arm64e (subtype 2) or x86-64 slices exist, refuse with an error
  that says why (`arm64e needs pointer authentication`,
  `Intel app: needs the x86-64 translator`). **The same arm64e refusal
  applies to thin files.**
- **Main executable:** `MH_EXECUTE`, arm64, `ncmds`/`sizeofcmds` inside the
  file, every command's `cmdsize` a multiple of 8 and inside
  `sizeofcmds`. Unknown commands are skipped **unless they carry
  `LC_REQ_DYLD` (0x80000000), which is refused**, the rule dyld follows.
  Also refused: more than one `LC_MAIN`, `LC_UNIXTHREAD` or
  `LC_LOAD_DYLINKER`; both `LC_MAIN` and `LC_UNIXTHREAD`; an
  `LC_UNIXTHREAD` whose flavor isn't 6 or whose count isn't 68 words;
  `LC_ENCRYPTION_INFO(_64)` with a non-zero `cryptid` and segments flagged
  `SG_PROTECTED_VERSION_1` (0x8): their bytes are ciphertext (App Store
  encryption) that only Apple's kernel can read. `__TEXT` must start at
  file offset 0 and cover the header and load commands (dyld reads them
  through the mapping).
- **Segments (`LC_SEGMENT_64`):** `fileoff + filesize` inside the slice,
  `filesize <= vmsize`, **vmaddr, vmsize and fileoff 16 KiB aligned**
  (what Apple's linkers emit; with 4 KiB alignment two segments with
  different protections could share the 16 KiB page a program believes in,
  and an `mprotect` rounded to 16 KiB would change the neighbour), no
  overlaps, no wrap, `initprot` a subset of `maxprot` and never W+X;
  `maxprot` is kept and enforced by later `mprotect`. A segment with
  `vmaddr 0`, file size 0 and no access (`__PAGEZERO`) is a
  **reservation**: nothing is mapped and nothing may ever be mapped there
  (needs the VM reservation in recommendation 9), and it counts toward
  neither `USER_IMAGE_MAX` nor `EXEC_MAX_SEGS`. `__LINKEDIT` is mapped
  read-only for dyld. Sections are not needed by the kernel.
- **Entry:**
  - `LC_UNIXTHREAD` (flavor `ARM_THREAD_STATE64` = 6) and **no**
    `LC_LOAD_DYLINKER`: a static program. Only `pc` is taken (inside an
    executable segment); every other register starts at 0 and `sp` is the
    kernel's. Static PIEs and static files with `LC_DYLD_*` commands are
    refused (nothing would apply their fixups).
  - `LC_LOAD_DYLINKER` + `LC_MAIN`: the kernel maps the executable at
    0x100000000 + slide (a fixed slide in M2, random in M3) and **maps our
    dyld instead of the named path** (any name other than `/usr/lib/dyld`
    is refused), then starts dyld. `LC_MAIN`'s entry offset is dyld's
    business.
- **Platform:** when `LC_BUILD_VERSION` (or the older
  `LC_VERSION_MIN_MACOSX`, 0x24, from older toolchains) is present it must
  say macOS (platform 1); Mac Catalyst (6) and the others are refused for
  now. Static files with neither (Apple `ld -static` writes none) are
  accepted. A `minos` newer than the version we claim is logged, not
  refused.
- **`LC_CODE_SIGNATURE`: ignored by the kernel.** It only checks that
  `dataoff`/`datasize` lie inside `__LINKEDIT` and the file; it never
  parses the blobs (no extra attack surface for nothing). Parsing the
  SuperBlob, CodeDirectory and entitlements is a user-space tool's job
  (a `macho-info` command, and later an optional ad-hoc page-hash check
  run by dyld or the Hub). **Never** verify Apple certificate chains: trust
  in C2O comes from C2O's own signatures (packs) and the user.
- **Pointer formats** (dyld's job, listed here because they decide what
  we refuse): accept 6 (`64_OFFSET`) and 2 (`64`); refuse every arm64e
  format (1, 9, 12, ...) and the 32-bit, kernel and shared-cache formats.
  Old `LC_DYLD_INFO(_ONLY)` opcode tables are accepted by dyld from M3.
- **arm64e is out** until the kernel's PAuth item lands (per-process keys);
  then it becomes its own milestone. Third-party apps are arm64 in
  practice; Apple's own binaries (which we never run) are arm64e.

### 3. The Darwin personality and its gate
- **Proposed gate: `svc #0x80`, number in x16.** That is what Apple's
  toolchain and libraries emit and what any program with inline system
  calls uses. It doesn't collide with native (`#0xC2`/x8) or test
  (`#0x7E`/x16). **The coordinator assigns it in the STATUS.md registry.**
- XNU ignores the immediate, so a rare hand-written program using `svc #0`
  runs on macOS but is killed by our gate check. Keep the strict check (it
  is what catches a process running another ABI's code) and make the kill
  message name the immediate, so such a program is easy to spot. If one
  ever matters, a personality flag "any immediate" is a small change.
- **Dispatch exactly like XNU**, on **the low 32 bits of x16 as a signed
  int** (upper bits ignored, as XNU does): 0x80000000 → platform call (x3 = 2
  set TSD base into `TPIDRRO_EL0`, 3 = get); x16 < 0 → Mach trap; x16 > 0 →
  BSD call. Results: carry clear + x0 (and x1) on success; **carry set +
  positive Darwin errno in x0** on failure (the dispatcher writes PSTATE.C
  in the saved SPSR). Unknown BSD numbers kill the process (SIGSYS
  status); unknown Mach traps return `KERN_INVALID_ARGUMENT` (4), as
  XNU's `kern_invalid` does.
- **Translation happens in the kernel module:** Darwin numbers, structs
  (`stat64`, `dirent` for `getdirentries64`, `timeval`, `termios`) and
  errno map onto the native VFS/process code. Our libSystem's system call
  layer is then a thin, testable list of `svc #0x80` stubs, and a raw
  syscall fixture checks the kernel side alone.
- **The table grows only by what our libSystem and the fixtures use**, with
  XNU's numbers and layouts. Because libSystem is ours, most of Apple's 557
  calls (psynch, workq, kevent qos, proc_info, ...) are never needed: we
  pick simpler ones. Planned set per milestone:

  | Milestone | BSD calls (number) | Mach / other |
  |---|---|---|
  | M1 | exit 1, write 4, getpid 20 | - |
  | M2 | read 3, open 5, close 6, mprotect 74, munmap 73, pread 153, mmap 197, lseek 199, fstat64 339, issetugid 327, getentropy 500, sysctlbyname 274 (a short read-only list: `hw.pagesize`, `hw.ncpu`, `kern.osrelease`, ...) | platform 0x80000000 (x3 = 2/3), trap -3 (`mach_absolute_time`, in ns) and -89 (timebase 1/1) |
  | M3 | access 33, readlink 58, ioctl 54 (`TIOCGWINSZ`, `TIOCGETA` for isatty), fcntl 92 (`F_GETFD/SETFD`, `F_GETFL`, `F_GETPATH` for getcwd), writev 121, rename 128, mkdir 136, rmdir 137, unlink 10, chdir 12, gettimeofday 116, getuid 24 (and geteuid/getgid family), stat64 338, lstat64 340, getdirentries64 344, openat 463, fstatat64 470 | - |
  | M4 | fork 2 or posix_spawn 244, execve 59, wait4 7, kill 37, pipe 42, dup2 90, sigaction 46, sigprocmask 48, sigreturn 184, getrlimit 194, select 93 | - |
  | M5 | bsdthread_create 360 / terminate 361 / register 366, thread_selfid 372, ulock_wait 515, ulock_wake 516, `__pthread_kill` 328 | traps -26 to -31 (reply port, thread/task/host self, mach_msg), port traps -16 to -25, vm traps -10 -12 -14 -15, semaphores -33 to -39, -90 |
  | M8 | kqueue 362, kevent64 369 | mk_timer -91 to -95 |

- **Page size:** C2O maps 4 KiB pages; Darwin arm64 programs expect 16 KiB
  (`hw.pagesize`, `vm_page_size`). Report **16384** to Darwin processes:
  every Mach-O segment is 16 KiB aligned, so 4 KiB mapping underneath is
  invisible, and a program that rounds to 16 KiB still works on a 4 KiB
  kernel (the reverse would not).
- **Time:** EL0 can't read the counter on C2O (`CNTKCTL_EL1 = 0`), so
  `mach_absolute_time` is the -3 trap and returns nanoseconds; our
  libSystem reports a timebase of 1/1. No commpage: Apple's libraries read
  the commpage, ours don't, and compiled programs never do directly.
- **`TPIDRRO_EL0` is per thread and readable by EL0**, so once any Darwin
  thread sets it, the kernel must write it on **every** switch for every
  thread (0 for native and other personalities) and zero it at exec;
  otherwise one process reads another's TSD pointer. Small, generic, part
  of K-c.
- **Darwin values that differ from C2O's**, translated at the edge: signal
  numbers (SIGBUS 10, SIGSYS 12, SIGUSR1 30, ...), `wait4` status encoding
  (`WIFEXITED`/`WTERMSIG` bits, not C2O's `code & 0xff` and negative kill
  statuses), errno. Apple's arm64 ABI lets code use 128 bytes below `sp`
  (red zone, *unverified* exact size), so a signal frame starts below it.

### 4. Where Mach IPC lives
- **In the kernel module**, as a minimal Mach: per-process port name
  spaces, rights with user reference counts, ports with message queues,
  `mach_msg` send/receive with timeouts, port descriptors (moving rights
  between processes) and later out-of-line memory, port sets, dead-name
  notifications. We own the kernel, so a separate server (Darling's
  answer on Linux) would only add a hop and a second place to trust.
- **Kernel MIG servers stay tiny.** `task_info`, `host_info`,
  `host_statistics`, `thread_info`, `mach_vm_*` on yourself and similar
  "ask the kernel about me" calls are answered **inside our libSystem**
  (it recognises its own task/host/thread port names and uses ordinary
  Darwin calls). The kernel only has to serve messages that really cross
  processes.
- **Kernel limits and cleanup** (the module parses hostile `mach_msg`
  data with full kernel rights, which pulls against K7's "modules are
  small glue"): caps on message size, descriptors per message, queue
  length per port, ports and kernel memory per process; every right,
  queued message and out-of-line page freed at process exit; a host fuzz
  of the message parser under ASan plus the name-space model check.
  Out-of-line memory and port sets wait until an app needs them.
- **Why not a user-space server:** rights must be unforgeable and move
  atomically with messages between processes; a server would need the
  kernel to vouch for every sender anyway (Darling gets that from Linux
  sockets), and every message would cost two extra switches. If the Mach
  code grows past a few thousand lines, it should move into the native
  kernel as a reviewed subsystem (Opus review, rule 8) rather than live
  in a pack module: open question 11.
- A user-space **bootstrap server** (`c2o-bootstrapd`, our own) provides
  `bootstrap_check_in` / `bootstrap_look_up` for apps that talk to each
  other (Chromium/Electron). No launchd plists at first.

### 5. dyld and libSystem: our own, clean-room
- **dyld image contract.** ld64.lld can't write `MH_DYLINKER` or static
  files yet, so c2o-dyld is an **`MH_EXECUTE` PIE with no dylib
  dependencies**, built with ld64.lld (`-e _dyld_start`), and the kernel
  accepts `MH_DYLINKER` or such an `MH_EXECUTE` as the interpreter. The
  kernel maps it at a slide of its own choosing, outside the main
  program's range, and jumps to its entry (`LC_MAIN` entry offset, or
  `LC_UNIXTHREAD` pc); x0-x30 zero. Since the kernel never applies
  fixups, **dyld rebases itself first** (walks its own chained fixups in
  code that touches no pointers), with a test that runs dyld at several
  slides. Its own `LC_LOAD_DYLINKER`/`LC_LOAD_DYLIB`, if present, are
  refused.
- **c2o-dyld** (a Mach-O built with ld64.lld): entered with the stack
  `[mach_header of the main program, argc, argv..., 0, envp..., 0,
  apple..., 0, strings]` (XNU's layout, so the contract is familiar);
  maps dependencies with `mmap`, applies chained fixups (formats 2 and 6)
  and, from M3, the old opcode tables (lazy binds bound eagerly), resolves
  through export tries and re-exports with two-level namespaces, handles
  weak imports, `@rpath`/`@executable_path`/`@loader_path`/`LC_RPATH`,
  thread-local descriptors, initializers (`__mod_init_func`,
  `__init_offsets`), then calls `main(argc, argv, envp, apple)` and
  passes its return value to `exit`. Install names map to pack files
  through a table in dyld (`/usr/lib/libSystem.B.dylib` → our file).
  Public dyld API: `dlopen`/`dlsym`/`dladdr`/`dlerror`, `_dyld_image_count`
  and friends, `_NSGetExecutablePath`, `_dyld_register_func_for_add_image`.
  dyld talks to our ObjC runtime through a private interface of our own.
- **Missing symbols:** chained binds are eager, so one missing non-weak
  symbol would stop a launch. Policy: a missing **function** is bound to a
  stub that logs its name and aborts when called, and dyld prints every
  such name at start (the to-do list for libSystem); a missing **data**
  symbol stops the launch with its name.
- More dyld exports programs and runtimes need: `_dyld_find_unwind_sections`
  (libunwind, C++ exceptions), `getsectiondata`, `getsegmentdata`,
  `_tlv_bootstrap`, and `dyld_stub_binder` (see below).
- **libSystem.B.dylib** is **one real dylib** with that install name and
  the full export list programs bind to (re-export sub-libraries only when
  a program names one, such as `libc++.1.dylib` or `libz.1.dylib`). Plain
  arm64 names: `___error` (per thread), `___stderrp`/`___stdoutp`,
  `___stack_chk_guard`/`___stack_chk_fail`, `_NSGetEnviron`/`_NSGetArgv`,
  `getprogname`, the POSIX and BSD functions, Darwin `struct stat`/`dirent`
  layouts. Its C library is a big job: open question 1 decides whether we
  write it all or build on a permissive library.
- **arm64 programs with a deployment target of macOS 11.x** (the oldest an
  arm64 binary can have) get `LC_DYLD_INFO_ONLY` opcode tables and bind
  `libSystem/dyld_stub_binder` through `__got` (review probe), so
  libSystem exports `dyld_stub_binder` even though our dyld binds lazy
  pointers eagerly. Targets of macOS 12+ get chained fixups.
- **Layouts the SDK inlines into programs must match Apple's**, not just
  `stat`/`dirent`: `FILE` (`___stdoutp` users touch fields through macros
  like `getc`), `jmp_buf`/`sigjmp_buf`, `pthread_mutex_t`/`pthread_once_t`
  and their static initializers, the ctype/rune tables behind
  `isalpha`-style macros, `va_list` (a plain `char *` on Apple arm64, not
  AAPCS64's struct). libSystem and every fixture are built for an
  `arm64-apple-macos` target so the compiler uses Apple's ABI (variadic
  arguments on the stack, x18 reserved).
- **Programs that link libSystem but bind nothing else** (the M2 oracle)
  only need dyld to find libSystem and run its initializer.

### 6. Paths: a Darwin root overlay
Mac programs open Apple paths themselves (`/usr/lib/...`,
`/System/Library/...`, `/usr/share/zoneinfo`, `/etc/hosts`). Recommended:
a **per-personality path overlay in the VFS**: after `path_resolve` makes
a path canonical, a Darwin process's absolute paths under a short list of
prefixes (`/usr/lib`, `/usr/share`, `/System`, `/Library/Apple`) are
looked up in the pack root first. It is a small hook in K6's lexical path
code (A's files: a Request goes to A or waits until K6 is on `dev`).
Rules: the overlay is a **read-only union** (creates, writes, renames and
unlinks under those prefixes go to the real tree or fail with EROFS; a
Darwin process can never change the signed pack); `readdir` merges both
with the pack first; `..`, symlinks and `getcwd`/`F_GETPATH` report the
Darwin-side path; dyld opens its libraries by their real pack path, not
through the overlay. The usual Mac locations a program writes exist in
the real tree (`/tmp`, `/var/tmp`, `/private/...` as links, `/Users/<name>`,
`/Applications`, `~/Library/...`). APFS and HFS+ are case-insensitive by
default and ramfs is not: a per-personality case-folding lookup is
probably needed for real apps (*to measure*, open question 3).
Alternative: do the mapping only in dyld and libSystem; simpler, but a
raw-syscall program or a script interpreter sees C2O's real tree.

### 7. ObjC runtime, Foundation, AppKit: the order
1. **libobjc** (M6), our own, Apple ABI: image registration from dyld;
   class realization from `__objc_classlist`; method lists (both big and
   relative); selector uniquing through `__objc_selrefs`; **ivar offset
   sliding** (our `NSObject` decides base sizes); categories, protocols,
   properties; `objc_msgSend`/`objc_msgSendSuper2` in assembly with a
   per-class cache; the ARC entry points the probes listed (plus the
   `mov x29, x29` handshake); autorelease pools; weak references;
   `@synchronized`; exceptions over a C++ ABI and unwinder; the blocks
   runtime (`_NSConcreteStackBlock`, `_Block_copy`). `NSObject` is in
   libobjc, so ObjC programs that use no Foundation are the first tests.
   Tagged pointers are optional: compiled code never looks at tag bits,
   only our own classes do.
2. **CoreFoundation + Foundation subset** (M7), ours, in C/ObjC, grown by
   test programs: constant CFStrings (`___CFConstantStringClassReference`),
   the constant literal classes (`NSConstantIntegerNumber`,
   `NSConstantArray`, and their dictionary/double siblings), toll-free
   bridging, `NSString`/`NSArray`/`NSDictionary`/`NSNumber`/`NSData`,
   `NSLog`, `NSProcessInfo`, `NSFileManager`, `NSURL` (files),
   `NSDate`, plists (XML + binary), `NSJSONSerialization`. Unicode tables
   kept small; full ICU only as an optional pack.
3. **Run loops, GCD, notifications** (M8): libdispatch-compatible queues on
   our threads, `CFRunLoop`/`NSRunLoop`/timers on kqueue + Mach ports,
   `c2o-bootstrapd`, `os_log` to the console.
4. **AppKit subset over the C2O window server** (M9): `NSApplication`
   (`sharedApplication`, `run`, `NSApp`), `NSWindow`, `NSView` drawing,
   events, `NSMenu`, buttons and text fields, colours/fonts/paths on a
   CoreGraphics-like 2D layer, nib loading (keyed-archive bplists),
   `NSPrincipalClass`/`NSMainNibFile`. The selector list in `__objc_selrefs`
   of real apps is the to-do list. SwiftUI is out of scope.
- **Lessons from MacxOS** ([LESSONS-from-MacxOS.md](../../docs/LESSONS-from-MacxOS.md)):
  the old code built its own frameworks for its own apps; here the
  runtime must match bytes Apple's compiler already wrote, so every layout
  is checked against Xcode-built fixtures, not designed. The cache lesson
  becomes a kernel rule: **every page that becomes executable through
  `mmap`/`mprotect` gets `DC CVAU` + `IC IVAU`** (dyld maps code all the
  time), and dyld/runtime tests run several times under HVF. No shared
  scratch buffers in system calls (the SMP lesson) applies to the Darwin
  table too.
- Swift apps need `libswiftCore` (open source, Apache-2.0 + runtime
  exception). Whether we build it from source for C2O is open question 1.

### 8. Bundles and installers
- **M10 `.app` launch:** read `Contents/Info.plist` (XML and binary),
  run `Contents/MacOS/<CFBundleExecutable>` with the bundle as the main
  bundle (`NSBundle`/`CFBundle` resources, `@executable_path/../Frameworks`),
  `.icns` icons; `open Foo.app` in the shell, the Dock once the desktop
  exists.
- **M11 `.dmg` and `.pkg`:** UDIF (zlib, bzip2, LZFSE, LZMA) with a
  read-only HFS+ and APFS reader; XAR + pbzx + cpio; **never run package
  scripts by default** (they expect macOS and run as root). Files inside
  are often transparently compressed (decmpfs, kept in extended
  attributes, on HFS+ and APFS), so the readers need xattrs and decmpfs.
  These are
  file formats more than Mac support: they may live in a formats pack
  (roadmap phase 7) that the Mac pack depends on.

### 9. Kernel work this track needs first (native, shared)
Proposed as native milestones after K7, shared with the Windows and Linux
tracks (the coordinator decides numbering and owners):

| # | What | Needed by |
|---|---|---|
| K-a | **User VM**: region list per process, `mmap`/`munmap`/`mprotect` (anonymous and file-backed private mappings, fixed and hinted), reserved ranges, I-cache sync on becoming executable; exec maps files instead of copying them into one heap block (lifts the 4 MiB limit) | M2 |
| K-b | **Environment block** in spawn/exec (`envp`), and a binfmt/personality interface v2: interpreter (a second image mapped with a slide), per-personality stack builder, initial registers, per-process personality data with exec/exit/thread hooks | M2 |
| K-c | **Threads in a process** + a futex-style wait; `TPIDRRO_EL0` switched per thread | M5 (M3 if libSystem wants a thread for anything) |
| K-d | **Signals** (native first; personalities provide the frame and trampoline), **pipes**, `dup2`, kill from outside | M4 |
| K-e | **Symlinks, owners/modes, times** in the VFS, a persistent disk file system | M3 (`ls -l`), M10 (frameworks), and K7 part 2 already wants a disk |
| K-f | **PAuth** (already on the board) | arm64e, later |
| K-g | **Limits and basics Darwin programs assume**: stacks of 8 MiB (and `LC_MAIN`'s `stacksize`), paths of 1024 bytes and names of 255 (today 256 and 63), 256+ open files (today 32), argument blocks far beyond 1024 bytes / 32 strings, a kernel **CSPRNG** (`getentropy`, the random slide, `ptr_munge`, stack guards: there is no entropy source today), time in nanoseconds (only `clock_ms` is exported), mmap addresses kept below 2^47 for JITs that assume it | M2-M3 |
| K-h | **JIT pages**: `MAP_JIT` and per-thread W^X switching (`pthread_jit_write_protect_np`), which K5's "never W+X" forbids today | JavaScript engines, Electron (open question 12) |
| - | **Window server** (roadmap phase 8 or earlier) | M9 |

The module export table (K7) must then offer the Darwin module: binfmt and
personality registration, VFS calls on behalf of a process, the VM calls of
K-a, thread creation, signal delivery, `uaccess`, `kmalloc`, wait queues,
locks, logging. Recommend K7 group these into a versioned "personality
service" table rather than dozens of loose symbols.

### 10. Milestones
Sizes: S < 500 lines, M 500-2,000, L 2,000-8,000, XL 8,000-30,000,
XXL more. Every milestone follows STATUS.md rule 6 (host tests, boot
cases, Sonnet review, mutation checks, docs) and runs its boot cases
several times under HVF.

| # | Milestone | Depends on | Size |
|---|---|---|---|
| M1 | Static Mach-O hello via raw syscalls | K7 part 2 | M |
| M2 | `LC_MAIN` programs through our dyld v0 + libSystem v0 | M1, K-a, K-b | L |
| M3 | Real dyld + libSystem v1: C/C++ console programs | M2, K-e (stat/links) | XL |
| M4 | Processes and signals: shells and build tools | M3, K-d | L |
| M5 | Threads + Mach ports and messages | M4, K-c | L-XL |
| M6 | Our ObjC runtime (no Foundation yet) | M5 | L-XL |
| M7 | CoreFoundation + Foundation subset | M6 | XXL (grows by tests) |
| M8 | Run loops, GCD, bootstrap server | M7 | XL |
| M9 | AppKit subset over the window server | M8, window server | XXL |
| M10 | `.app` bundle launch (shell `open`, then the Dock) | M7 (console apps), M9 (GUI apps) | M |
| M11 | `.dmg` / `.pkg` open and install | M10, formats work | L |

**M1: static Mach-O hello via raw syscalls**
- Why it exists: nothing real ships static and macOS can't run these files,
  so M1 is **scaffolding**: the Mach-O parser, the Darwin gate and table,
  and the pack plumbing, testable right after K7 while K-a (`mmap`) is
  still being built. If K-a lands first, fold M1 into M2. An `LC_MAIN`
  program is refused cleanly in M1 ("needs dyld") and that refusal is a
  boot case.
- Scope: `darwin.ko` with the Mach-O binfmt (thin and fat, rules of
  recommendation 2, static `LC_UNIXTHREAD` only), the Darwin personality
  (gate `#0x80`/x16, carry-flag errors, SIGSYS-style kill) with exit,
  write, getpid; shipped and loaded as a `.c2pack`.
- Kernel hooks: `binfmt_register`, `personality_register` (and their K7
  unregister + module reference), errno mapping, the saved SPSR's C bit;
  `__PAGEZERO` only needs "map nothing" here.
- Tests: host `test_macho` (good files from Apple `ld`, every refusal:
  truncated at every length, bad `cmdsize`, overlapping or out-of-file
  segments, W+X, unknown `LC_REQ_DYLD`, fat slices out of bounds, arm64e-
  only and x86-64-only fat files, a Java class file) plus a 300,000-input
  ASan fuzz with every accepted image checked against the rules, and
  **`llvm-objdump --macho` on the box as an independent oracle** for what
  the parser reads. Boot: `mac-hello`, `mac-errors` (bad fd → C=1, x0=9),
  `mac-unknown` (x16 = 9999 killed), `mac-gate` (a Darwin program's
  `svc #0xC2` killed, a native program's `svc #0x80` still killed), a fat
  file, pack unload refused while a Mach-O runs.

**M2: `LC_MAIN` programs through our dyld v0 + libSystem v0**
- Scope: kernel maps the executable (fixed slide) and our dyld, builds the
  Darwin stack with `apple[]` (`executable_path=`), handles
  `LC_BUILD_VERSION` and code-signature parsing; system calls of the M2
  row; dyld v0 applies chained fixups (formats 2 and 6), binds against
  libSystem v0's exports trie, runs initializers, calls `main`;
  libSystem v0 has `write`, `exit`, `puts`, a tiny `printf`, the stack
  guard.
- Kernel hooks: K-a (mmap/mprotect/reservation), K-b (interpreter, stack
  builder, envp), platform call into `TPIDRRO_EL0`.
- Tests: **differential**: the Xcode-built raw-syscall program that also
  runs on macOS prints the same bytes on C2O; fixtures with rebases (pointer
  tables), a bind with an addend, a weak import missing at run time; dyld
  host tests for the fixup walker (every chain edge, out-of-segment
  targets, loops, `next` past the page) with an ASan fuzz; `mprotect`
  making code executable under HVF repeatedly.

**M3: real dyld + libSystem v1: C/C++ console programs**
- Scope: full two-level namespace, re-exports, weak/upward dylibs,
  `@rpath` family, opcode tables, TLV, `dlopen`/`dlsym`, random slide;
  libSystem v1: stdio, string, stdlib, malloc, errno, getopt, dirent, stat,
  time, locale "C"; `libc++.1.dylib` for C++ programs; our `.tbd` files.
- Signal-ish calls these tools make before M4 (`sigaction`, `sigprocmask`,
  `getrlimit`, `abort`) get minimal versions: handlers are recorded but
  never run, `abort` ends the process with the SIGABRT status;
  `setjmp`/`longjmp` stay in user space (no `sigreturn`).
- Tests: coreutils-class fixtures (`ls`, `cat`, `wc`, `sort`, `printf`
  formats, a C++ `iostream` hello, `thread_local`), each run on macOS
  first to record expected output; dyld unit tests against hand-made
  dylib graphs (cycles, missing symbols, re-export chains).

**M4: processes and signals**
- Scope: `posix_spawn`/`fork`+`execve`, `wait4`, pipes, `dup2`,
  `sigaction` with the trampoline libSystem passes, `sigreturn`, `kill`,
  `abort`; a POSIX shell-class program and a make-class program.
- Kernel hooks: K-d; Darwin signal frame (`ucontext64`/`mcontext64`).
- Tests: pipelines between Darwin programs and native ones, signal
  delivery during a blocking read, `abort` exit status.

**M5: threads + Mach ports**
- Scope: `bsdthread_*`, ulock waits, TSD per thread; Mach name spaces,
  rights, `mach_msg` with timeouts and port descriptors, semaphores,
  `mach_wait_until`; libSystem's pthreads and Mach wrappers.
- Tests: host model checks of the port name space (rights and
  user-reference counts under random operations, like K6's VFS model);
  boot cases with two Darwin processes passing a port and messages; 1,000
  threads created and joined.

**M6: our ObjC runtime**: as in recommendation 7.1. Tests: ObjC programs
without Foundation (classes, categories, protocols, properties, ARC,
weak, blocks, exceptions, `@synchronized`), each verified on macOS first;
layouts checked by dumping our own fixtures' sections.

**M7: CoreFoundation + Foundation subset**: as in 7.2. Tests: Foundation
fixtures grown one class at a time with macOS-recorded output; a Swift
console hello if open question 1 allows `libswiftCore`.

**M8: run loops, GCD, bootstrap**: as in 7.3. Tests: timers, dispatch
groups/semaphores, a two-process bootstrap look-up.

**M9: AppKit subset**: as in 7.4. Tests: window-server screenshots of
fixture apps compared with reference images, event scripts.

**M10: `.app` launch** and **M11: `.dmg`/`.pkg`**: as in recommendation
8. Tests: bundle fixtures (plists XML and binary, frameworks with
symlinks), damaged plists/dmg/xar fuzzed under ASan, never a script run.

### 11. Test programs: how we get them legally
- **Our own sources only**, in `tests/fixtures/mac/` (assembly and C/ObjC),
  never third-party apps in the repo.
- **Static fixtures** (M1): built on the Mac with Apple `ld -static
  -nostdlib`, no Apple library linked in. They can't run on macOS, so their
  expected output is written by hand.
- **Oracle fixtures** (M2 on): built on the Mac with Xcode clang, run on
  macOS once by a script that records stdout and exit status into
  `expected/`; the same files then run on C2O. The Mac only builds these
  tiny fixtures and runs them; kernel and pack builds stay on the box.
- **Box fixtures**: built with clang + ld64.lld against **our** libSystem
  (no SDK). Because our libSystem uses Apple's install name and symbol
  names, these also run on macOS, so they get oracle output the same way.
- **Real apps** (later): Lao's own downloads, tested locally, never
  committed; the compatibility list on getc2o.com records results.
- Committed binaries are small (about 32 KiB each, mostly 16 KiB padding)
  and each has its source and the command that built it next to it.

### 12. Clean-room additions for the Mac track (to add to docs/CLEANROOM.md)
- **May read as specifications:** the public macOS SDK headers (in Xcode or
  the Command Line Tools) for names, constants and struct layouts; Apple's
  APSL open source (xnu, dyld, objc4, cctools, Libc, CF) for numbers,
  layouts and behaviour; Apple developer docs, technotes and WWDC talks;
  clang/LLVM docs (ARC, Blocks, TextAPI, lld). Record what was read in the
  research notes.
- **Write our own headers.** Constants and field names are facts we may
  use; the header text, comments and code bodies are not. Tables in our
  docs, then our own declarations.
- **May observe:** what macOS does when our own programs run on it (probes
  and oracle runs), and the **symbol names** a binary imports or exports
  (`nm`, `dyld_info`): that is API surface, the same thing the SDK lists.
- **Never:** disassemble or decompile Apple's binaries (dyld, libSystem,
  frameworks, the shared cache, `/usr/lib/swift`) to copy how they work;
  extract the shared cache; ship, commit or load any Apple dylib, framework,
  header or `.tbd`; use Darling (GPL-3) or GNUstep (LGPL) code; dump
  Apple frameworks' private ObjC metadata to clone private APIs (a private
  method gets implemented only when a third-party app's own `__objc_selrefs`
  shows it needs it, and the note says which app).
- **No Apple keys or certificates** in C2O; no attempt to pass Apple's
  signature or notarization checks.
- **Names:** say "runs Mac apps" (describing compatibility); don't use
  Apple logos or present C2O as macOS.

## Test plan sketch
- [ ] Host: `test_macho` (parser, every refusal, 300,000 mutated files
      under ASan/UBSan, accepted images checked against the rules), with
      `llvm-objdump --macho` on the box as an independent reading.
- [ ] Host: dyld's fixup walker and export-trie reader (hand-made and
      fuzzed inputs), compared with `llvm-objdump --macho
      --chained-fixups --exports-trie` on the same files.
- [ ] Host: the Darwin dispatch table fed random numbers and arguments
      against a model (no kernel fault, errno and carry always set together),
      including garbage in x16's upper 32 bits (0x1_0000_0014 is `getpid`,
      0x0000_0000_FFFF_FFE1 is Mach trap -31).
- [ ] Host: `mach_msg` parser fuzz under ASan, the port name-space model
      check, and every right and message freed at process exit.
- [ ] Boot: `TPIDRRO_EL0` set by a Darwin thread is never seen by another
      process (native or Darwin).
- [ ] Boot: one case per milestone feature (listed per milestone), run on
      TCG on the box and several times under HVF on the M3.
- [ ] Differential: every oracle fixture prints the same bytes and exits
      with the same status on macOS and C2O.
- [ ] Pack: `mac.c2pack` installs, loads, refuses to unload while a Mach-O
      runs, and leaves nothing behind when removed.
- [ ] Size report per milestone: pack size, kernel module size, RAM per
      hello-world process (roadmap targets).

## Risks & unknowns
- **The C library and C++ runtime are the hidden giant.** Writing libc,
  libc++/libc++abi, libunwind and a malloc from nothing is years; open
  question 1 decides it.
- **AppKit is unbounded.** Real apps use hundreds of classes; it can only
  grow app by app. SwiftUI is out of reach.
- **Electron/Chromium** need cross-process Mach IPC, shared memory and
  bootstrap: M5 and M8 must be designed for them, not just for single
  programs.
- **Legal texts not read:** the Xcode/SDK agreement PDF and the macOS SLA
  failed to load; what they say about building on and for non-Apple
  systems is unconfirmed (open question 8).
- The arm64e ABI may become common for third-party apps (Xcode 26 offers
  it); then M-arm64e moves up.
- `objc4` layouts are confirmed only by dumping our fixtures; Apple can add
  section kinds in any Xcode (constant literals did in 15).
- Kernel prerequisites (K-a to K-e) are not on anyone's board yet; the
  track stops after M1 without them.
- The static-program stack layout and the signal frame layout are
  *unverified*; each is checked when its
  milestone starts.

## Open questions for Lao
1. **Permissive runtime libraries:** may the Mac pack build on LLVM's
   libc++/libc++abi/libunwind/compiler-rt and LLVM libc (Apache-2.0 with
   LLVM exception), libdispatch and the Swift runtime (Apache-2.0),
   zlib/LZFSE/ICU (permissive), or must every line be ours? CLEANROOM.md
   bans copying "any other OS"; these are toolchain and runtime libraries.
   The answer changes M3 and M6-M8 by multiples.
2. **Gate:** confirm Darwin = `svc #0x80`, x16, strict (other immediates
   killed). The coordinator then writes it in the registry.
3. **Path overlay** for Darwin processes in the VFS (a K6-area change) or
   mapping only inside dyld/libSystem?
4. **Kernel prerequisites K-a to K-e:** who builds them and when (they are
   shared with the Windows track)? M2 can't start before user `mmap`.
5. **Window server timing:** AppKit (M9) needs one; roadmap phase 8 is far.
   Build a simple framebuffer window server earlier, or let the Mac track
   stop at console + Foundation apps until then?
6. **Code signatures:** parse and ignore (recommended), with optional ad-hoc
   page-hash checks later. Apple certificate chains never. OK?
7. **arm64e** refused until PAuth lands: OK?
8. **Legal:** the Xcode/SDK agreement and macOS SLA weren't readable here.
   Are you comfortable building fixtures with Xcode and committing them to
   the public repo, or should fixtures come only from LLVM (ld64.lld) plus
   our own static writer? And is "Mac Support" fine as a pack name?
9. **Swift apps:** how early do they matter (they need `libswiftCore`)?
10. **Oldest macOS target** to support for real apps: chained fixups only
    (deployment target macOS 12+) or also the opcode tables that arm64
    apps targeting macOS 11 carry (recommended, in M3)?
11. **Where Mach IPC lives:** in the Darwin pack module (simple
    packaging, but a big module with full kernel rights) or as a reviewed
    native kernel subsystem that the module only exposes?
12. **JIT:** JavaScript engines and Electron need `MAP_JIT` pages that flip
    between writable and executable per thread. Allow it for Darwin
    processes (a deliberate, narrow W^X exception), and when?

## Next steps
- [x] Lao approves the plan (2026-12-01). Open questions still to answer.
- [ ] Coordinator: assign the Darwin gate in the registry; schedule K-a to
      K-e with the Windows track's needs; add the module-API needs of
      recommendation 9 to K7's export table discussion.
- [x] Section 12 added to `docs/CLEANROOM.md` (2026-12-01).
- [ ] After K7 part 2: M1 with `/tdd-cycle`, starting from a failing
      `test_macho` and the `mac-hello` boot case; Opus for the loader
      (rule 8), Sonnet for fixtures and docs.
