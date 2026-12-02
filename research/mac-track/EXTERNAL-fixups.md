# Mach-O binds and rebases on arm64: external research notes

Read date for all sources: 2026-12-01. Clean-room: facts restated as tables and prose, no header text copied. Items marked *unverified* were not confirmed against a primary source in this session.

Source status this session:
- raw.githubusercontent.com and git.saurik.com (dyld fixup-chains.h) returned ECONNRESET / 503 at read time. opensource.apple.com dyld-852 page returned 404. The header table below comes from a WebFetch summary of https://github.com/apple-oss-distributions/dyld/blob/main/include/mach-o/fixup-chains.h, which is a small-model summary, so re-check numeric values against the header before implementing.

## 1. LC_DYLD_CHAINED_FIXUPS

Header (dyld_chained_fixups_header), seven uint32 fields, 28 bytes. Source: github.com/apple-oss-distributions/dyld fixup-chains.h (summary, read 2026-12-01).

| Field | Offset | Size | Meaning |
|---|---|---|---|
| fixups_version | 0 | 4 | Version, 0 at time of read |
| starts_offset | 4 | 4 | Offset of dyld_chained_starts_in_image, relative to the start of the chain data blob |
| imports_offset | 8 | 4 | Offset of the import table |
| symbols_offset | 12 | 4 | Offset of the symbol-name pool |
| imports_count | 16 | 4 | Number of import entries |
| imports_format | 20 | 4 | DYLD_CHAINED_IMPORT* value (section 3) |
| symbols_format | 24 | 4 | 0 = uncompressed names, 1 = zlib-compressed |

dyld_chained_starts_in_image:

| Field | Offset | Size | Meaning |
|---|---|---|---|
| seg_count | 0 | 4 | Number of segments (one entry per segment in the image, including ones with no fixups; offset value 0 means none) |
| seg_info_offset[seg_count] | 4 | 4 each | Offset of each segment's dyld_chained_starts_in_segment, relative to the start of the starts_in_image struct |

dyld_chained_starts_in_segment (summary, *unverified* for exact field semantics beyond the table):

| Field | Offset | Size | Meaning |
|---|---|---|---|
| size | 0 | 4 | Size of this struct |
| page_size | 4 | 2 | 0x1000 or 0x4000 |
| pointer_format | 6 | 2 | DYLD_CHAINED_PTR_* value (section 2) |
| segment_offset | 8 | 8 | Offset of segment start from the image's mach header (vm address relative) |
| max_valid_pointer | 16 | 4 | Used for 32-bit formats: values above this are not pointers |
| page_count | 20 | 2 | Entries in page_start |
| page_start[page_count] | 22 | 2 each | Offset of first fixup in that page (in bytes from page start, pointer-stride aligned), or a sentinel |

Sentinels (summary):
- DYLD_CHAINED_PTR_START_NONE = 0xFFFF: page has no fixups.
- DYLD_CHAINED_PTR_START_MULTI = 0x8000: page_start entry is an index into an overflow list of chain starts; the list ends with an entry flagged LAST (0x8000).

Walk algorithm (from memory, *unverified* against code):
1. Read the header at the LC_DYLD_CHAINED_FIXUPS dataoff; locate starts_in_image.
2. For each segment with a non-zero seg_info_offset, read starts_in_segment.
3. For each page with page_start != NONE: compute fixup address = segment vm base + page index * page_size + page_start offset. If MULTI, follow the overflow list at page_start & 0x7FFF.
4. At each address, read the 64-bit (or 32-bit) slot, decode per pointer_format, apply rebase or bind, then advance by the `next` field times the format stride. A next of 0 ends the chain.

Stride per format (from memory, *unverified*): 4 bytes for PTR_64 and PTR_64_OFFSET (next counted in 4-byte units); 8 bytes for the ARM64E family (next counted in 8-byte units). Confirm per format from the header.

## 2. Pointer formats

Numeric values (WebFetch summary of fixup-chains.h, read 2026-12-01; *unverified* where marked):

| Name | Value | Notes |
|---|---|---|
| DYLD_CHAINED_PTR_ARM64E | 1 | 8-byte stride; rebase + bind + auth variants |
| DYLD_CHAINED_PTR_64 | 2 | 4-byte stride; 36-bit target, 8-bit high, 12-bit next |
| DYLD_CHAINED_PTR_32 | 3 | 32-bit; 26-bit target, 5-bit next |
| DYLD_CHAINED_PTR_32_CACHE | 4 | 32-bit, shared cache; 30-bit target |
| DYLD_CHAINED_PTR_32_FIRMWARE | 5 | 32-bit firmware; 26-bit target, 6-bit next |
| DYLD_CHAINED_PTR_64_OFFSET | 6 | same bit layout as 2; target is a vm offset, not a vmaddr |
| DYLD_CHAINED_PTR_ARM64E_KERNEL (= ARM64E_OFFSET, older name) | 7 | 4-byte stride, kernel |
| DYLD_CHAINED_PTR_64_KERNEL_CACHE | 8 | kernel cache; 30-bit target, 2-bit cache level |
| DYLD_CHAINED_PTR_ARM64E_USERLAND | 9 | 8-byte stride; target is a vm offset; auth forms |
| DYLD_CHAINED_PTR_ARM64E_FIRMWARE | 10 | firmware, 4-byte stride |
| DYLD_CHAINED_PTR_X86_64_KERNEL_CACHE | 11 | x86_64 kernel cache, 1-byte stride |
| DYLD_CHAINED_PTR_ARM64E_USERLAND24 | 12 | like 9 with a 24-bit bind ordinal *unverified* |
| DYLD_CHAINED_PTR_ARM64E_SHARED_CACHE | 13 | 8-byte stride; 34-bit offset target; A-key auth only *unverified* |
| DYLD_CHAINED_PTR_ARM64E_SEGMENTED | 14 | 4-byte stride; segment index + 28-bit offset *unverified* |

Which format a third-party arm64 (non-e) Mach-O uses:
- Claim from the search summary: ld64 emits DYLD_CHAINED_PTR_64_OFFSET (6) for macOS 12+ / iOS 15+ targets, citing an LLVM lld patch comment (D132560 series). *Unverified against ld64 source.* Also a tool test fixture (llvm-objdump chained-fixups.test) shows pointer_format = 6 in a real binary, which supports the claim that 6 appears in shipping output.
- Expected: arm64 non-e user binaries use 6 (OFFSET) for rebases and binds; arm64e slices use the ARM64E_USERLAND (9) or USERLAND24 (12) family. *Unverified.*

Rebase vs bind bit layouts for PTR_64 / PTR_64_OFFSET (from memory, *unverified*; confirm against header before coding):

| Field | Rebase bits | Bind bits | Meaning |
|---|---|---|---|
| target | 35:0 (36 bits) | n/a | Vm address (PTR_64) or vm offset (PTR_64_OFFSET) |
| high8 | 43:36 (8 bits) | n/a | High byte appended to target |
| reserved | 50:44 (7 bits) | n/a | must be zero |
| next | 62:51 (12 bits) | 62:51 | Stride count to next fixup, 4-byte units; 0 = end |
| bind | bit 63 = 0 | bit 63 = 1 | Selects rebase (0) or bind (1) |
| ordinal | n/a | 23:0 (24 bits) | Import table index |
| addend | n/a | 31:24 (8 bits) | Small signed addend added to bind target |
| reserved | n/a | 50:32 | must be zero |

ARM64E (auth) layout, from memory, *unverified*: an auth bit selects authenticated rebase vs plain. Authenticated fields: target as offset (32 bits), diversity (16 bits), addrDiv flag (1 bit), key (2 bits: IA/IB/DA/DB), next (11 bits, 8-byte units), bind flag, auth flag. Plain form resembles PTR_64 with a 43-bit target and 8-bit high.

## 3. Import formats

| Name | Value | Entry size | Layout (from summary, *unverified* for ordinal semantics) |
|---|---|---|---|
| DYLD_CHAINED_IMPORT | 1 | 4 | lib_ordinal 8 bits, weak_import 1 bit, name_offset 23 bits |
| DYLD_CHAINED_IMPORT_ADDEND | 2 | 8 | the 4-byte entry plus a 32-bit signed addend |
| DYLD_CHAINED_IMPORT_ADDEND64 | 3 | 16 | lib_ordinal 16 bits, weak_import 1 bit, 15 reserved, name_offset 32 bits, 64-bit addend |

Special lib ordinals (from memory, *unverified*): 0 = self (this image), -1 = main executable, -2 = flat namespace lookup, -3 = weak lookup. Positive values index the LC_LOAD_DYLIB list (1-based).

## 4. arm64e / pointer authentication

- Auth rebase/bind encodes: 16-bit diversity, addrDiv flag (address mixed into the discriminator), key (IA, IB, DA, DB), and an auth flag. *Unverified bit positions.*
- Third-party arm64e status (search, read 2026-12-01):
  - Apple DTS (developer.apple.com/forums/thread/714210, 756374): arm64e is not generally supported for third-party user-space code; ABI described as potentially unstable.
  - Xcode 26 "Authenticate Pointers" / ENABLE_POINTER_AUTHENTICATION adds an arm64e slice; Guardsquare (Jan 2026) says the feature targets iOS 26+ devices. (https://www.guardsquare.com/blog/xcode-26-enhanced-security-for-ios-apps)
  - Forum thread 793375 (July 2025): App Store Connect validation demanded an arm64e slice; advice was to disable arm64e. No resolution found.
  - No 2026 Apple announcement found opening arm64e ABI to third parties. *Unverified; check current Xcode release notes.*
- Loader policy (proposed for C2O, not sourced): refuse arm64e-only Mach-O. For fat files, pick the arm64 slice (CPU_SUBTYPE_ARM64_ALL) and ignore arm64e. If a binary has only arm64e slices, fail with a clear message.

## 5. LC_DYLD_EXPORTS_TRIE

Sources: lld ExportTrie.cpp (llvm.googlesource.com), goblin and object crate exports code (docs.rs). Summary, read 2026-12-01, *unverified* against Apple's header.

Flags (kind mask 0x03):
| Flag | Value |
|---|---|
| EXPORT_SYMBOL_FLAGS_KIND_REGULAR | 0x00 |
| EXPORT_SYMBOL_FLAGS_KIND_THREAD_LOCAL | 0x01 |
| EXPORT_SYMBOL_FLAGS_KIND_ABSOLUTE | 0x02 |
| EXPORT_SYMBOL_FLAGS_WEAK_DEFINITION | 0x04 |
| EXPORT_SYMBOL_FLAGS_REEXPORT | 0x08 |
| EXPORT_SYMBOL_FLAGS_STUB_AND_RESOLVER | 0x10 |

Terminal node: uleb128 terminalSize, then uleb128 flags, then either address (regular) or ordinal + optional name string (re-export), or address + stub offset (stub-and-resolver). terminalSize 0 means the node has no export data. Children: a byte count of children, then per child a NUL-terminated label string and a uleb128 offset to the child node.

## 6. LC_DYLD_INFO / LC_DYLD_INFO_ONLY

- Older rebase/bind/weak-bind/lazy-bind opcodes live in LC_DYLD_INFO_ONLY.
- lld: chained fixups replace these, and lazy binding is disabled when chained fixups are used (*unverified*: from lld commit text).
- Gating claim: builds with deployment target macOS 12 / iOS 15 and later use chained fixups, and binaries with them do not load on older OS (Emerge Tools, search summary). ld64 has `-fixup_chains` (default on for those targets) and `-no_fixup_chains` to opt out. *Exact cutoff in ld64 source unverified.*
- Implication: a loader targeting real-world apps built for macOS 12+ must handle chained fixups. Old LC_DYLD_INFO binaries (deployment target < 12) still need the opcode path for older apps.

## 7. Lazy binds, stubs, GOT

- lld: with chained fixups, binding is always eager; LazyPointerSection is not used; GOT is used instead (*unverified*: from lld review comment).
- ld64 `__stubs` / `__la_symbol_ptr` layout under chained fixups: *unverified*. Check with `otool -l` / `dyld_info` on a real binary built with a macOS 12+ target.
- Auth variants: __auth_stubs, __auth_got (for arm64e) *unverified* beyond name.

## 8. Tooling

- `llvm-objdump --macho --chained-fixups` (LLVM commit 2022-08, D131982 series): prints chained fixup header and starts. Test fixture: llvm/test/tools/llvm-objdump/MachO/chained-fixups.test.
- `llvm-otool -chained_fixups` and `-dyld_info`: dyld_info output printed before chained output (same as otool).
- `dyld_info -fixups`: no source found this session. *Unverified whether this command exists in current Xcode.*
- `otool -l`: shows LC_DYLD_CHAINED_FIXUPS and LC_DYLD_EXPORTS_TRIE load commands.

## Sources (all read 2026-12-01)

- https://github.com/apple-oss-distributions/dyld/blob/main/include/mach-o/fixup-chains.h (WebFetch summary, header tables)
- https://git.saurik.com/apple/dyld.git/blob/HEAD:/include/mach-o/fixup-chains.h (mirror; 503 at read time)
- https://www.emergetools.com/blog/posts/iOS15LaunchTime (Noah Martin, dated 2021-06-23; via search)
- https://lists.llvm.org/pipermail/llvm-commits/Week-of-Mon-20220822/1070806.html and D132560 lld review (lld chained fixups, pointer format)
- https://llvm.googlesource.com/llvm-project/+/890c4bece26e005cd9fa5511fe0efa7307794de5/llvm/test/tools/llvm-objdump/MachO/chained-fixups.test
- https://llvm.googlesource.com/llvm-project/+/5bb7ba6222f7bdee30835c40f2c2bc9c98157c70/llvm/test/tools/llvm-objdump/MachO/dyld-info.test
- https://llvm.googlesource.com/llvm-project/lld/+/refs/heads/main/MachO/ExportTrie.cpp
- https://docs.rs/crate/goblin/0.4.2/source/src/mach/exports.rs
- https://developer.apple.com/forums/thread/714210 , https://developer.apple.com/forums/thread/756374 , https://developer.apple.com/forums/thread/793375
- https://www.guardsquare.com/blog/xcode-26-enhanced-security-for-ios-apps
- https://octet-stream.net/b/scb/2026-01-03-including-rust-in-an-xcode-project-with-pointer-auth-arm64e.html
- https://www.emergetools.com/blog/posts/iOS15LaunchTime (also the lazy-binding and gating claims)

Not reached: Apple WWDC21 "Discover Link-time optimizations" talk, Jonathan Levin write-ups, ld64 source, dyld_info man page.

## Verified for M2 (2026-12-01)
Checked against the public SDK header `mach-o/fixup-chains.h` (Command Line
Tools, macOS 27.2 SDK; read as documentation, nothing copied) and against
`llvm-objdump --macho --dyld-info` on real files:
- `DYLD_CHAINED_PTR_64` / `_64_OFFSET` rebase: target 36 bits, high8 8,
  reserved 7 (zero), next 12 (4-byte stride), bind 0. **high8 is applied
  after the slide for format 2 and before it for format 6.**
- Bind: ordinal 24, **addend 8 bits unsigned (0-255)**, reserved 19,
  next 12, bind 1.
- Import ordinals are signed: 8-bit 0xF1-0xFF = -15..-1, 16-bit
  0xFFF1-0xFFFF the same; special values 0 self, -1 main, -2 flat, -3 weak
  (`loader.h`'s BIND_SPECIAL_DYLIB_*).
- `DYLD_CHAINED_PTR_START_MULTI` (0x8000) is for 32-bit formats.
- `starts_in_image.seg_count` = every `LC_SEGMENT_64`, `__PAGEZERO` included.
- Formats seen: Apple ld (Xcode, macOS 13+ targets) writes format 6;
  ld64.lld 23 writes format 2 for executables and dylibs. Programs built
  for macOS 11 get `LC_DYLD_INFO_ONLY` and import `dyld_stub_binder`.
- `EXPORT_SYMBOL_FLAGS_*` from `loader.h`: kind mask 3 (regular 0,
  thread-local 1, absolute 2), weak 4, re-export 8, stub-and-resolver 0x10,
  static resolver 0x20.
