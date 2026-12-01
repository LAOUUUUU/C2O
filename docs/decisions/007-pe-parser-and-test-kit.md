# 007: One PE parser for the kernel module and ntdll; a test kit with no Microsoft files

**Date:** 2026-12-01 · **Status:** accepted (W0)

## Decision
- **One pure PE32+ parser, `packs/windows/common/pe.c`, shared by the
  Windows Support pack's kernel module and our ntdll.** The kernel maps
  images (headers, sections, relocations, page protections); ntdll links
  them (imports, exports, TLS, `.pdata`). Both read the same structures, so
  one checked, fuzzed copy serves both, as the Windows track plan's
  kernel/ntdll split asks. It allocates nothing and calls no library
  function, so it compiles for the freestanding kernel and for a DLL with no
  CRT.
- **Source code for packs lives under `packs/<pack>/`**, outside `kernel/`
  (whose wildcards would build it into the base image), with
  `packs/windows/common/` for code both halves of the Windows pack share.
- **Two views:** the file (for `pe_parse`) and the image view (the file at
  its RVAs, exactly SizeOfImage bytes) for everything after mapping. Every
  walker takes the view's length and refuses a view of any other size.
- **`pe_parse` enforces every rule the mapper relies on** (sections
  page-aligned, ascending, not sharing pages, inside the image and the
  file; no section both writable and executable; the entry point in code;
  directories inside the image), so a mapper given a parsed image need not
  re-check. Where Microsoft's text is loose, we chose the strict reading and
  wrote it down in [modules/pe.md](../modules/pe.md): `e_lfanew` 64..64 KiB
  and 4-aligned; SectionAlignment at least the page size; at most 16 data
  directories; non-empty names under 4,096 bytes; 64 KiB-aligned relocation
  targets; only DIR64 and ABSOLUTE relocations; delay-load descriptors
  RVA-based only.
- **Machine 0xAA64 only.** ARM64X images (also 0xAA64) parse as plain ARM64,
  their ARM64X dynamic relocations unread, as the plan decided. ARM64EC
  images, which lld-link writes with machine 0x8664, and x64 are refused
  until the translator.
- **Index-based walkers** (`idx` = 0, 1, ... until `PE_END`) instead of
  callbacks or iterators, each call **constant time** (the first version
  re-scanned from 0, which the review showed a hostile table could turn
  into a quadratic stall in the kernel). Every table read is re-checked
  against the view, and every output is all zero unless the call returned
  `PE_OK`, so a caller's mistake gives an error, not a read outside the view.
- **The test kit builds with clang + lld-link and no Microsoft headers or
  libraries.** What a CRT normally supplies (`_tls_used` and the `.CRT$XL*`
  brackets, `__chkstk`, `__delayLoadHelper2`) is our own code in
  `c2o-crt0.lib`; import libraries come from `.def` files through
  `llvm-dlltool`. The rules live in `mk/win.mk`, included by the root
  Makefile with one line.
- **`pe.c` must compile with no undefined symbols** under the kernel's
  flags and for the Windows target (checked with `llvm-nm -u` on every
  build): ASan host builds can't see a compiler-made `memset` call.
- **llvm-readobj is the oracle.** `tools/win/readobj_facts.py` turns its view
  of each kit file into plain fact lines; `test_pe` prints the same facts
  from our parser and they must match. Relocations are checked by
  behaviour: the image is mapped twice, 64 KiB apart, and the fields that
  moved must be exactly the ones llvm-readobj lists.

## Why
- The kernel parses untrusted files; the user-space linker parses the same
  bytes. Two parsers would drift; one, fuzzed under ASan with an
  independent rule check, is safer and half the work.
- Strict rules cost nothing for images real linkers write (lld-link's pass
  them all; MSVC's are the open question below) and keep the mapper simple.
- Building our own test programs from source, with no Microsoft files, is
  what the clean-room rules ask and what the build box can do.
- An independent reader (LLVM's) as the oracle catches misreadings our own
  hand-built test images can't, because we would make the same mistake on
  both sides.

## Limits
- Only lld-link output has been checked against the oracle (with lld's
  defaults, Microsoft-style 4 KiB/64 KiB alignment, and a 512-byte DOS
  stub). Images from Microsoft's linker (Rich header, other padding) may hit
  one of the strict rules; W1/W2 check real third-party ARM64 builds (with
  Lao's yes for each download) and relax a rule only with a test.
- The load configuration directory, resources, debug data and certificates
  are not read yet.
- Strict rules that may refuse odd but valid images (from the review):
  raw data offsets must be file-aligned (Windows may tolerate unaligned
  ones, as packers write); only the first 64 KiB holds the PE header.
- The kit's ARM64X/ARM64EC fixtures have no load configuration (no CRT to
  supply `_load_config_used`), so a complete ARM64X image is still untested.
