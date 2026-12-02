# 019: our own dyld and libSystem for ordinary Mac programs (Mac track M2)

**Date:** 2026-12-01 · **Status:** accepted (M2; the Mac track plan was approved by Lao)

Research: [research/mac-track/RESEARCH.md](../../research/mac-track/RESEARCH.md)
(recommendations 2, 3, 5 and 6). Module pages: [mac-dyld.md](../modules/mac-dyld.md),
[mac-darwin.md](../modules/mac-darwin.md). Builds on [012](012-mach-o-and-darwin-personality.md)
(M1) and [009](009-personality-services-v2.md)/[010](010-user-vm.md) (K8).

## Decision
- **The kernel maps, dyld fixes up.** The Mach-O parser accepts a dynamic
  program (`MH_EXECUTE`, `MH_PIE`, `LC_MAIN`, `LC_LOAD_DYLINKER` naming
  exactly `/usr/lib/dyld`) as a relocatable image at a **fixed M2 slide**
  (64 MiB; random once K10 has a CSPRNG), with an 8 MiB stack or what
  `LC_MAIN` asks for. The personality's `exec_setup` maps our dyld in place
  of the named one; the kernel never reads fixups.
- **dyld is a file that says it is dyld.** ld64.lld can't write
  `MH_DYLINKER`, so dyld is linked as a PIE with no libraries and patched
  by our tool (`MH_DYLINKER`, `LC_ID_DYLINKER`, an empty `__PAGEZERO`).
  The parser takes `MH_DYLINKER` only with `LC_ID_DYLINKER`, `MH_PIE`, no
  libraries and no dyld of its own; the personality refuses to run one as
  a program and refuses an interpreter that isn't one.
- **dyld goes somewhere new for each program** (16 places, 16 MiB apart)
  and rebases itself first, so the self-rebase is exercised at many slides
  on every boot. The walker it uses reads no pointer from static data;
  a probe pointer proves the rebase happened.
- **XNU's start-up frame**: `[mach_header] argc argv 0 envp 0 apple 0`
  with `apple[0] = executable_path=...`, all registers 0 for dyld. Static
  (M1) programs get the same frame without the header, plus x0-x2.
- **Chained fixups, formats 2 and 6 only**, eager binds. Imports formats
  1-3. Missing function → a named stub that stops the program when called
  (dyld lists them at start: libSystem's to-do list); missing data → the
  launch stops; missing weak → NULL. A function is an import reached only
  through a `__stubs` slot.
- **libSystem v0 is one dylib of our own** with Apple's install name and
  symbol names, built freestanding with clang + ld64.lld, and the layouts
  the SDK inlines into programs measured on macOS 27.2 (`FILE`'s first
  48 bytes with the inline get/put paths always falling through to
  `__srget`/`__swbuf`, `struct stat`, `_DefaultRuneLocale`). Programs link
  against our own generated `libSystem.tbd`, never Apple's.
- **16 KiB pages for Darwin programs** on the 4 KiB kernel: `hw.pagesize`
  says 16384, `mmap` lengths round to 16 KiB, fixed addresses and
  `munmap`/`mprotect` ranges must be 16 KiB aligned. A segment whose size
  ends inside a page owns the whole page (ld64.lld leaves `__LINKEDIT`
  unrounded; macOS maps it).
- **Darwin calls of M2** in the module: read, open, close, lseek, pread
  (seek-read-seek, one thread), mmap/munmap/mprotect (K8b's `vm_*`; no
  `MAP_JIT`, no shared writable file mappings), fstat64 (translated to
  Darwin's 144-byte `stat`), sysctlbyname (read-only: `hw.pagesize`),
  issetugid (0), getentropy (RNDR only; EIO without it until K10, never
  guessable bytes); the platform call sets and
  reads TPIDRRO_EL0; Mach traps -3 (nanoseconds) and -89 (timebase 1/1).
- **Tests are differential where they can be:** fixtures built by Xcode
  clang run once on macOS and their stdout and status are committed; the
  boot cases require the same on C2O.
- **No path overlay in M2**: nothing needed it (dyld opens pack files by
  their real path). It stays K10's.

## Why
The plan's split keeps the kernel small and the hard, format-heavy work in
user space, as on macOS; a bug in dyld or libSystem costs one process.
Writing both ourselves is the clean-room rule, and keeping Apple's names
and layouts is what lets unmodified programs run. Strict refusals with a
message (missing library, data symbol, opcode tables) turn every
incompatibility into a to-do item instead of a crash.

## Consequences
- M3 grows dyld (opcode tables, `@rpath`, re-exports, TLV, `dlopen`) and
  libSystem (the M3 calls) on this base; Mach-O files need `LC_MAIN` +
  PIE to be dynamic.
- The pack is 0.2 (serial 2) with `usr/lib/{dyld,libSystem.B.dylib,libSystem.tbd}`.
- `getentropy` works everywhere and the dyld/main slides become random
  when K10 lands.
